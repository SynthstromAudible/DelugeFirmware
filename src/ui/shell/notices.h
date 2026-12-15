#pragma once
#include "base/notify/notice_queue.h"
#include "ui/gfx/oled/canvas.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/shell/scene_stack.h"
#include "ui/shell/service.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/oled/popup.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::ui::shell {

/// @name Legacy PopupType, mirrored numerically
///
/// `src/deluge/hid/display/display.h` (the `enum class PopupType`, no explicit values):
/// `NONE=0, GENERAL=1, LOADING=2, PROBABILITY=3, ITERANCE=4, FILL=5, SWING=6, TEMPO=7,
/// QUANTIZE=8, THRESHOLD_RECORDING_MODE=9, NOTIFICATION=10`.
///
/// `src/ui/shell` may not include `hid/display` (`scripts/layers.toml`'s `shell-includes-outside`
/// rule), so the numbers are reproduced here rather than named from the real enum -- exactly as
/// `shell::Action::popup_type` already documents doing for the same reason. `Notice::popup_type`
/// (`base/notify/notice_queue.h`) is a bare `uint8_t` for the same boundary reason, and
/// `notify_drain.cpp`'s `popup_type_of()` folds 0 ("unspecified") to `GENERAL`, never to `NONE` --
/// `Notices::popup_type_of` below does the same.
/// @{
inline constexpr uint8_t kPopupTypeNone = 0;
inline constexpr uint8_t kPopupTypeGeneral = 1;
inline constexpr uint8_t kPopupTypeNotification = 10;
/// @}

/// @brief The name of legacy popup type \p popup_type, for `.state` "scene Popup/<type>" lines.
///
/// The eleven values the mirror above enumerates, spelled in this layer's `PascalCase` rather than
/// legacy's `SCREAMING_CASE`; a value outside that range has no name and is spelled by the caller.
/// @param popup_type The legacy `PopupType` value, as a bare `uint8_t`.
/// @return A static, NUL-terminated name, or nullptr for a value the mirror does not cover.
const char* popup_type_name(uint8_t popup_type);

/// @brief The name of notice kind \p k, for `.state` "notice <Kind> <arg>" lines.
/// @param k The kind to name.
/// @return A static, NUL-terminated name; never null (`Notice::Kind` has no unnamed values).
const char* notice_kind_name(base::notify::Notice::Kind k);

/// @brief A transient message drawn over whatever is beneath it: legacy's `OLED::popupText`/
///        `displayPopup`, ported to the shell's `Scene` vocabulary.
///
/// Owned by the application (typically as part of its scene table) and driven entirely through
/// `show()`/`expired()` by `Notices`; a `PopupScene` never reads the notice queue itself.
class PopupScene final : public Scene {
public:
	SceneKind kind() const override { return SceneKind::Popup; }

	/// @brief Replace the popup's contents and (re)arm its timeout.
	/// @param text       The text to show; copied into a 48-byte buffer (`Notice::text`'s own
	///                    size), truncated if longer.
	/// @param popup_type The legacy `PopupType` value, as a bare `uint8_t` -- see the numbering
	///                    above. Selects `Framed` vs. `Notification` in `render_oled`.
	/// @param now_ms     The tick's wall clock, from which the expiry deadline is computed.
	/// @param timeout_ms How long until this popup should be popped; 0 means persistent (never
	///                    expires on its own -- `expired()` always reports false).
	void show(std::string_view text, uint8_t popup_type, uint32_t now_ms, uint32_t timeout_ms);

	/// @brief Has this popup's timeout elapsed?
	/// @param now_ms The tick's wall clock.
	/// @return False for a persistent popup (`timeout_ms == 0` at the last `show()`); otherwise
	///         true once \p now_ms reaches the deadline `show()` computed.
	bool expired(uint32_t now_ms) const;

	/// @brief How long the popup has left at @p now_ms, for a host handing it to another display.
	/// @param now_ms The tick's wall clock.
	/// @return `std::nullopt` for a persistent popup (`timeout_ms == 0` at the last `show()`); otherwise the
	///         milliseconds to its deadline, 0 once it has passed.
	std::optional<uint32_t> remaining_ms(uint32_t now_ms) const;

	/// @brief The text last shown, for `.state` "notice" lines and specs.
	/// @return A NUL-terminated pointer into this scene's own 48-byte buffer.
	const char* text() const { return text_; }

	/// @brief The legacy `PopupType` the last `show()` selected, for `.state` "scene Popup/<type>"
	///        lines and specs.
	/// @return The type value, already folded (0 -> `General`) by whoever called `show()`.
	uint8_t popup_type() const { return popup_type_; }

	void render_oled(SurfaceRole role, ui::widgets::oled::OledFrame& frame) override;
	/// @brief Transparent on every surface: legacy draws a popup onto the image the UI beneath left
	///        (`OLED::sendMainImage`, `hid/display/oled.cpp`), so around its window the screen
	///        still shows that UI, and the shell has to draw the scene below first.
	bool oled_transparent(SurfaceRole role) const override;
	/// @brief A grid overlay that paints nothing.
	///
	/// Legacy's popups, console lines and working animation are OLED-only: `sendMainImage`
	/// composites them into the display image (`hid/display/oled.cpp`) and the pads carry
	/// on rendering whatever view is underneath. This is how the shell says the same thing --
	/// `Shell::render_grid` picks its base as the topmost scene that is *not* a grid overlay, so
	/// without this a pushed notice would become the base, and (having no `render_grid` of its
	/// own) would leave the pads black.
	///
	/// @return Always true.
	bool is_grid_overlay() const override { return true; }
	/// @brief Never takes the input of the scene it is drawn over.
	///
	/// Legacy routes nothing to a popup, a console line or the working animation: they are images,
	/// not UIs. See `Scene::input_transparent`.
	/// @return Always true.
	bool input_transparent() const override { return true; }
	[[nodiscard]] bool in_popup_slot() const override { return true; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }

private:
	/// @brief `Framed` for every legacy `PopupType` except `NOTIFICATION` -- exactly
	///        `OLED::setupPopup`'s own branch (`oled.cpp`: draws the rounded border unless
	///        `type == PopupType::NOTIFICATION`). `PopupStyle::Permanent` is never selected here:
	///        it is `drawPermanentPopupLookingText`'s own, separate call path
	///        (`origin/main:src/deluge/gui/views/session_view.cpp`,
	///        `origin/main:src/deluge/gui/views/automation_view.cpp`, `stem_export.cpp`), never reached through
	///        `Notice`/ `notify_drain.cpp`, so a persistent (`timeout_ms == 0`) popup still draws `Framed`/
	///        `Notification` rather than switching style.
	static ui::widgets::oled::PopupStyle style_for(uint8_t popup_type);

	/// Room for a translated popup's whole text, which legacy draws uncut (up to the wrap's eight lines).
	char text_[160] = {};
	uint8_t popup_type_ = kPopupTypeGeneral;
	uint32_t timeout_ms_ = 0;
	uint32_t deadline_ms_ = 0;
};

/// @brief The console strip: legacy's `OLED::consoleText`. Each line is a boxed item stacked below the others at the
///        panel's foot, lifting them as it comes; an item that has had its time clears and shrinks from its top, one
///        row per animation step, until it is gone.
///
/// The strip keeps its own image, as legacy's `console` canvas did, because the animation moves pixels: an item's
/// text is drawn once and then shifted, never redrawn. Time is legacy's audio-sample clock, derived from the tick's
/// milliseconds, so the steps fall where `TimerName::OLED_CONSOLE` put them.
class ConsoleScene final : public Scene {
public:
	/// Legacy's `MAX_NUM_CONSOLE_ITEMS`.
	static constexpr size_t kMaxItems = 4;

	SceneKind kind() const override { return SceneKind::Console; }

	/// @brief Add a line below the ones showing, as legacy's `consoleText` does.
	/// @param line       The text; wrapped to the strip's width, at most as many lines as fit the panel.
	/// @param now_ms     The tick's wall clock.
	/// @param popup_type The raising notice's `Notice::popup_type`; unused by the strip.
	void append(std::string_view line, uint32_t now_ms, uint8_t popup_type);

	/// @brief Run every animation step due by @p now_ms; `Notices::tick` calls it every tick.
	/// @param now_ms The tick's wall clock.
	void set_now(uint32_t now_ms);

	/// @brief Does the strip show anything, as of the last `set_now()` or `append()`? `Notices::tick` takes the scene
	///        off the stack once it does not.
	/// @return True while any item is on the panel.
	[[nodiscard]] bool showing() const { return count_ > 0; }

	/// @brief How long until the strip's next animation step.
	/// @param now_ms The wall clock to measure from.
	/// @return Milliseconds, at least 1; `std::nullopt` when nothing is showing.
	[[nodiscard]] std::optional<uint32_t> remaining_ms(uint32_t now_ms) const;

	/// @brief The next animation step, legacy's `TimerName::OLED_CONSOLE`; each step repaints.
	/// @return Milliseconds from the last `set_now()` or `append()`, or `std::nullopt` when nothing is showing.
	std::optional<uint32_t> next_timer() const override { return remaining_ms(now_ms_); }

	void render_oled(SurfaceRole role, ui::widgets::oled::OledFrame& frame) override;
	/// @brief Always transparent: the console draws only its own strip and leaves the rest of the
	///        surface for the scene beneath, which must still be drawn.
	bool oled_transparent(SurfaceRole) const override { return true; }
	/// @brief A grid overlay that paints nothing.
	///
	/// Legacy's popups, console lines and working animation are OLED-only: `sendMainImage`
	/// composites them into the display image (`hid/display/oled.cpp`) and the pads carry
	/// on rendering whatever view is underneath. This is how the shell says the same thing --
	/// `Shell::render_grid` picks its base as the topmost scene that is *not* a grid overlay, so
	/// without this a pushed notice would become the base, and (having no `render_grid` of its
	/// own) would leave the pads black.
	///
	/// @return Always true.
	bool is_grid_overlay() const override { return true; }
	/// @brief Never takes the input of the scene it is drawn over.
	///
	/// Legacy routes nothing to a popup, a console line or the working animation: they are images,
	/// not UIs. See `Scene::input_transparent`.
	/// @return Always true.
	bool input_transparent() const override { return true; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }

private:
	/// One line's box, in panel rows; legacy's `ConsoleItem`.
	struct Item {
		uint32_t timeout_samples = 0; ///< When the item starts to go.
		int16_t min_y = 0;
		int16_t max_y = 0;
		bool cleared = false; ///< Its text erased, as it starts to go.
	};

	/// @brief Make room for a new item @p height rows tall and draw its box sides; legacy's `setupConsole`.
	/// @return The new item's top row.
	int32_t setup(int32_t height, uint32_t now_samples);
	/// @brief One animation step at @p at_samples; legacy's `consoleTimerEvent`. Re-arms or disarms the next.
	void step(uint32_t at_samples);
	/// @brief The line over the topmost item; legacy's `drawConsoleTopLine`.
	void draw_top_line();
	/// @brief Shift the strip's image up @p delta rows; legacy's `moveAreaUpCrude`.
	void move_area_up(int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int32_t delta);

	gfx::oled::OwnedCanvas<gfx::oled::kDelugeOled> image_;
	/// Index 0 is the newest item, at the bottom.
	Item items_[kMaxItems]{};
	int32_t count_ = 0;
	/// When the next step is due, in samples; meaningful while `armed_`.
	uint32_t due_samples_ = 0;
	bool armed_ = false;
	/// The clock `next_timer()` measures from.
	uint32_t now_ms_ = 0;
};

/// @brief The "busy, please wait" corner animation: legacy's `updateWorkingAnimation`/
///        `displayWorkingAnimation`, drawn through the toolkit's `ui::widgets::oled::working()`.
class WorkingScene final : public Scene {
public:
	SceneKind kind() const override { return SceneKind::Working; }

	/// @brief Arm the animation and (re)anchor its clock.
	/// @param word   Legacy's direction switch: `"Loading"` runs right-to-left, anything else
	///               (`"Saving"`) left-to-right; copied into an 8-byte buffer, truncated if
	///               longer. See `ui::widgets::oled::working` -- nothing is printed.
	/// @param now_ms The tick's wall clock; the animation clock's own anchor is derived from this
	///               by `ui::widgets::oled::working` on the next `render_oled`, not stored eagerly here.
	void arm(std::string_view word, uint32_t now_ms);
	/// @brief Disarm the animation. Does not touch the scene stack -- see `Notices::tick`, which
	///        is what pops this scene once `armed()` goes false.
	void clear();
	/// @brief Is the animation currently armed?
	/// @return True from `arm()` until the next `clear()`.
	bool armed() const { return armed_; }

	void render_oled(SurfaceRole role, ui::widgets::oled::OledFrame& frame) override;
	/// @brief Always transparent: the animation draws only its own corner box.
	bool oled_transparent(SurfaceRole) const override { return true; }
	/// @brief A grid overlay that paints nothing.
	///
	/// Legacy's popups, console lines and working animation are OLED-only: `sendMainImage`
	/// composites them into the display image (`hid/display/oled.cpp`) and the pads carry
	/// on rendering whatever view is underneath. This is how the shell says the same thing --
	/// `Shell::render_grid` picks its base as the topmost scene that is *not* a grid overlay, so
	/// without this a pushed notice would become the base, and (having no `render_grid` of its
	/// own) would leave the pads black.
	///
	/// @return Always true.
	bool is_grid_overlay() const override { return true; }
	/// @brief Never takes the input of the scene it is drawn over.
	///
	/// Legacy routes nothing to a popup, a console line or the working animation: they are images,
	/// not UIs. See `Scene::input_transparent`.
	/// @return Always true.
	bool input_transparent() const override { return true; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }

private:
	char word_[8] = {};
	bool armed_ = false;
	widgets::core::Blink blink_{};
};

/// @brief Where a `Notice::Kind::Notification` goes when the application owns a legacy display, and how
///        the cancels reach that display: plain function pointers, installed once at boot.
///
/// Legacy draws the horizontal-menu notification in its display's single popup slot, typed `PopupType::NOTIFICATION`
/// (`OLED::displayNotification` in `hid/display/oled.cpp`), and other legacy code keys on that slot being occupied --
/// `View::displayModEncoderValuePopup` only re-reads its change cache while a `NOTIFICATION` popup is up
/// (`gui/views/view.cpp`). In the application two consumers pop the one notice queue, legacy's `drain_notifications`
/// and `Notices::drain`, so a notification either of them draws differently lands differently. With a sink installed,
/// `Notices::drain` hands the notice to legacy's own slot instead of drawing it, which is exactly what the other
/// consumer does, so whichever pops it the result is the same legacy call.
///
/// `src/ui/shell` may not include legacy, so the sink is inverted into pointers the application
/// installs (`gui/ui/shell_notification_sink.cpp`); a board with no legacy display installs none,
/// and `Notices` draws `NotificationScene` itself.
struct NotificationSink {
	/// @brief Show the banner. Both arguments are NUL-terminated (`Notice::notification_title`/
	///        `notification_value`); @p value is empty for a title-only notification.
	void (*show)(const char* title, const char* value) = nullptr;
	/// @brief Take the banner down, if one is up.
	void (*cancel)() = nullptr;
	/// @brief Clear legacy's popup slot, whatever it holds (`Notice::Kind::CancelPopup`). A popup legacy drew before
	///        the guest became current is still in that slot, and its cancel may be popped here.
	void (*cancel_popup)() = nullptr;
	/// @brief Take down legacy's working animation (`Notice::Kind::ClearWorking`), for the same reason.
	void (*remove_working)() = nullptr;
};

/// @brief Install the notification sink, or `nullptr` to remove it (a spec must be able to take
///        back down whatever it installed).
/// @param sink The sink, which must outlive its installation.
void set_notification_sink(const NotificationSink* sink);

/// @return The installed notification sink, or `nullptr` if none is.
const NotificationSink* notification_sink();

/// @brief The one-line "title: value" banner pinned to the top of the panel: legacy's
///        `OLED::displayNotification`, for a shell with no
///        notification sink.
///
/// Driven entirely by `Notices`, like the three scenes above. What it ports, statement by
/// statement:
///   * **Position and pixels.** `render_oled` is `ui::widgets::oled::notification`,
///     that function's own transcription: the band from `OLED_MAIN_TOPMOST_PIXEL` to
///     `+ kTextSpacingY + 1`, inverted (`OLED::displayNotification` in `oled.cpp`).
///   * **Lifetime.** `uiTimerManager.setTimer(TimerName::DISPLAY, 2000)` (in `OLED::displayNotification`), whose
///     expiry runs `OLED::timerRoutine` (`UITimerManager::routine` in `gui/ui_timer_manager.cpp`) and, with no working
///     animation, `removePopup()`. `kNotificationMs`; `Notices::tick` removes the
///     scene once `expired()` **and** the working animation is not armed -- while one runs,
///     `timerRoutine` animates instead, and the banner stays until `removeWorkingAnimation` takes it
///     down (`oled.cpp`), which is `Notices::drain`'s `ClearWorking` case.
///   * **Replacement.** `setupPopup` overwrites the one slot's `oledPopupWidth`/`popupType` and clears the area
///     (`oled.cpp`), and `setTimer` re-arms `DISPLAY`: a second notification rewrites the banner and restarts the 2000
///     ms, and `Notices::drain` removes the scene and pushes it again so the shell repaints (`markChanged()` in
///     `OLED::displayNotification`, `oled.cpp`). See `Notices::drain` for the slot it shares with `PopupScene`.
class NotificationScene final : public Scene {
public:
	/// Legacy's `TimerName::DISPLAY` duration for a notification (`OLED::displayNotification`).
	static constexpr uint32_t kNotificationMs = 2000;

	SceneKind kind() const override { return SceneKind::Notification; }

	/// @brief Replace the banner's contents and re-arm its lifetime.
	/// @param title  Copied into a 48-byte buffer (`Notice::text`'s own size), truncated if longer.
	/// @param value  Likewise; empty for a title-only notification.
	/// @param now_ms The tick's wall clock; the banner expires at `now_ms + kNotificationMs`.
	void show(std::string_view title, std::string_view value, uint32_t now_ms);

	/// @brief Has the banner's 2000 ms elapsed?
	/// @param now_ms The tick's wall clock.
	/// @return True once @p now_ms reaches the deadline the last `show()` computed.
	bool expired(uint32_t now_ms) const;

	/// @brief How long the banner has left.
	/// @param now_ms The tick's wall clock.
	/// @return Milliseconds until `expired()` turns true; 0 once it has.
	uint32_t remaining_ms(uint32_t now_ms) const;

	/// @return The title last shown, NUL-terminated.
	const char* title() const { return title_; }
	/// @return The value last shown, NUL-terminated; empty for a title-only notification.
	const char* value() const { return value_; }

	void render_oled(SurfaceRole role, ui::widgets::oled::OledFrame& frame) override;
	/// @brief Always transparent: it draws its eleven-row top band on `Main` and nothing on any
	///        other surface, so every surface still needs the scene beneath. Legacy composites
	///        the popup over the running UI's image (`OLED::sendMainImage`, `oled.cpp`).
	bool oled_transparent(SurfaceRole) const override { return true; }
	/// @brief A grid overlay that paints nothing -- see `PopupScene::is_grid_overlay`.
	/// @return Always true.
	bool is_grid_overlay() const override { return true; }
	/// @brief Never takes input: legacy routes nothing to a popup image -- see
	///        `PopupScene::input_transparent`.
	/// @return Always true.
	bool input_transparent() const override { return true; }
	[[nodiscard]] bool in_popup_slot() const override { return true; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }

private:
	char title_[48] = {};
	char value_[48] = {};
	uint32_t deadline_ms_ = 0;
};

/// @brief Bridges `notify::NoticeQueue` to the shell's scene stack: the tick-context service that
///        drains raised notices into the four overlay scenes above (or, for a notification, the
///        installed `NotificationSink`), and polls them for expiry/clearing every tick.
///
/// A `Service` rather than a `Scene`: `Notices` is not itself pushed or popped, has no render
/// surface of its own, and -- unlike a `Scene` -- is allowed to call `SceneStack::push`/`pop`
/// directly, which is exactly what draining a notice and expiring a popup need to do.
class Notices final : public Service {
public:
	/// @param stack   The scene stack `Notices` pushes/pops the popup and working scenes on.
	/// @param profile The board profile `text`/`error_text` resolve string/error ids through.
	/// @param popup   The popup scene `drain()`/`tick()`/`show_popup()` drive.
	/// @param console The console scene `drain()` appends to.
	/// @param working The working scene `drain()`/`tick()` arm, clear, and pop.
	/// @param notification The banner `drain()` shows and `tick()` expires when no
	///                     `NotificationSink` is installed.
	Notices(SceneStack& stack, const BoardProfile& profile, PopupScene& popup, ConsoleScene& console,
	        WorkingScene& working, NotificationScene& notification)
	    : stack_(stack), profile_(profile), popup_(popup), console_(console), working_(working),
	      notification_(notification) {}

	/// @brief Pop every notice off \p queue and apply it.
	///
	/// `Notice::Kind::Error` resolves to a popup through `show_popup()`, always at `General`, ignoring \p n.popup_type
	/// -- legacy's `displayError` reaches `displayPopup` with its default `type = GENERAL` (`Display::displayPopup`'s
	/// default in `hid/display/display.h`) -- *unless* \p n.error_code is legacy's `Error::NONE` or
	/// `Error::ABORTED_BY_USER`, which `OLED::displayError` suppresses entirely (`return;` before ever reaching
	/// `displayPopup`); this drops the notice the same way, showing nothing. `Kind::Text` also resolves to a popup, but
	/// not always through the plain `show_popup()` path: a `persistent` text notice never times out (`OLED::popupText`
	/// in `oled.cpp`, `unsetTimer(TimerName::DISPLAY)`) while every other gets the ordinary `timeout_for()` duration --
	/// carried to `PopupScene::show`'s own `timeout_ms == 0` persistence, via the private helper
	/// `show_popup_with_timeout()` both this case and the public `show_popup()` below share.
	/// `Kind::Console` appends to the console scene; `Kind::Working`/`Kind::ClearWorking` arm/clear the working scene
	/// (and push it, on the way up, the first time it is armed); `Kind::CancelPopup` excises the popup scene by kind,
	/// wherever it sits -- including a still-persistent one, exactly as legacy's `cancelPopup()`/`removePopup()`
	/// (`oled.cpp`) does not consult the timer state either. This is `SceneStack::remove`, not `pop`: a popup is
	/// `input_transparent()`, so an application `Push` can legitimately land above a live one, and cancelling the popup
	/// must not take that scene down with it -- it excises just the popup and closes the gap, leaving whatever else is
	/// on the stack exactly where it was. A no-op when no popup is stacked at all.
	///
	/// `Kind::Notification` is legacy's `display->displayNotification(title, value)`. With a `NotificationSink`
	/// installed it calls `sink->show(title, value)` and pushes nothing -- the application's sink is that legacy call,
	/// which legacy's own `drain_notifications` makes for the same kind, so the result does not depend on which
	/// consumer popped the notice. With none, it shows `NotificationScene` (rewritten, lifetime re-armed, and removed
	/// and pushed again when already up, so the rewrite reaches the panel on a tick with no input). Legacy has one
	/// popup slot shared by `displayPopup` and `displayNotification` (`OLED::setupPopup`, `oled.cpp`), so without a
	/// sink the banner and `PopupScene` displace each other: a notification removes a live popup, and `Error`/`Text`
	/// (through `show_popup_with_timeout`) remove a live banner. `CancelPopup` removes the banner too (`removePopup`
	/// has no type test, `oled.cpp`), and so does `ClearWorking` (`removeWorkingAnimation`, `oled.cpp`).
	/// `Kind::CancelNotification` is the guarded cancel (`HorizontalMenu::switchHorizontalMenu` and `::endSession` in
	/// `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`): `sink->cancel()` with a sink,
	/// `stack_.remove(SceneKind::Notification)` without -- which can only ever take down a notification, the guard's
	/// own meaning.
	///
	/// Every string id and error code here is resolved through `BoardProfile::text_or_digits` /
	/// `error_text_or_digits`, so a profile with no l10n bridge shows the id's digits rather than
	/// an empty popup box.
	/// @param queue  The notice queue to drain.
	/// @param now_ms The tick's wall clock.
	void drain(base::notify::NoticeQueue& queue, uint32_t now_ms);

	/// @brief Disarm the working animation and take it off the stack, with no notice.
	///
	/// For a host taking every scene down: what armed the animation went with them, and a `ClearWorking` posted for
	/// it would reach whichever consumer shows notices next. Left armed, it would hold the next session's popups and
	/// banners up (`next_timer`).
	void disarm_working();

	/// @brief Show (or update) the popup scene at the ordinary (non-persistent) timeout computed
	///        from \p popup_type.
	///
	/// The path the shell (outside this class) is meant to call from a
	/// `Router::pending_popup_string()`/`pending_popup_type()`/`pending_popup_if_free()` triple once it has resolved
	/// the string id through the profile -- `Action::Kind::Popup` and a non-`Warn` `Notice::Kind::Text` both end up
	/// drawing the same popup, through the same underlying mechanism
	/// (`show_popup_with_timeout()`). `drain()`'s `Kind::Text` case does **not** call this
	/// overload -- it calls `show_popup_with_timeout()` directly, so it can pass 0 for a `Warn`
	/// notice instead of always computing `timeout_for(popup_type)` -- see `drain()`'s own doc.
	///
	/// If the popup scene is already stacked anywhere -- top or not, a scene may legitimately sit
	/// above a live popup -- this only replaces its text/type/timeout in place (no second push);
	/// otherwise it pushes the popup scene. An in-place rewrite does not change the stack, so on a tick
	/// with no input the panel can keep the old text until something else asks for a frame;
	/// `NotificationScene` avoids that by being removed and pushed again.
	/// @param text       The resolved text to show.
	/// @param popup_type The legacy `PopupType` value, as a bare `uint8_t`; 0 is folded to
	///                    `General`, exactly as `notify_drain.cpp`'s `popup_type_of` does.
	/// @param now_ms     The tick's wall clock.
	void show_popup(std::string_view text, uint8_t popup_type, uint32_t now_ms);

	/// @brief Whether a popup was re-targeted in place since the last call, and clear it. A re-target changes no stack,
	///        so the shell repaints on this instead: legacy's `popupText` redraws on every call.
	bool take_popup_retargeted() { return std::exchange(popup_retargeted_, false); }
	/// @brief How many times a popup was re-targeted in place, for a reader that must not take the flag
	///        (`Shell::tick_notices`): a change in the count is a re-target since it last looked.
	[[nodiscard]] uint32_t popup_retargets() const { return popup_retargets_; }

	/// @brief Remove the popup once it has expired, the working scene once it has been cleared, and
	///        the console strip once every line it ever showed has gone (`ConsoleScene::showing`).
	///
	/// All three are `SceneStack::remove`, for the same reason `drain()`'s `CancelPopup` case is: a
	/// popup, working animation or console strip is `input_transparent()`, so a scene pushed over any
	/// of them is there legitimately and must survive the notice's own expiry -- only the notice
	/// scene itself is excised, wherever it sits. The console case matters because `drain()` pushes the
	/// console scene on the first console notice; without the removal that entry would leak for the
	/// rest of the process's life.
	/// @param now_ms The tick's wall clock.
	/// @param dt_ms  Unused: all three checks are level tests against the scenes' own state, not
	///               accumulators -- there is nothing to integrate.
	void tick(uint32_t now_ms, uint32_t dt_ms) override;

	/// @brief When `tick()` next has a notice to take down: the stacked popup's or banner's expiry.
	///
	/// Legacy's `TimerName::DISPLAY` fires `OLED::timerRoutine` at the expiry whatever else is armed, so the shell
	/// must wake for it too; without this the notice stays up until an unrelated wake. Nothing while the working
	/// animation runs, which holds both up until `ClearWorking`, itself a notice that wakes the shell.
	/// @return Milliseconds from the last `tick()`'s clock, or `std::nullopt` when nothing is due.
	std::optional<uint32_t> next_timer() const override;

	/// @brief How long a popup of \p popup_type should stay up before `tick()` pops it.
	///
	/// Ported from `OLED::popupText`: every non-persistent popup gets the
	/// same `TimerName::DISPLAY` timeout, 800ms, regardless of `PopupType`
	/// (`oled.cpp`; unset entirely for a persistent popup). Every
	/// `Notice`-reachable popup call -- `displayPopup` (used by `Notice::Kind::Error` and
	/// `Kind::Text` alike, `drain_notifications` (`notify_drain.cpp`)), `popupText`, `popupTextTemporary` --
	/// funnels through this one routine (`oled.cpp`), so there is no per-`PopupType`
	/// duration to port: this table is flat by construction, not by omission. (The one *other*
	/// `DISPLAY`-timer setter tied to a specific type, in `OLED::displayNotification`,
	/// sets 2000ms for `PopupType::NOTIFICATION` -- that call path is `Notice::Kind::Notification`'s,
	/// and `NotificationScene::kNotificationMs` models it, not this table.)
	/// @param popup_type The legacy `PopupType` value; unused today (see above), kept for
	///                    interface symmetry and in case a future type gains a real duration.
	/// @return The timeout in milliseconds.
	uint32_t timeout_for(uint8_t popup_type) const;

	/// @brief The popup scene's current text, for `.state` "notice" lines.
	/// @return The text last shown, or an empty (but still valid) NUL-terminated string if none
	///         has been shown yet.
	const char* last_popup_text() const { return popup_.text(); }

	/// @brief The `Notice::Kind` that produced the popup `last_popup_text()` reports, for `.state`
	///        "notice <Kind> <arg>" lines.
	///
	/// Only the two kinds that can raise a popup are ever recorded here -- `Kind::Error` from
	/// `drain()`'s error case, `Kind::Text` from its text case and from the public `show_popup()`
	/// an `Action::Kind::Popup` reaches. A console line, a working animation or a cancel never
	/// touches it, since none of them is what a shown popup came from.
	/// @return The kind of the most recent popup; `Kind::Text` if no popup has been shown yet.
	base::notify::Notice::Kind last_notice_kind() const { return last_notice_kind_; }

	/// @brief The popup this class has stacked, as a host closing over it hands it on: legacy's one display keeps a
	///        popup up whatever UI closes under it.
	struct ShownPopup {
		std::string text;
		/// The legacy `PopupType`, as `PopupScene::popup_type` holds it.
		uint8_t popup_type;
		/// What `PopupScene::remaining_ms` answered: `std::nullopt` for a persistent popup.
		std::optional<uint32_t> remaining_ms;
	};
	/// @param now_ms The tick's wall clock.
	/// @return The stacked popup, or `std::nullopt` when none is stacked or its time is up.
	std::optional<ShownPopup> shown_popup(uint32_t now_ms) const;

private:
	/// @brief The body both `show_popup()` and `drain()`'s `Kind::Text` case share: show \p text
	///        at \p popup_type with an explicit \p timeout_ms (0 = persistent, per
	///        `PopupScene::show`), pushing the popup scene only if it is not already the stack's
	///        top.
	/// @param text       The resolved text to show.
	/// @param popup_type The legacy `PopupType` value, already folded (0 -> `General`) by the
	///                    caller.
	/// @param now_ms     The tick's wall clock.
	/// @param timeout_ms How long the popup should stay up; 0 for a persistent notice.
	/// @param kind       What raised it, recorded for `last_notice_kind()`.
	void show_popup_with_timeout(std::string_view text, uint8_t popup_type, uint32_t now_ms, uint32_t timeout_ms,
	                             base::notify::Notice::Kind kind, base::notify::PopupToken token);

	/// @brief Take the popup slot for @p keep: remove every other stacked popup-slot scene (`Scene::in_popup_slot`).
	void take_slot_for(SceneKind keep);

	/// @brief Keep only the newest stacked popup-slot scene: one pushed over another (the knob value popup, which its
	///        services push) took the slot from it.
	void keep_newest_in_slot();

	SceneStack& stack_;
	const BoardProfile& profile_;
	PopupScene& popup_;
	ConsoleScene& console_;
	WorkingScene& working_;
	NotificationScene& notification_;
	/// What raised the popup `popup_` currently holds; see `last_notice_kind()`.
	base::notify::Notice::Kind last_notice_kind_ = base::notify::Notice::Kind::Text;
	/// The clock of the last `tick()`, which `next_timer()` measures from.
	uint32_t now_ms_ = 0;
	bool popup_retargeted_ = false;
	uint32_t popup_retargets_ = 0;
	/// The token of the popup `popup_` shows, ended when it times out or is removed for a newer one.
	base::notify::PopupToken shown_token_ = 0;
};

} // namespace deluge::ui::shell
