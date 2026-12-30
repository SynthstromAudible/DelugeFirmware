#pragma once
import std.compat;

namespace deluge::base::notify {

/// @brief Names one popup raised through `notice_popup`, so its owner can ask whether that popup is still up
///        (`popup_up`). 0 names none.
using PopupToken = uint16_t;

/// @brief One raised notice: an error, a message, or a display-state request, copied by value.
struct Notice {
	/// Nothing stores a kind by number: `.state` lines and scripts name it (`shell::notice_kind_name`).
	enum class Kind : uint8_t {
		Error,
		Text,
		Console,
		Working,
		ClearWorking,
		CancelPopup,
		/// Legacy's `display->displayNotification(title, value)` (`hid/display/oled.cpp:744`): the
		/// one-line top banner typed `PopupType::Notification`. `text` holds the title, then a NUL,
		/// then the value -- see `value_at`, `notice_notification` and the two accessors below.
		Notification,
		/// Take down a `Notification`: legacy's guarded `if (display->hasPopupOfType(
		/// PopupType::Notification)) { display->cancelPopup(); }`
		/// (`gui/menu_item/horizontal_menu.cpp:363-365`, `:587-589`).
		CancelNotification,
	};
	enum class Severity : uint8_t { Info, Warn, Error };
	Kind kind = Kind::Text;
	Severity severity = Severity::Info;
	int16_t error_code = 0; // Kind::Error: static_cast<int16_t>(::Error)
	uint16_t string_id = 0; // Text/Console with a text id (static_cast of ui::l10n::TextId) or a Message id; 0 = none
	// Copied at the raise; NUL-terminated; 0-length = none. 48 bytes holds every computed popup
	// the model raises today -- the longest sources are `etl::string<40>` messages
	// ("Transpose Interval: \n<n> Semitones", "Can't control: \n<param name>"), so 40 + NUL fits
	// with room to spare, and nothing else in the model exceeds 47 characters.
	char text[48] = {};
	uint8_t popup_type = 0; // today's PopupType value; 0 = GENERAL
	// Kind::Notification: the offset in `text` of the value's first byte. `text` is
	// "<title>\0<value>\0", so both halves are NUL-terminated C strings -- which legacy's
	// `OLED::displayNotification` needs, since it measures `param_title.data()` and
	// `param_value.value().data()` as C strings (`hid/display/oled.cpp:756-758`).
	uint8_t value_at = 0;
	/// Kind::Text: the popup stays until something takes it down, rather than timing out.
	bool persistent = false;
	/// Kind::Text: the popup's owner's token (`notice_popup`); 0 for a popup no one asks about.
	PopupToken token = 0;

	/// @return Kind::Notification's title: the NUL-terminated first half of `text`.
	const char* notification_title() const { return text; }
	/// @return Kind::Notification's value: the NUL-terminated second half of `text`, empty for a
	///         title-only notification.
	const char* notification_value() const { return text + value_at; }
};

constexpr size_t kNoticeCapacity = 16;

/// @brief Overwrite-oldest, allocation-free ring buffer of Notice, bridging model code to the UI tick.
///
/// A single logical producer at a time -- serialised today by cooperative scheduling, marked
/// COOP-WRITE at the call sites -- and a single consumer, the UI tick. COOP-WRITE also covers the
/// overwrite-oldest branch itself: the slot a concurrent pop()'s advanced `tail` just released is
/// rewritten here by a plain struct copy, which assumes push() and pop() never truly overlap --
/// under real preemption the copy could tear.
///
/// @see docs/dev/target_architecture.md for the real SPSC queue this stands in for.
class NoticeQueue {
public:
	/// @brief Push @p n, overwriting the oldest entry if the ring is full. [any] COOP-WRITE:
	///        producers are serialised by today's cooperative scheduler, not by this class.
	///
	/// @param n The notice to push (copied).
	/// @return False when the ring was full and the oldest notice was overwritten to make room --
	///         i.e. a notice the model raised will never be shown. [[nodiscard]] because silently
	///         dropping that is indistinguishable from "the model never raised it"; a caller with
	///         nowhere to report it should say so with `(void)` or count it (see dropped_notices()).
	[[nodiscard]] bool push(const Notice& n);

	/// @brief Pop the oldest notice into @p out. [task]
	/// @param out Overwritten with the popped notice on success; untouched on failure.
	/// @return False if the ring was empty.
	bool pop(Notice& out);

	/// @brief Number of notices currently queued.
	/// @return The number of queued notices.
	size_t size() const { return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire); }

	/// @brief A new popup token, never 0. [any]
	[[nodiscard]] PopupToken next_token();
	/// @brief Is the popup @p token names the one in this queue's popup slot? See the free `popup_up`. [any]
	[[nodiscard]] bool popup_up(PopupToken token) const;
	/// @brief The popup @p token names timed out; a slot another popup has taken is left alone. [task]
	void popup_gone(PopupToken token);
	/// @brief A popup no token names took the slot. [task]
	void popup_slot_taken();
	/// @brief Is a working animation up? See the free `working_up`. [any]
	[[nodiscard]] bool working_up() const { return working_up_.load(std::memory_order_relaxed); }
	/// @brief How many working raises have been pushed. See the free `working_raises`. [any]
	[[nodiscard]] uint32_t working_raises() const { return working_raises_.load(std::memory_order_relaxed); }

private:
	Notice ring_[kNoticeCapacity];
	std::atomic<uint32_t> head_{0}; // next write
	std::atomic<uint32_t> tail_{0}; // next read
	/// The token of the popup a push last put in the slot, or 0. Relaxed: a reader wants the latest raise, ordered
	/// against nothing.
	std::atomic<PopupToken> slot_owner_{0};
	/// The last token handed out.
	std::atomic<PopupToken> last_token_{0};
	/// Whether the last working raise a push carried was `Kind::Working` rather than `Kind::ClearWorking`. Relaxed, as
	/// `slot_owner_`.
	std::atomic<bool> working_up_{false};
	/// How many `Kind::Working` raises a push carried; wraps. Relaxed, as `slot_owner_`.
	std::atomic<uint32_t> working_raises_{0};
};

/// @brief The process-global NoticeQueue.
/// @return The global NoticeQueue.
NoticeQueue& notices();

/// @brief Which end of the queue a notice an observer is shown has just passed.
enum class NoticeTurn : uint8_t { Pushed, Popped };
/// @brief A function shown every notice as it is pushed, before any consumer takes it, and again as it is popped.
using NoticeObserver = void (*)(const Notice&, NoticeTurn);
/// @brief Show every notice pushed and popped to @p observer as well (a spec's popup capture); null shows none, the
///        firmware's state. The observer runs on the pushing or popping thread and must neither push nor pop.
void set_notice_observer(NoticeObserver observer);

// The raise-side helpers. They cannot propagate a full queue -- their callers are model code deep
// in the audio/playback paths with no way to handle it and nowhere to put it -- so instead of
// discarding the fact, each one counts the drop. `dropped_notices()` is the shell's diagnostic:
// a non-zero, growing count says notices are being raised faster than the UI tick drains them.
void notice_text(std::string_view short_text, Notice::Kind k = Notice::Kind::Text, uint8_t popup_type = 0);
void notice_string(uint16_t string_id, Notice::Kind k = Notice::Kind::Text, uint8_t popup_type = 0);
void notice_error_code(int16_t code);
void notice_kind(Notice::Kind k, uint8_t popup_type = 0); // Working/ClearWorking/CancelPopup/
                                                          // CancelNotification

/// @brief [any] Whether a working animation is up: raised (`Kind::Working`) and not cleared since
///        (`Kind::ClearWorking`), or a load, save or import outcome begun and not ended (`OutcomeQueue::working_up`),
///        whether or not the shell has drained the raise yet. The first clear takes it down, as the shell's does.
[[nodiscard]] bool working_up();

/// @brief [any] How many working raises (`Kind::Working`) have been pushed, wrapping: a feature that raised the
///        animation compares it later to learn whether another feature has raised it since, so that it takes down
///        only its own.
[[nodiscard]] uint32_t working_raises();

/// @brief Raise a `Notice::Kind::Notification`: legacy's `display->displayNotification(title, value)`
///        pair, carried in the one `text` buffer as "<title>\0<value>\0".
///
/// When the pair does not fit, the **value keeps priority** and the title is cut from its end --
/// the same priority legacy's own truncation loop gives them (`hid/display/oled.cpp:760-766`: it
/// shortens `titleBuf` until the value fits beside it, and never touches the value).
/// @param title The notification's title (legacy's `param_title`).
/// @param value The value text, or empty for a title-only notification.
void notice_notification(std::string_view title, std::string_view value);

/// @brief Raise a popup. An owner that asks whether it is still up keeps the token: the "show, then edit" gestures,
///        whose first turn shows a value and whose next turns, while it shows, edit it. [any]
/// @param text       The text, cut to `Notice::text`'s size.
/// @param popup_type Legacy's `PopupType`, as a bare value; 0 is `GENERAL`.
/// @param persistent Whether it stays until something takes it down, rather than timing out.
/// @return Its token, which `popup_up` answers for from this raise on.
PopupToken notice_popup(std::string_view text, uint8_t popup_type = 0, bool persistent = false);

/// @brief `notice_popup` under a token the caller took from `NoticeQueue::next_token` earlier, for an owner that asks
///        `popup_up` about the popup before the one who shows it has decided to. [any]
/// @param token The token; 0 names none.
PopupToken notice_popup_as(PopupToken token, std::string_view text, uint8_t popup_type = 0, bool persistent = false);

/// @brief `notice_popup` for an l10n string id, resolved where it is shown. [any]
PopupToken notice_popup(uint16_t string_id, uint8_t popup_type, bool persistent);

/// @brief Is the popup @p token names still up? False once it timed out, was cancelled, or anything else took the
///        popup slot -- another popup, an error, a notification -- which a raise does at once, as legacy's one display
///        slot was taken at the call. [any]
/// @note This answers for the notice queue (`notices()`); a queue of one's own keeps its own slot.
[[nodiscard]] bool popup_up(PopupToken token);

/// @brief The shell: the popup @p token names timed out. A slot another popup has taken is left alone. [task]
void popup_gone(PopupToken token);

/// @brief The shell: a popup no token names took the slot -- one a scene shows itself. [task]
void popup_slot_taken();

/// @brief Number of notices the helpers above have overwritten because the queue was full, since boot.
/// @note Relaxed: it is a diagnostic counter, ordered against nothing, and the helpers may run [any].
/// @return The drop count.
uint32_t dropped_notices();

} // namespace deluge::base::notify
