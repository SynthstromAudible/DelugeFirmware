#include "ui/shell/notices.h"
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

/// Legacy's per-console-line lifetime. `OLED::setupConsole` (`oled.cpp`) gives a new
/// console item `timeoutTime = AudioEngine::audioSampleTimer + 52000` samples ("1 and a bit
/// seconds") before it starts scrolling off; the scroll-off itself then steps one
/// pixel row at a time on `TimerName::OLED_CONSOLE`, rescheduled every
/// `CONSOLE_ANIMATION_FRAME_TIME_SAMPLES` (`6 * 44` = 264 samples, `oled.cpp`) -- the same
/// macro `consoleText` uses to arm the timer's first interval (`oled.cpp`) and the scroll-off
/// loop uses to reschedule each subsequent pixel row (`OLED::consoleTimerEvent` in `oled.cpp`). At the board's fixed
/// 44100 Hz sample rate that is `52000 / 44100 * 1000` = ~1179.14ms of full-strength life per
/// line before it starts to go, and `264 / 44100 * 1000` = ~5.99ms per scroll-off row. This port
/// has no pixel-scroll animation -- `ConsoleScene` keeps up to `kMaxLines` whole lines and simply
/// stops drawing one once its time is up -- so `kConsoleLineMs` is the display lifetime
/// (rounded to the nearest millisecond, 1179), not the scroll-off frame interval.
inline constexpr uint32_t kConsoleLineMs = 1179;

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

void ConsoleScene::append(std::string_view line, uint32_t now_ms, uint8_t popup_type) {
	for (size_t i = kMaxLines - 1; i > 0; i--) {
		lines_[i] = lines_[i - 1];
	}
	Line& l = lines_[0];
	copy_bounded(l.text, sizeof(l.text), line);
	l.expire_ms = now_ms + kConsoleLineMs;
	now_ms_ = now_ms;
	l.active = true;
	l.popup_type = popup_type;
}

bool ConsoleScene::any_active(uint32_t now_ms) const {
	for (const Line& line : lines_) {
		// Difference form for the same wrap reason as `render_oled`'s own per-line check and
		// `PopupScene::expired()`: see either for why an absolute compare would misread a line
		// appended just before the clock wraps as already gone.
		if (line.active && static_cast<int32_t>(now_ms - line.expire_ms) < 0) {
			return true;
		}
	}
	return false;
}

std::optional<uint32_t> ConsoleScene::remaining_ms(uint32_t now_ms) const {
	std::optional<uint32_t> next;
	for (const Line& line : lines_) {
		// Difference form, as `any_active`; a line already past its time is skipped, not answered as 0.
		const auto left = static_cast<int32_t>(line.expire_ms - now_ms);
		if (line.active && left > 0) {
			next = next.has_value() ? std::min(*next, static_cast<uint32_t>(left)) : static_cast<uint32_t>(left);
		}
	}
	return next;
}

void ConsoleScene::render_oled(SurfaceRole role, ui::widgets::oled::OledFrame& frame) {
	if (role != SurfaceRole::Main) {
		return;
	}
	// Stack from the bottom of the frame upward, newest line lowest -- legacy's own console
	// grows the same way (`OLED::setupConsole` places a new item below the existing ones).
	//
	// `text_height_for(Apple7)`, NOT a hand-picked 7: `FontId::Apple7` draws at height 9
	// (`ui/widgets/core/metrics.h`'s own note -- the Apple ][ face's "Up" variant, one row lower than its
	// 7-8 sibling, and 9 is what this `FontId` means). A hard-coded 7 clipped the glyphs' bottom
	// row inside every `region` below: with the row gone, `E` and `F` render pixel-identical, which a
	// set-pixel-count assertion alone cannot catch.
	const int32_t kLineHeight = ui::widgets::oled::text_height_for(ui::gfx::oled::FontId::Apple7);
	int32_t y = frame.bounds().h;
	for (const Line& line : lines_) {
		// Difference form for the same wrap reason as `PopupScene::expired`: a line appended just
		// before the clock wraps has a wrapped (small) `expire_ms`, which an absolute compare reads
		// as already gone -- the line would be skipped on its first render and never shown at all.
		if (!line.active || static_cast<int32_t>(frame.now_ms() - line.expire_ms) >= 0) {
			continue;
		}
		y -= kLineHeight;
		frame.region({0, y, frame.bounds().w, kLineHeight}, false, [&](ui::widgets::oled::OledFrame& region) {
			ui::widgets::oled::text(region, region.bounds(), line.text,
			                        ui::widgets::oled::TextStyle{ui::gfx::oled::FontId::Apple7});
		});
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
	if (!console_.any_active(now_ms)) {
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
