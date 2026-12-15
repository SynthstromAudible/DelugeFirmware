#include "ui/shell/notices.h"
#include "ui/widgets/core/text_wrap.h"
#include "ui/widgets/oled/text.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

namespace deluge::ui::shell {

namespace {

/// @brief Copy \p src into \p dst, truncating to fit and always NUL-terminating.
/// @param dst      Destination buffer.
/// @param dst_size Total bytes in \p dst, NUL included.
/// @param src      Source text.
void copy_bounded(char* dst, size_t dst_size, std::string_view src) {
	const size_t n = std::min(src.size(), dst_size - 1);
	std::memcpy(dst, src.data(), n);
	dst[n] = '\0';
}

/// @brief Fold `Notice::popup_type`'s 0 ("unspecified") to `General`, exactly as
///        `notify_drain.cpp`'s `popup_type_of` does for the equivalent legacy `PopupType` cast --
///        so a shown popup's `popup_type_` is never literally the `NONE` value.
/// @param raw The notice's own `popup_type` field, or any other candidate value.
/// @return \p raw unchanged, unless it is 0, in which case `kPopupTypeGeneral`.
uint8_t popup_type_of(uint8_t raw) {
	return raw != kPopupTypeNone ? raw : kPopupTypeGeneral;
}

/// Legacy's flat popup lifetime -- see `Notices::timeout_for`'s own doc for the full citation.
inline constexpr uint32_t kPopupTimeoutMs = 800;

/// @name Legacy's console, in its own units
/// `hid/display/oled.cpp`: an item's life before it starts to go ("1 and a bit seconds"), one animation step
/// (`CONSOLE_ANIMATION_FRAME_TIME_SAMPLES`), the strip's inset from the panel's sides, and `consoleText`'s text.
/// @{
inline constexpr uint32_t kConsoleLifeSamples = 52000;
inline constexpr uint32_t kConsoleStepSamples = 6 * 44;
inline constexpr int32_t kConsoleMinX = 4;
inline constexpr int32_t kConsoleTextX = 8;
inline constexpr int32_t kConsoleCharWidth = 6;
inline constexpr int32_t kConsoleCharHeight = 7;
/// @}

/// @brief The audio-sample clock legacy's console timer ran on, at the board's 44.1 kHz, from milliseconds.
/// @note `ms * 44 + ms / 10` is `floor(ms * 44.1)` with no 64-bit divide; it wraps with the clock, and every use
///       is a difference.
constexpr uint32_t samples_at(uint32_t ms) {
	return ms * 44 + ms / 10;
}

/// @name Legacy `Error`, mirrored numerically for the two codes `Notices` must suppress
///
/// `OLED::displayError` `return`s before ever calling `displayPopup` for
/// `Error::NONE`/`Error::ABORTED_BY_USER`. `Error` is declared in `src/definitions_cxx.hpp`
/// -- a file `src/ui/shell` may not include (the same libdeluge-boundary reason
/// `notices.h`'s `PopupType` mirror documents), so the two codes this case actually tests are
/// reproduced here by their declaration order instead: `NONE` is the enum's first entry = 0;
/// `ABORTED_BY_USER` is the twentieth (after `NONE` and 18 others) = 19.
/// @{
inline constexpr int16_t kErrorNone = 0;
inline constexpr int16_t kErrorAbortedByUser = 19;
/// @}

} // namespace

const char* popup_type_name(uint8_t popup_type) {
	// The eleven values `notices.h`'s "Legacy PopupType, mirrored numerically" block enumerates,
	// in their declaration order, so the index *is* the legacy value.
	static constexpr const char* kNames[] = {
	    "None",        "General", "Loading", "Probability", "Iterance",
	    "Fill",        "Swing",   "Tempo",   "Quantize",    "ThresholdRecordingMode",
	    "Notification"};
	static_assert(sizeof(kNames) / sizeof(kNames[0]) == kPopupTypeNotification + 1);
	return popup_type < sizeof(kNames) / sizeof(kNames[0]) ? kNames[popup_type] : nullptr;
}

const char* notice_kind_name(base::notify::Notice::Kind k) {
	switch (k) {
	case base::notify::Notice::Kind::Error:
		return "Error";
	case base::notify::Notice::Kind::Text:
		return "Text";
	case base::notify::Notice::Kind::Console:
		return "Console";
	case base::notify::Notice::Kind::Working:
		return "Working";
	case base::notify::Notice::Kind::ClearWorking:
		return "ClearWorking";
	case base::notify::Notice::Kind::CancelPopup:
		return "CancelPopup";
	case base::notify::Notice::Kind::Notification:
		return "Notification";
	case base::notify::Notice::Kind::CancelNotification:
		return "CancelNotification";
	}
	return "Text";
}

ui::widgets::oled::PopupStyle PopupScene::style_for(uint8_t popup_type) {
	return popup_type == kPopupTypeNotification ? ui::widgets::oled::PopupStyle::Notification
	                                            : ui::widgets::oled::PopupStyle::Framed;
}

void PopupScene::show(std::string_view text, uint8_t popup_type, uint32_t now_ms, uint32_t timeout_ms) {
	copy_bounded(text_, sizeof(text_), text);
	popup_type_ = popup_type;
	timeout_ms_ = timeout_ms;
	deadline_ms_ = now_ms + timeout_ms;
}

bool PopupScene::expired(uint32_t now_ms) const {
	// Difference form, not `now_ms >= deadline_ms_`: `deadline_ms_` is an absolute clock that wraps
	// at ~49.7 days of uptime, and an absolute compare would read a popup shown in the last
	// `timeout_ms` before the wrap as already expired -- it would flash and vanish on the very next
	// tick. Same form as `RepaintGate::needs_frame`.
	return timeout_ms_ != 0 && static_cast<int32_t>(now_ms - deadline_ms_) >= 0;
}

std::optional<uint32_t> PopupScene::remaining_ms(uint32_t now_ms) const {
	if (timeout_ms_ == 0) {
		return std::nullopt;
	}
	// Difference form, as `expired`.
	const auto left = static_cast<int32_t>(deadline_ms_ - now_ms);
	return left > 0 ? static_cast<uint32_t>(left) : 0U;
}

void PopupScene::render_oled(SurfaceRole role, ui::widgets::oled::OledFrame& frame) {
	if (role != SurfaceRole::Main) {
		return;
	}
	// Legacy draws a popup on the whole canvas, so a tall window's top border lands on a row above `visible_top`.
	ui::widgets::oled::OledFrame panel = ui::widgets::oled::panel_frame(frame);
	ui::widgets::oled::popup_text(panel, text_, style_for(popup_type_));
}

bool PopupScene::oled_transparent(SurfaceRole /*role*/) const {
	return true;
}

void ConsoleScene::append(std::string_view line, uint32_t now_ms, uint8_t /*popup_type*/) {
	set_now(now_ms);
	const uint32_t now = samples_at(now_ms);
	const int32_t panel_w = image_.geometry().width;
	const int32_t panel_h = image_.geometry().height;
	const ui::widgets::core::WrappedLines wrapped =
	    ui::widgets::core::wrap_lines(line, panel_w - kConsoleTextX, 19, gfx::oled::FontId::Apple7);
	const int32_t lines = std::min<int32_t>(wrapped.count, (panel_h - 3) / kConsoleCharHeight);
	int32_t y = setup(lines * kConsoleCharHeight + 1, now) + 1;
	for (int32_t l = 0; l < lines; l++) {
		image_.draw_string(wrapped.lines[l], kConsoleTextX, y, kConsoleCharWidth, kConsoleCharHeight);
		y += kConsoleCharHeight;
	}
	due_samples_ = now + kConsoleStepSamples;
	armed_ = true;
}

void ConsoleScene::set_now(uint32_t now_ms) {
	now_ms_ = now_ms;
	const uint32_t now = samples_at(now_ms);
	// Difference form: the sample clock wraps.
	while (armed_ && static_cast<int32_t>(now - due_samples_) >= 0) {
		step(due_samples_);
	}
}

std::optional<uint32_t> ConsoleScene::remaining_ms(uint32_t now_ms) const {
	if (!armed_ || count_ == 0) {
		return std::nullopt;
	}
	const auto left = static_cast<int32_t>(due_samples_ - samples_at(now_ms));
	if (left <= 0) {
		return 1U;
	}
	// Rounded up, so the tick that runs the step comes at or after it.
	return std::max<uint32_t>(1U, (static_cast<uint32_t>(left) * 10 + 440) / 441);
}

void ConsoleScene::draw_top_line() {
	const int32_t max_x = image_.geometry().width - kConsoleMinX;
	image_.draw_horizontal_line(items_[count_ - 1].min_y - 1, kConsoleMinX + 1, max_x - 1);
}

void ConsoleScene::move_area_up(int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int32_t delta) {
	const int32_t w = image_.geometry().width;
	const int32_t h = image_.geometry().height;
	min_x = std::clamp<int32_t>(min_x, 0, w - 1);
	max_x = std::clamp<int32_t>(max_x, 0, w - 1);
	min_y = std::clamp<int32_t>(min_y, 0, h - 1);
	max_y = std::clamp<int32_t>(max_y, 0, h - 1);
	if (max_x < min_x || max_y < min_y || delta <= 0) {
		return;
	}
	uint8_t* const bytes = image_.bytes().data();
	const int32_t first_row = min_y >> 3;
	int32_t last_row = max_y >> 3;
	// Whole pages first, then the rows left over.
	const int32_t delta_rows = delta >> 3;
	if (delta_rows != 0) {
		delta &= 7;
		last_row -= delta_rows;
		for (int32_t row = first_row; row <= last_row; row++) {
			std::memcpy(&bytes[row * w + min_x], &bytes[(row + delta_rows) * w + min_x], max_x - min_x + 1);
		}
	}
	if (delta != 0) {
		for (int32_t x = min_x; x <= max_x; x++) {
			uint8_t carry = 0;
			for (int32_t row = last_row; row >= first_row; row--) {
				const uint8_t prev = bytes[row * w + x];
				bytes[row * w + x] = static_cast<uint8_t>((prev >> delta) | (carry << (8 - delta)));
				carry = prev;
			}
		}
	}
}

int32_t ConsoleScene::setup(int32_t height, uint32_t now_samples) {
	const int32_t panel_h = image_.geometry().height;
	const int32_t max_x = image_.geometry().width - kConsoleMinX;
	height = std::clamp<int32_t>(height, 1, panel_h - 2);
	bool redraw_top_line = false;

	if (count_ != 0) {
		if (count_ >= static_cast<int32_t>(kMaxItems)) {
			count_ = kMaxItems - 1;
			redraw_top_line = true;
		}
		for (int32_t i = count_; i > 0; i--) {
			items_[i] = items_[i - 1];
		}
		// Below the newest; the items above rise at once if it would not fit.
		items_[0].min_y = static_cast<int16_t>(items_[1].max_y + 1);
		items_[0].max_y = static_cast<int16_t>(items_[0].min_y + height);
		const int32_t too_low = items_[0].max_y - panel_h + 1;
		if (too_low > 0) {
			// `count_` is the items before this one: there are `count_ + 1` now.
			int32_t top_surviving = count_;
			for (int32_t i = count_; i >= 0; i--) {
				items_[i].min_y = static_cast<int16_t>(items_[i].min_y - too_low);
				if (items_[i].min_y < 1) {
					top_surviving = i - 1;
					redraw_top_line = true;
				}
				items_[i].max_y = static_cast<int16_t>(items_[i].max_y - too_low);
			}
			count_ = std::max<int32_t>(top_surviving, 0);
			const int32_t move_min_y = items_[count_].min_y - 1;
			const int32_t move_max_y = items_[1].max_y + too_low;
			move_area_up(kConsoleMinX, move_min_y, max_x, move_max_y, too_low);
		}
	}
	else {
		redraw_top_line = true;
		// One row clear of the panel's bottom, as legacy's.
		items_[0].min_y = static_cast<int16_t>(panel_h - height - 1);
		items_[0].max_y = static_cast<int16_t>(items_[0].min_y + height);
	}

	items_[0].timeout_samples = now_samples + kConsoleLifeSamples;
	items_[0].cleared = false;
	count_++;

	image_.clear_area_exact(kConsoleMinX, items_[0].min_y, max_x, items_[0].max_y);
	image_.draw_vertical_line(kConsoleMinX, items_[0].min_y - 1, items_[0].max_y);
	image_.draw_vertical_line(max_x, items_[0].min_y - 1, items_[0].max_y);
	if (redraw_top_line) {
		draw_top_line();
	}
	return items_[0].min_y;
}

void ConsoleScene::step(uint32_t at_samples) {
	// `setup` lifts the items into view at once, so legacy's other arm, raising an item still below the panel's foot
	// a row a step, never runs; this is its timeout arm alone. The topmost item, once its time is up, clears and
	// shrinks from its top; one that is gone lets the next go at once.
	armed_ = false;
	const int32_t max_x = image_.geometry().width - kConsoleMinX;
	uint32_t next = 0;
	while (count_ != 0) {
		Item& top = items_[count_ - 1];
		const auto left = static_cast<int32_t>(top.timeout_samples - at_samples);
		if (left > 0) {
			next = static_cast<uint32_t>(left);
			break;
		}
		if (!top.cleared) {
			top.cleared = true;
			image_.clear_area_exact(kConsoleMinX + 1, top.min_y, max_x - 1, top.max_y);
		}
		top.min_y++;
		const bool gone = top.min_y > top.max_y;
		if (gone) {
			count_--;
		}
		if (count_ != 0) {
			draw_top_line();
		}
		if (!gone) {
			next = kConsoleStepSamples;
			break;
		}
	}
	if (next != 0 && count_ != 0) {
		due_samples_ = at_samples + next;
		armed_ = true;
	}
}

void ConsoleScene::render_oled(SurfaceRole role, ui::widgets::oled::OledFrame& frame) {
	if (role != SurfaceRole::Main || count_ == 0) {
		return;
	}
	// Legacy's `sendMainImage`: the strip's image replaces the view's from the line over the topmost item down to
	// the panel's bottom, between the strip's sides; the view shows everywhere else.
	ui::widgets::oled::OledFrame panel = ui::widgets::oled::panel_frame(frame);
	const int32_t w = image_.geometry().width;
	const int32_t panel_h = image_.geometry().height;
	const int32_t max_x = w - kConsoleMinX;
	const int32_t min_y = std::max<int32_t>(items_[count_ - 1].min_y - 1, 0);
	panel.clear({.x = kConsoleMinX, .y = min_y, .w = max_x - kConsoleMinX + 1, .h = panel_h - min_y});
	const uint8_t* const bytes = image_.bytes().data();
	for (int32_t x = kConsoleMinX; x <= max_x; x++) {
		for (int32_t y = min_y; y < panel_h; y++) {
			if (((bytes[(y >> 3) * w + x] >> (y & 7)) & 1U) != 0) {
				panel.pixel(x, y);
			}
		}
	}
}

namespace {
/// The one installed `NotificationSink`, or null -- see `set_notification_sink`.
const NotificationSink* g_notification_sink = nullptr;
} // namespace

void set_notification_sink(const NotificationSink* sink) {
	g_notification_sink = sink;
}

const NotificationSink* notification_sink() {
	return g_notification_sink;
}

void NotificationScene::show(std::string_view title, std::string_view value, uint32_t now_ms) {
	copy_bounded(title_, sizeof(title_), title);
	copy_bounded(value_, sizeof(value_), value);
	deadline_ms_ = now_ms + kNotificationMs;
}

bool NotificationScene::expired(uint32_t now_ms) const {
	// Difference form for the clock-wrap reason `PopupScene::expired` gives.
	return static_cast<int32_t>(now_ms - deadline_ms_) >= 0;
}

uint32_t NotificationScene::remaining_ms(uint32_t now_ms) const {
	// Difference form, as `expired`.
	const auto left = static_cast<int32_t>(deadline_ms_ - now_ms);
	return left > 0 ? static_cast<uint32_t>(left) : 0U;
}

void NotificationScene::render_oled(SurfaceRole role, ui::widgets::oled::OledFrame& frame) {
	if (role != SurfaceRole::Main) {
		return;
	}
	ui::widgets::oled::notification(frame, title_, value_);
}

void WorkingScene::arm(std::string_view word, uint32_t now_ms) {
	(void)now_ms; // The animation's own clock is anchored lazily by ui::widgets::oled::working() itself.
	copy_bounded(word_, sizeof(word_), word);
	armed_ = true;
	// Zero re-arms: period_ms doubles as "armed" for ui::widgets::oled::working (see Blink's own doc), so
	// resetting it here is what makes a re-`arm()` restart the animation from its first frame
	// rather than continuing wherever the previous run's clock had it.
	blink_ = widgets::core::Blink{};
	blink_.period_ms = 0;
}

void WorkingScene::clear() {
	armed_ = false;
}

void WorkingScene::render_oled(SurfaceRole role, ui::widgets::oled::OledFrame& frame) {
	if (role != SurfaceRole::Main || !armed_) {
		return;
	}
	ui::widgets::oled::working(frame, frame.bounds(), word_, blink_);
}

void Notices::drain(base::notify::NoticeQueue& queue, uint32_t now_ms) {
	base::notify::Notice n;
	while (queue.pop(n)) {
		// Every id resolved below goes through `BoardProfile::text_or_digits`/`error_text_or_digits`
		// rather than testing the hook itself, so a profile with no l10n bridge -- which is every
		// current profile, `deluge_profile()` included -- shows the numeric id instead of an
		// empty popup box. `scratch` is what the digits are rendered into; it outlives each view
		// built from it, and `show_popup`/`console_.append` copy the text before the case ends.
		TextScratch scratch;
		switch (n.kind) {
		case base::notify::Notice::Kind::Error:
			// Legacy's `OLED::displayError` shows nothing at all for
			// Error::NONE/Error::ABORTED_BY_USER -- suppressed here the same way, before ever
			// resolving error_text or touching the stack.
			if (n.error_code == kErrorNone || n.error_code == kErrorAbortedByUser) {
				break;
			}
			// Otherwise `displayPopup` runs with its default `type = PopupType::GENERAL` (`Display::displayPopup`'s
			// default in `hid/display/display.h`) -- always General, never `n.popup_type` -- and the ordinary
			// (non-persistent) timeout: `Display::displayError` never reads severity.
			show_popup_with_timeout(profile_.error_text_or_digits(n.error_code, scratch), kPopupTypeGeneral, now_ms,
			                        timeout_for(kPopupTypeGeneral), base::notify::Notice::Kind::Error, 0);
			break;
		case base::notify::Notice::Kind::Text: {
			const std::string_view text =
			    n.string_id ? profile_.text_or_digits(n.string_id, scratch) : std::string_view{n.text};
			const uint8_t type = popup_type_of(n.popup_type);
			// A persistent popup never sets the DISPLAY timer (`OLED::popupText`, `oled.cpp`); every other keeps the
			// ordinary timeout_for() duration.
			const uint32_t timeout_ms = n.persistent ? 0 : timeout_for(type);
			show_popup_with_timeout(text, type, now_ms, timeout_ms, base::notify::Notice::Kind::Text, n.token);
			break;
		}
		case base::notify::Notice::Kind::Console: {
			const std::string_view text =
			    n.string_id ? profile_.text_or_digits(n.string_id, scratch) : std::string_view{n.text};
			console_.append(text, now_ms, n.popup_type);
			// Legacy has no scene stack at all: `OLED::sendMainImage` (`oled.cpp`)
			// unconditionally composites the console strip into every frame, so a console line is
			// always potentially visible the instant it is appended. The port's equivalent is
			// making this scene's OWN presence self-managing, exactly as the `Popup`/`Working`
			// cases do: nothing else (`Shell::boot`/`init` included) ever pushes `SceneKind::Console` onto the
			// stack, so without this push a raised `Kind::Console` notice (a value-column select press raises
			// one, `MenuScene::after_render`) would append its text and never appear in any snapshot. Scanned
			// like `show_popup_with_timeout`'s
			// own check (the whole stack, not just `top()`): a scene may legitimately sit above an
			// already-live console strip, and re-pushing would plant a second entry pointing at
			// this same instance. Never removed again -- `tick()` below only polls popup expiry
			// and working's armed flag; the console's *content* expires per line
			// (`ConsoleScene::append`'s `kConsoleLineMs`), not the scene's presence on the stack.
			bool console_stacked = false;
			for (Scene* scene : stack_.scenes()) {
				if (scene->kind() == SceneKind::Console) {
					console_stacked = true;
					break;
				}
			}
			if (!console_stacked) {
				stack_.push(SceneId{SceneKind::Console});
			}
			break;
		}
		case base::notify::Notice::Kind::Working:
			working_.arm(n.text, now_ms);
			if (stack_.top().kind() != SceneKind::Working) {
				stack_.push(SceneId{SceneKind::Working});
			}
			break;
		case base::notify::Notice::Kind::ClearWorking:
			// Does not pop here: Notices::tick is what pops the working scene, once armed()
			// reports false -- see that method's doc.
			//
			// KNOWN LIMITATION, and it is already live: this clear is unconditional and
			// unrefcounted. There is one WorkingScene and no record of who armed it, so when two
			// subsystems have a Kind::Working up at once, whichever raises ClearWorking first takes
			// the other's animation down and leaves it working with no indicator. Two raisers
			// exist today: `PlaybackHandler::doSongSwap` (via
			// `notice_working`, `util/notify.h`) and the scene browsers' listings
			// (`ui/scenes/browser/core/file_browse.cpp`), and a song swap can overlap a directory listing.
			// Closing it means a refcount, or an owner token on the arm/clear pair, so a clear from
			// a subsystem that did not arm the current animation is ignored. That would change the meaning of
			// every existing raise.
			working_.clear();
			// `OLED::removeWorkingAnimation` also takes down a `NOTIFICATION` popup
			// (`oled.cpp`), so the banner goes with it -- a no-op when none is stacked.
			stack_.remove(SceneKind::Notification);
			if (const NotificationSink* sink = g_notification_sink;
			    sink != nullptr && sink->remove_working != nullptr) {
				sink->remove_working();
			}
			break;
		case base::notify::Notice::Kind::CancelPopup:
			// `remove`, not `pop`: a popup is `input_transparent()`, so a scene pushed above a
			// live popup is there legitimately (its own `Push` landed above a layer that never
			// took input) and must not be taken down just because the popup itself is being
			// cancelled. `remove(kind)` excises only the popup and closes the gap; a no-op when
			// no popup is stacked at all.
			// Legacy's `cancelPopup()` is `removePopup()` (`oled.h`), which clears the one popup
			// slot whatever its type (`oled.cpp`) -- so it takes the banner and the knob popup down too.
			take_slot_for(SceneKind::Null);
			if (const NotificationSink* sink = g_notification_sink; sink != nullptr && sink->cancel_popup != nullptr) {
				sink->cancel_popup();
			}
			break;
		case base::notify::Notice::Kind::Notification: {
			// Legacy's `display->displayNotification(title, value)` (`HorizontalMenu::displayNotification` in
			// `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`). With a sink installed this *is* that call,
			// in legacy's own popup slot -- the same call legacy's `drain_notifications` makes for this kind, so it
			// does not matter which consumer popped it. With none, the port's banner stands in for the slot. See
			// `NotificationSink`.
			const NotificationSink* sink = g_notification_sink;
			if (sink != nullptr && sink->show != nullptr) {
				sink->show(n.notification_title(), n.notification_value());
				break;
			}
			notification_.show(n.notification_title(), n.notification_value(), now_ms);
			// One popup slot: `OLED::displayNotification`'s `setupPopup(PopupType::NOTIFICATION, ...)` overwrites
			// whatever popup held it, so a live `PopupScene` or knob popup goes.
			take_slot_for(SceneKind::Notification);
			// Pushed -- and, when a banner is already up, removed first and pushed again, where the
			// popup case re-targets its entry in place. Legacy's replacement is a redraw as well as a
			// rewrite (`displayNotification` ends in `markChanged()`, `oled.cpp`), and a stack
			// change is what makes the shell repaint on a tick with no input
			// (`Shell::tick`'s `changed_since_last_query`); an in-place rewrite would leave the old
			// title on the panel until something else asked for a frame. It also lands the banner on
			// top, where legacy composites its popup: after the console, last (`OLED::sendMainImage` in `oled.cpp`).
			// `remove` is a no-op, and flags nothing, when no banner is stacked.
			stack_.remove(SceneKind::Notification);
			stack_.push(SceneId{SceneKind::Notification});
			break;
		}
		case base::notify::Notice::Kind::CancelNotification: {
			// Legacy's guarded cancel,
			// `if (display->hasPopupOfType(PopupType::NOTIFICATION)) { display->cancelPopup(); }`
			// (`HorizontalMenu::switchHorizontalMenu` and `::endSession` in
			// `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`). With a sink, that call; with none, removing
			// the banner is the same guard -- it can only ever take down a notification, never a `PopupScene` or a
			// console line.
			const NotificationSink* sink = g_notification_sink;
			if (sink != nullptr && sink->cancel != nullptr) {
				sink->cancel();
				break;
			}
			stack_.remove(SceneKind::Notification);
			break;
		}
		}
	}
}

void Notices::show_popup(std::string_view text, uint8_t popup_type, uint32_t now_ms) {
	const uint8_t type = popup_type_of(popup_type);
	// `Kind::Text`: an `Action::Kind::Popup` draws the same popup a text notice does, through this
	// same funnel -- see this method's own doc -- so that is the kind `.state` reports for it.
	show_popup_with_timeout(text, type, now_ms, timeout_for(type), base::notify::Notice::Kind::Text, 0);
	// Not raised as a notice, so the slot's owner hears it here.
	base::notify::popup_slot_taken();
}

void Notices::take_slot_for(SceneKind keep) {
	std::array<SceneKind, 4> others{};
	size_t count = 0;
	for (Scene* scene : stack_.scenes()) {
		if (scene->in_popup_slot() && scene->kind() != keep && count < others.size()) {
			others[count++] = scene->kind();
		}
	}
	for (size_t i = 0; i < count; ++i) {
		stack_.remove(others[i]);
	}
}

void Notices::keep_newest_in_slot() {
	SceneKind newest = SceneKind::Null;
	for (Scene* scene : stack_.scenes()) {
		if (scene->in_popup_slot()) {
			newest = scene->kind();
		}
	}
	if (newest == SceneKind::Null) {
		return;
	}
	const bool popup_goes = newest != SceneKind::Popup && std::ranges::any_of(stack_.scenes(), [](const Scene* scene) {
		                        return scene->kind() == SceneKind::Popup;
	                        });
	take_slot_for(newest);
	if (popup_goes) {
		base::notify::popup_gone(std::exchange(shown_token_, 0));
	}
}

void Notices::show_popup_with_timeout(std::string_view text, uint8_t popup_type, uint32_t now_ms, uint32_t timeout_ms,
                                      base::notify::Notice::Kind kind, base::notify::PopupToken token) {
	last_notice_kind_ = kind;
	shown_token_ = token;
	// One popup slot: `popupText` -> `setupPopup` overwrites a `NOTIFICATION` popup like any other
	// (`oled.cpp`), so a live banner or knob popup goes.
	take_slot_for(SceneKind::Popup);
	// `PopupScene::show` fully overwrites text/type/timeout on every call, whatever the previous
	// call's persistence was -- exactly as legacy's OLED::popupText unconditionally sets or unsets
	// TimerName::DISPLAY for *this* call (`oled.cpp`), never consulting the popup's prior
	// state. A later non-persistent notice replacing a still-persistent one therefore ends the
	// persistence the same way legacy does: not by any special "cancel persistence" step, but
	// because the replacement simply never re-arms it.
	popup_.show(text, popup_type, now_ms, timeout_ms);
	// Re-targets the existing popup entry wherever it sits, rather than testing only `top()`: a
	// scene may have been legitimately `Push`ed above a live popup (it is `input_transparent()`, so
	// that scene still has input), and testing `top()` alone would read that scene's kind, not the
	// popup's, and push a second `SceneKind::Popup` entry pointing at this same instance.
	// Re-targeting in place changes no stack, so it raises `popup_retargeted_` for `Shell::tick` to
	// repaint on.
	bool popup_stacked = false;
	for (Scene* scene : stack_.scenes()) {
		if (scene->kind() == SceneKind::Popup) {
			popup_stacked = true;
			break;
		}
	}
	if (popup_stacked) {
		popup_retargeted_ = true;
		popup_retargets_++;
	}
	else {
		stack_.push(SceneId{SceneKind::Popup});
	}
}

void Notices::tick(uint32_t now_ms, uint32_t dt_ms) {
	(void)dt_ms;
	now_ms_ = now_ms;
	console_.set_now(now_ms);
	// All three are `remove(kind)` rather than "pop while it is the top" or "pop by kind": a popup,
	// the working animation and the console strip are all `input_transparent()`, so a scene pushed
	// over any of them got there legitimately and must not be taken down just because the notice
	// beneath it expires or clears. `remove(kind)` excises only the notice scene and closes the gap.
	// None of the three is guarded on the scene being stacked at all -- `SceneStack::remove` for a
	// kind that is not there touches nothing and does not flag the stack as changed either, so
	// calling it on every tick costs one downward scan.
	// `OLED::timerRoutine`: while the working animation runs, the popup's timer animates it
	// instead of removing the popup.
	keep_newest_in_slot();
	if (!working_.armed() && popup_.expired(now_ms) && stack_.remove(SceneKind::Popup)) {
		base::notify::popup_gone(std::exchange(shown_token_, 0));
	}
	if (!working_.armed()) {
		stack_.remove(SceneKind::Working);
	}
	// `Kind::Console`'s `drain()` case pushes this scene (self-managing, like the two above), so this
	// is its matching removal: once every line it ever showed has expired, the entry must not sit on
	// the stack. `any_active` is content-level (per line), unlike `popup_.expired()`/
	// `working_.armed()`, so this is the same level test the two above are, just phrased over three
	// lines instead of one.
	if (!console_.showing()) {
		stack_.remove(SceneKind::Console);
	}
	// The banner's 2000 ms `DISPLAY` timer: `OLED::timerRoutine`'s `removePopup()` on expiry
	// (`UITimerManager::routine` in `gui/ui_timer_manager.cpp`), which runs only when no working animation is running
	// (`oled.cpp`) -- while one is, the banner stays until `removeWorkingAnimation` takes it
	// down (`OLED::removeWorkingAnimation`), `drain()`'s `ClearWorking` case. A no-op when no banner is stacked.
	if (!working_.armed() && notification_.expired(now_ms)) {
		stack_.remove(SceneKind::Notification);
	}
}

void Notices::disarm_working() {
	working_.clear();
	stack_.remove(SceneKind::Working);
}

std::optional<uint32_t> Notices::next_timer() const {
	std::optional<uint32_t> next;
	const auto consider = [&next](std::optional<uint32_t> in) {
		if (in.has_value()) {
			next = next.has_value() ? std::min(*next, *in) : *in;
		}
	};
	// The working animation holds the popup and the banner past their time (`tick()`). The console's lines are the
	// console scene's own timer (`ConsoleScene::next_timer`).
	const bool held = working_.armed();
	for (const Scene* scene : stack_.scenes()) {
		if (scene->kind() == SceneKind::Popup && !held) {
			consider(popup_.remaining_ms(now_ms_));
		}
		else if (scene->kind() == SceneKind::Notification && !held) {
			consider(notification_.remaining_ms(now_ms_));
		}
	}
	return next;
}

std::optional<Notices::ShownPopup> Notices::shown_popup(uint32_t now_ms) const {
	const bool stacked =
	    std::ranges::any_of(stack_.scenes(), [](const Scene* s) { return s->kind() == SceneKind::Popup; });
	if (!stacked || popup_.expired(now_ms)) {
		return std::nullopt;
	}
	return ShownPopup{.text = std::string{popup_.text()},
	                  .popup_type = popup_.popup_type(),
	                  .remaining_ms = popup_.remaining_ms(now_ms)};
}

uint32_t Notices::timeout_for(uint8_t popup_type) const {
	(void)popup_type; // Flat across every PopupType -- see this method's doc for the citation.
	return kPopupTimeoutMs;
}

} // namespace deluge::ui::shell
