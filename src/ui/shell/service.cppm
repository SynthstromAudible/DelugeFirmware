module;
#include "base/notify/dirty_set.h"
#include "base/notify/outcome.h"

export module deluge.ui.shell.service;
import std.compat;
import deluge.ui.widgets.core.led_frame;
export import deluge.ui.shell.gesture;
export import deluge.ui.shell.scene;

export namespace deluge::ui::shell {

/// @brief One thing outside the scene stack that also wants first (or last) look at routed
///        input: the mod-knob bar, the global transport/shift/record handling, MIDI learn.
///
/// The `Service` interface is deliberately the same shape as `Scene::handle`/`leds`/`tick` --
/// it is a scene-shaped participant in the chain that is not itself a scene, because it is not
/// pushed or popped and has no render surface of its own. A minimal service overrides nothing at
/// all: every hook already does nothing and returns "unhandled".
///
/// It lives apart from `router.cppm` (`Router`/`Services`) so that a class
/// that only needs the `Service` interface -- `Notices` (`ui/shell/notices.cppm`), which is a `Service`
/// but neither builds nor calls a `Router` -- does not have to pull in `Router`'s own machinery
/// just to get its base class.
class Service {
public:
	virtual ~Service() = default;

	/// @brief React to one routed event, exactly as `Scene::handle` does.
	/// @param event The event.
	/// @param ctx   The world around it.
	/// @return Whether the event was handled, and what should happen next.
	constexpr virtual Result handle([[maybe_unused]] const UiEvent& event, [[maybe_unused]] const UiContext& ctx) {
		return {};
	}
	/// @brief What a pre-arm asks of the shell before its event goes on.
	struct PreArm {
		bool cancel_popup = false; ///< take down whatever holds the popup slot, at once
	};
	/// @brief Asked first for each event while the shell reads the board, before any scene or host arm sees it: the
	/// work
	///        main's `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.h`) does ahead of the current UI. It
	/// never takes the event.
	/// @param event The event.
	/// @param ctx   The world around it.
	/// @return What the shell does before the event goes on.
	constexpr virtual PreArm pre_arm([[maybe_unused]] const UiEvent& event, [[maybe_unused]] const UiContext& ctx) {
		return {};
	}
	/// @brief A button a UI over the root handed down to it, which the root scene declined (`Shell::route_to_root`).
	/// @param event The button.
	/// @param ctx   The world around it.
	/// @return Whether the service took it.
	constexpr virtual Result handed_down_button([[maybe_unused]] const UiEvent& event,
	                                            [[maybe_unused]] const UiContext& ctx) {
		return {};
	}
	/// @brief Declare this service's LED and knob-indicator states for the tick.
	/// @param frame The tick's LED declarations, composed alongside every scene's.
	constexpr virtual void leds([[maybe_unused]] widgets::core::LedFrame& frame) {}
	/// @brief An engine's outcome (`base/notify/outcome.h`), handed to every installed service once, in raise order,
	///        just before the notices drain. A service ignores what it does not present.
	constexpr virtual void on_outcome([[maybe_unused]] const base::notify::Outcome& outcome) {}
	/// @brief Take this tick's facts, before any scene does.
	/// @param dirty The facts raised since the last drain; every scene sees the same set after every service.
	constexpr virtual void on_model_changed([[maybe_unused]] const base::notify::DirtySet& dirty) {}
	/// @brief Advance any time-based state.
	/// @param now_ms The tick's wall clock.
	/// @param dt_ms   Milliseconds since this service was last ticked.
	constexpr virtual void tick([[maybe_unused]] uint32_t now_ms, [[maybe_unused]] uint32_t dt_ms) {}
	/// @brief When this service next needs a `tick()` even with no input.
	/// @return Milliseconds from now, or `std::nullopt` for "no timer".
	/// @see timer_repaints, for which surfaces (if any) that deadline arms.
	[[nodiscard]] constexpr virtual std::optional<uint32_t> next_timer() const { return std::nullopt; }
	/// @return What this service is in the middle of, from its own state (`gesture.cppm`): none by default.
	[[nodiscard]] constexpr virtual Gestures gestures() const { return {}; }

	/// @brief Which surfaces `next_timer()`'s deadline should repaint.
	///
	/// The `Service` half of `Scene::timer_repaints`. **The two hooks share one return type and one
	/// member default -- `RepaintSurfaces{}` is `{false, false}` for both -- and differ only in what
	/// their un-overridden bodies return:** `Scene`'s returns `{true, true}`, this one returns
	/// nothing armed. A service timer is a wake for `Shell::compute_next_wake` and nothing more unless
	/// the service says otherwise: `ModKnobs`, `GlobalControls`, `Notices` and `Screensaver` are all
	/// written on that understanding, so a `{true, true}` default would silently arm both gates for
	/// every one of them. Because the type's members default to `false` (`Scene::RepaintSurfaces`), a
	/// designated initializer here can only arm what it names: `return {.grid = true};` leaves `oled`
	/// false.
	///
	/// **A service has no stack position, so there is no "can it paint" narrowing.**
	/// `Shell::tick`'s step 8b skips a *scene* whose surface is covered
	/// (`Shell::oled_paintable`/`grid_paintable`), because a covered scene arming a gate buys a
	/// repaint it can never appear in. A service draws nothing at all -- what it arms is the
	/// repaint of whichever scene reads its state -- so the claim is honoured unconditionally.
	/// That makes the OLED half the dangerous one, exactly as it is for a scene: the grid's flush
	/// diffs against `last_sent` and blits nothing when a repaint changed no pixel, while an OLED
	/// surface is blitted unconditionally once it has rendered. Claim `oled` only for a timer
	/// whose deadline really does change OLED content.
	///
	/// @warning An override that arms the OLED costs an unconditional periodic blit on every panel,
	///          so three things guard it, in this order of strength:
	///          1. **The type.** `Scene::RepaintSurfaces`' members are `false`, so an override can
	///             only arm what it names.
	///          2. **`tests/unit/ui/shell/flush_spec.cpp`**, whose two service legs are the only
	///             machine check on step 8c: one claims the OLED (so deleting step 8c's whole
	///             `if (surfaces.oled)` block fails it), the other is "a service claiming
	///             `{.grid = true}` arms no OLED gate", written in the dangerous spelling itself.
	///          3. **`check_layer_rules.py`'s `services-no-oled-timer-claim` row**, zero-baseline
	///             over `src/ui/shell/**` *and* `src/ui/scenes/services/**`. `audit_service_scope()`
	///             fails the checker if a `Service` is ever declared where the row cannot see it.
	///
	///          It is a ratchet and not a ban: if your service really does need the OLED armed,
	///          make the case in the commit message, run `scripts/check_layer_rules.py --update`,
	///          and extend flush_spec's OLED leg to match.
	///
	/// @return `{false, false}` by default: the timer is a wake and nothing more.
	[[nodiscard]] constexpr virtual Scene::RepaintSurfaces timer_repaints() const {
		return {.oled = false, .grid = false};
	}
};

/// @brief The "does nothing, claims nothing" `Service` -- the default for every unfilled slot in
///        `Services` until a real implementation exists.
class NullService final : public Service {};

/// @brief The single, shared `NullService` instance every unfilled `Services` slot points at.
///
/// An inline function so the function-local `static` is one instance across every translation
/// unit that includes this header, exactly as an `inline` variable would be, without needing
/// C++17's inline-variable syntax for a class that must stay hidden behind a reference.
/// @return The shared instance.
inline Service& null_service() {
	static NullService instance;
	return instance;
}

} // namespace deluge::ui::shell
