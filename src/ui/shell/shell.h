#pragma once
#include "base/notify/dirty_set.h"
#include "libdeluge/control_surface.h"
#include "ui/shell/gesture.h"
#include "ui/shell/host_forwards.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/loading_scene.h"
#include "ui/shell/mirror.h"
#include "ui/shell/notices.h"
#include "ui/shell/profile.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/scene_stack.h"
#include "ui/shell/screensaver.h"
#include "ui/shell/service.h"
#include "ui/shell/surfaces.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/grid/effects.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;
import deluge.base.containers.fixed_vector;

namespace deluge::ui::shell {

/// @brief How long BACK is held before it leaves the scene over the root (legacy's `LONG_PRESS_DURATION`), in ms.
inline constexpr uint32_t kBackHoldMs = 400;

/// @brief The board-independent settings one `Shell` is built with.
struct ShellConfig {
	/// Passed straight through to the `InputLowering` the shell owns.
	LoweringConfig lowering;
	/// @brief How long the shell may sit with no input before the screensaver scene is pushed; 0 is
	///        off.
	///
	/// @note **This is the value at construction; after that the number lives in the service.**
	///       Legacy's is
	///       `screensaverMode == ScreensaverMode::OFF ? 0 : screensaverTimeoutMinutes * 60000`
	///       -- both live in `FlashStorage`, which `src/ui/shell` may not read -- and legacy re-reads
	///       them on every arm and every tick, so the port has to be *told* when they change.
	///       `Shell::set_screensaver_idle_ms` is that entry point and the port of
	///       `Screensaver::settingsChanged()`; a host built at static-init cannot supply a real
	///       number here at all, so for such a host this default of 0 is only ever a placeholder.
	///       The firmware's wiring is `hid/display/screensaver.cpp`'s `settingsChanged()`, which
	///       computes the formula and pushes it, which covers boot and both settings items.
	uint32_t screensaver_idle_ms = 0;
	/// The seed the screensaver's animation is started from; passed through to the pushed
	/// scene's `SceneId::arg` (see `Screensaver`).
	uint32_t seed = 0;
	/// @brief Is the greyout applied further down the send path, so the shell must not grey its
	///        own grid?
	///
	/// A host that greys pads as it sends them -- the guest inside legacy, whose `prepareColour`
	/// (`hid/led/pad_leds.cpp`) greys whatever `PadLEDs::image` holds by the mask
	/// `getGreyoutColsAndRows` reports -- sets this, so the pads are greyed once, with legacy's own
	/// proportion and fade. A shell that drives the pads itself leaves it false and greys in
	/// `render_grid`, statically and through the `GreyOut` tween.
	bool greys_in_send_path = false;
	/// @brief The period, in milliseconds, at which a frame-driven scene is woken (`Scene::frame_driven`).
	///
	/// The board's frame rate for animations that redraw every frame rather than at a deadline. The Deluge's is its
	/// graphics routine's period, `kGraphicsRoutineMs` (`profiles/deluge.h`).
	uint32_t frame_ms = 15;
};

/// @brief What the shell calls to find the application's root scene for a song, on the two paths
///        that ask for it (`Shell::song_loading(false)` and a bare `Dirty::SongSwapped`).
///
/// A free function pointer plus an opaque context rather than a `std::function`, matching the
/// rest of `src/ui/shell`'s no-allocation rule; `ctx` is passed back unchanged, so an application
/// wanting member access closes over `this` there.
struct SongHooks {
	/// @param ctx The context below, passed straight through.
	/// @return The scene to make the new root.
	SceneId (*root_for_song)(void* ctx) = nullptr;
	void* ctx = nullptr;
};

/// @brief The shell's own name for \p k, for `.state` lines and diagnostics.
/// @param k The kind to name.
/// @return A static, NUL-terminated name for one of the shell's own kinds, or nullptr for an
///         application kind (`SceneKind::FirstApp` and up) and for a value the shell does not
///         know -- the shell has no vocabulary for an application's scenes, so `state_lines()`
///         spells those numerically instead of inventing a name for them.
const char* scene_kind_name(SceneKind k);

/// @brief The whole UI, once per tick: drain what changed, route what was pressed, tick the scene
///        stack, render every surface that needs a frame, and derive the LEDs.
///
/// One object replacing the legacy `doAnyPendingUIRendering` / `uiTimerManager.routine` / the UI
/// half of `readButtonsAndPadsOnce` / `GRAPHICS_ROUTINE` quartet (`origin/main:src/deluge/deluge.cpp`). It owns
/// the scene stack, the input lowering, the router, the three overlay scenes and the `Notices`
/// service that drives them; it *borrows* the `SurfaceSet` (the only hardware seam) and the board
/// profile. Nothing here is global, and nothing on the tick path allocates -- `state_lines()`,
/// which builds a `std::string`, is the UI test harness's entry point and is never called from a
/// tick.
///
/// # The tick window
///
/// `InputLowering` is a begin/feed/end machine (`input_lowering.h`, "The tick"), and
/// `begin_tick()` is what clears the tick's claims, press edges and `had_input_this_tick`.
/// Input, however, arrives *between* ticks -- the board polls and calls `on_board_event` long
/// before `tick()` runs -- so the shell cannot open the window at the top of `tick()` without
/// throwing away exactly the events that tick is meant to act on. The window is therefore opened
/// lazily by whichever comes first, a feed or `pump_input`, and closed at the *bottom* of
/// `tick()`:
///
///     on_board_event ... -> [begin_tick] feeds ... | tick: pump_input -> end_tick -> route
///       -> render -> after_render -> leds -> flush -> window closed; the next feed re-opens it.
///
/// The window's *clock* is the tick's, not the opening feed's: `InputLowering::end_tick(now_ms)`
/// re-stamps the snapshot, so `f.now_ms()` is always the clock the frame is being built on.
///
/// # One input phase
///
/// **Every input is routed or left for the render before the render, in arrival order; nothing is
/// delivered after it.** For each widget-owned shape (`is_widget_owned_shape`) the shell asks the
/// input-frontmost scene, at the moment the event comes off the queue, whether its widgets own it
/// (`Scene::owns`). Owned: it stays in the snapshot and the render's widgets consume it. Not
/// owned: it is `withdraw()`n from the snapshot, so no widget can read it, and routed like
/// everything else. A widget claiming what its scene said it does not own, or an owned event no
/// widget claimed, is counted in `ownership_audit()`.
///
/// # Repaint requests
///
/// **A `Router` repaint request is always read before it is cleared, and one raised too late to be
/// read this tick takes effect on the next one.** `Action::Repaint`/`RepaintAll` set a flag on the
/// `Router` and nothing else -- the router holds no surface and arms no gate -- so the flag's only
/// reader is `tick()`'s OLED loop (step 5). `router_.clear_repaint_requests()` therefore runs
/// immediately *after* the render decisions, not at the bottom of the tick: step 7
/// (`after_render()`) `apply()`s results of its own, and a clear placed after it would set and
/// wipe such a request within one tick with no reader in between -- losing it outright rather than
/// delaying it. What that step requests instead lands on the named surfaces' own `RepaintGate`s at
/// the bottom of the tick, at a zero-millisecond deadline, so `next_wake()` reports `now` and the
/// next tick both happens and renders.
///
/// # What a scene may read, and where
///
/// **A scene reads any one input in at most one render pass per tick.** Reading through a frame
/// *is* claiming it (`ui/widgets/core/frame_context.h`, rule 2), and a scene drawn on two surfaces builds
/// two independent `FrameInput`s in the same tick -- so reading `f.turn()` in both `render_oled`
/// and `render_grid` claims the same detent twice and trips `InputClaims::double_claim`. A scene
/// that wants one input to affect both surfaces reads it in the pass that owns it and lets the
/// other surface draw the state that produced; a scene that needs the raw event on both does not
/// own it (`Scene::owns`) and reacts in `handle()`, which runs before the render.
///
/// Only the **input-frontmost** scene (`SceneStack::input_top()`, the topmost that is not
/// `Scene::input_transparent()`) is drawn with `InputMask::all()`; every other layer in a pass
/// draws with `none()` and therefore reads 0/false and claims nothing.
class Shell {
public:
	/// @brief Build a shell over \p surfaces for the board \p profile describes.
	/// @param surfaces The hardware seam; borrowed, and must outlive the shell.
	/// @param profile  The board's tables; copied (a `BoardProfile` is a handful of spans).
	/// @param registry The application's scene table. Copied into the shell's own table, which
	///                 additionally holds the shell's own `Popup`/`Console`/`Working`/`Notification`
	///                 scenes: the shell owns those four kinds and `Notices` drives its own
	///                 instances of them, so an entry an application put in one of those slots is
	///                 not used.
	/// @param services The mod-knob/global-controls/MIDI-learn services; unfilled slots default to
	///                 `null_service()`.
	/// @param config   Lowering and screensaver settings.
	Shell(SurfaceSet& surfaces, const BoardProfile& profile, const SceneRegistry& registry, Services services,
	      ShellConfig config);

	Shell(const Shell&) = delete;
	Shell& operator=(const Shell&) = delete;

	/// @brief Install (or replace) the three services, after construction.
	///
	/// **This is how an application installs a service at all.** The constructor takes `Services` by value, but
	/// `services::ModKnobs`, `services::GlobalControls` and `services::MidiLearn` are each built from a `SceneStack&`
	/// -- and the first two also from an `InputLowering&` -- and the only instances of either in an application are the
	/// ones this shell **owns** (`stack_`, `lowering_`, reachable through `stack()`/`lowering()`). Each of the three
	/// really uses what it is handed: `ModKnobs`' `GuestKnobPresentation` pushes the param popup onto that stack
	/// (`GuestKnobPresentation::show_value_popup`, `src/ui/scenes/services/guest_knob_presentation.h`), and
	/// `GuestKnobPresentation::suppress_value_popup` and `ModKnobs::push` both read `stack_.input_top()`;
	/// `GlobalControls::handle` gates its `View::buttonAction` group on `stack_.input_top().is_root()`;
	/// `MidiLearn::handle` reads the same. So a real service cannot be constructed before the shell it serves, and this
	/// is how it is installed after it -- without it an application could only pass `Services{}`, and no gold-knob
	/// turn, transport button or MIDI-learn press would reach anything outside the scene stack.
	///
	/// Build the shell with `Services{}`, construct the services over `stack()`/`lowering()`, then
	/// call this. Three things move together and this call is what keeps them in step: `services_`
	/// (the slots), `Router`'s own by-value copy (what routing reads), and `service_list_` (the
	/// deduplicated per-tick list). Installing twice, or over a live set, is well defined: the
	/// list is rebuilt from scratch, so a service installed earlier is not left in it and a
	/// re-install does not double-tick anything.
	///
	/// @note The dedup rule the constructor has always had holds afterwards, unchanged: a service
	///       occupying two slots is ticked, asked for LEDs and asked for its timer exactly once
	///       per tick. It is still *routed to* once per slot -- `Router::route` reads the slots,
	///       not the list, and the chain's shape is not what the dedup is about.
	/// @param services The new slots; an unfilled one defaults to `null_service()`, and a slot set
	///                 to `nullptr` is skipped by the list (but must not be routed to -- see
	///                 `Services`).
	void set_services(Services services);

	/// @brief Push the first scene.
	/// @param initial What to push.
	void init(SceneId initial);

	/// @brief Prepare the surfaces for the first frame, with nothing on the stack.
	///
	/// Ports legacy's boot sequence, which is only `renderUIsForOled` marking the OLED dirty
	/// (`src/deluge/deluge.cpp` marks it with `raise(Dirty::Oled)`): a repaint requested on every surface,
	/// so the first `tick()` after this call draws regardless of any gate's prior state.
	///
	/// **It pushes no scene, deliberately.** The stack stays empty until the application pushes its own root, and an
	/// empty stack draws nothing -- which is what legacy's firmware does before its first root frame. The logo a player
	/// sees at power-on is the *bootloader's*, not this firmware's: `origin/main:src/deluge/hid/display/rainfall.cpp`
	/// transcribes its `logoPixels` for the screensaver, and that is the only thing here that draws it.
	///
	/// No "DELUGE" title over the firmware version is shown either: the port must not add UI the
	/// instrument did not have.
	void boot();

	/// @brief Wire (or clear) the hooks the shell asks for the application's song root through,
	///        on `song_loading(false)` and on a bare `Dirty::SongSwapped` (see `apply_dirty`).
	/// @param hooks The hooks; a default-constructed `SongHooks` (`root_for_song == nullptr`)
	///              makes both paths a no-op -- see their own docs.
	void set_song_hooks(SongHooks hooks) { song_hooks_ = hooks; }

	/// @brief Re-supply `ShellConfig::screensaver_idle_ms` after the settings behind it changed.
	///
	/// The shell-level half of `Screensaver::set_idle_ms`, which is the port of legacy's
	/// `Screensaver::settingsChanged()` (`hid/display/screensaver.cpp`). The number is
	/// `screensaverMode == ScreensaverMode::OFF ? 0 : screensaverTimeoutMinutes * 60000`, computed
	/// by the host -- `src/ui/shell` may not read `storage/` (`check_layer_rules.py`'s
	/// `shell-includes-outside` row) -- and it has to be re-supplied on every change, because the
	/// service holds a copy where legacy re-read the globals on every arm and every tick.
	///
	/// **This is why the field is not construction-only.** A host that is a static-init global
	/// cannot read flash when it builds its `Shell`, so without this the value stays at its
	/// `ShellConfig` default of 0 and the screensaver can never activate however the two settings
	/// are set. `ui/scenes/registry.h`'s boot-wiring note is the in-tree record; the firmware's host calls
	/// it.
	/// @param idle_ms The new idle period in milliseconds; 0 is off.
	void set_screensaver_idle_ms(uint32_t idle_ms) {
		// `config_` is kept in step so it stays the description of the shell it is a member of;
		// nothing else reads this field after construction, and a copy that disagreed with the
		// service would be the next reader's trap.
		config_.screensaver_idle_ms = idle_ms;
		screensaver_.set_idle_ms(idle_ms);
	}

	/// @brief Register a physical control the host handled itself -- a pad, button or encoder it forwarded to legacy
	///        instead of feeding: legacy's `Screensaver::noteActivity()` (`hid/display/screensaver.cpp`).
	/// @param now_ms The wall clock the input arrived at.
	void note_activity(uint32_t now_ms) { screensaver_.note_activity(now_ms); }

	/// @brief Set the host's screensaver inhibitors: stem export running, or a permanent-looking popup up (legacy
	///        `Screensaver::timerEvent`'s `isPermanentPopupPresent() || stemExport.processStarted` check,
	///        `hid/display/screensaver.cpp`), which `shell::Screensaver::tick` (`src/ui/shell/screensaver.cpp`) obeys
	///        while the shell runs. The working animation is the shell's own and needs no fact.
	/// @param inhibit Whether either holds now.
	void set_screensaver_inhibit(bool inhibit) { screensaver_.set_inhibit(inhibit); }
	/// @brief Whether `tick` drains the notice queue: the host gives it to whichever consumer shows notices now, so
	///        one consumer pops each notice, as `main`'s one `display` does. True unless the host says otherwise.
	void set_owns_notices(bool owns) { owns_notices_ = owns; }
	/// @brief Pop every queued engine outcome and hand it to each service in `service_list_`, in raise order. `tick`
	///        and `tick_notices` call it just before they drain the notices, so a presenter's notices show that tick.
	void drain_outcomes();
	/// @brief Whether the shell reads the board itself (`UiContext::reads_board`); false until the host says.
	void set_reads_board(bool reads) { reads_board_ = reads; }
	/// @brief The host's own arms around routing while the shell reads the board (`HostForwards`); null for none.
	void set_host_forwards(HostForwards* forwards) { host_forwards_ = forwards; }
	/// @brief `set_owns_notices`'s value.
	bool owns_notices() const { return owns_notices_; }
	/// @brief Show the notices while nothing else may run: drain the queue, time the notice scenes, and redraw only
	///        them over the main panel's last frame as it stood beneath them. The host calls it while no view is
	///        current (a song swap), when no scene may read the song; legacy's one display kept compositing its
	///        popups over its last image then. `tick` takes over again once a view is current.
	/// @param now_ms The wall clock.
	/// @return True when the main panel was redrawn, its canvas then to be sent.
	bool tick_notices(uint32_t now_ms);
	/// @brief Whether `render_oled` draws the scenes the notices show (`Popup`, `Notification`, `Console`, `Working`)
	///        and an application's popup-slot scene (the knob value popup); they stay stacked, timed and replaced
	///        either way. True unless the host says otherwise.
	void set_draws_notice_popups(bool draws) {
		if (draws != draws_notice_popups_) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		}
		draws_notice_popups_ = draws;
	}
	/// @brief Send @p leds on the next tick, changed or not, over whatever wrote them outside the shell: the knobs' new
	///        focus rewrites theirs, as main's `View::setModLedStates` did on each focus.
	/// @param leds The LEDs to send again.
	void resend_leds(std::span<const widgets::core::LedId> leds) {
		for (const widgets::core::LedId led : leds) {
			if (const auto i = static_cast<size_t>(led); i < surfaces_.leds().sent_once.size()) {
				surfaces_.leds().sent_once[i] = false;
			}
		}
	}
	/// @brief Whether `render_oled` draws the notification banner, whatever `set_draws_notice_popups` says of the other
	///        notice scenes; it stays stacked, timed and replaced either way. True unless the host says otherwise.
	void set_draws_notification(bool draws) {
		if (draws != draws_notification_) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		}
		draws_notification_ = draws;
	}

	/// @brief The clock encoder acceleration is timed on for the next tick (`UiContext::acceleration_clock_ms`).
	/// @param ms The host's reading of that clock, in milliseconds.
	void set_acceleration_clock_ms(uint32_t ms) { lowering_.set_acceleration_clock_ms(ms); }

	/// @brief Restyle the menus' highlighting on every surface and repaint them: the host calls it at boot from the
	///        card's setting and whenever the setting changes.
	/// @param h The highlighting the card stores.
	void set_highlighting(ui::widgets::core::Highlighting h);

	/// @brief Restyle the rounded primitives on every surface and repaint them: the host calls it once the card's
	///        settings are read and whenever the RoundedCorners setting changes.
	/// @param rounded Whether `rect_rounded` and `invert_rounded` round their corners.
	void set_rounded(bool rounded);

	/// @brief The shell's half of the song-load protocol: what the firmware calls from
	///        the load path to bracket a song read.
	///
	/// `loading=true`: reset the whole stack and push the shell's own `LoadingScene`, the load's window (the port of
	/// `nullifyUIs()` and `main`'s dispatch with every UI down). `loading=false`: pop the loading scene and -- only if
	/// `set_song_hooks` was given a real `root_for_song` -- `replace_root()` to whatever it returns for the now-loaded
	/// song.
	///
	/// @note With no hooks set, `loading=false` pops `Loading` and stops there: the stack is left
	///       empty (`top()` is the `NullScene`, which draws nothing and swallows every event) --
	///       valid, if not useful, until either a later `init()`/`song_loading(true)` or hooks
	///       finally being set and a bare `Dirty::SongSwapped` arriving.
	/// @param loading True as loading starts, false once the song is ready.
	void song_loading(bool loading);
	/// @brief Install the load's answers to its window's LOAD, SELECT push and SELECT turn (`LoadingScene::set_hooks`).
	void set_load_window_hooks(LoadingScene::LoadButton load_button, LoadingScene::SelectTurn select_turn) {
		loading_.set_hooks(load_button, select_turn);
	}
	/// @brief Lower and route the input fed since the last tick, with nothing rendered: the load's window, where no
	///        scene may draw the song being replaced.
	/// @param now_ms The wall clock.
	void route_input(uint32_t now_ms);

	/// @brief One pass of the whole UI, in the shell's tick order.
	/// @param now_ms The tick's wall clock.
	void tick(uint32_t now_ms);

	/// @brief Wire (or, with `nullptr`, unwire) the sysex/MIDI display mirror `flush` drives after
	///        every real blit of the `Main` surface.
	/// @param sink The mirror sink, or `nullptr` to stop mirroring.
	void set_mirror(MirrorSink sink) { mirror_.sink = sink; }

	/// @brief Start (or replace) the grid's tween.
	///
	/// Snapshots the live grid as \p tw's "from" frame, arms the grid gate for the next tick at
	/// this kind's step cadence, and hands the tween to `render_grid`, which blends from that
	/// frozen snapshot toward each tick's freshly rendered grid until `tw.duration_ms` has
	/// elapsed, at which point the tween clears and the live grid shows through unblended.
	/// A tween started before the surfaces are built (`grid_storage` unset) is refused outright --
	/// there is no grid to snapshot, and holding one pending would let it activate later against a
	/// snapshot from an unrelated moment.
	///
	/// \p tw.param's meaning depends on `tw.kind`:
	/// - `Fade`: `ui::gfx::grid::fade(from, live, t, live)`; `param` is unused.
	/// - `ScrollH`: `ui::gfx::grid::scroll_horizontal(from, live, param * t / 65536, live)`; `param` is the
	///   target offset, in main columns (`scroll_horizontal`'s own `offset`).
	/// - `ScrollV`: `ui::gfx::grid::scroll_vertical(from, live, param * t / 65536, live)`; `param` is the
	///   target offset, in rows.
	/// - `GreyOut`: `ui::widgets::grid::greyout(live, greyout_mask, param * t / 65536)`; `param` is the target
	///   `Color::grey_out` proportion (the ~0..6500000 scale, e.g. `kGreyoutAmountFull`), reached at
	///   `t == 65535`; ramps **in** only -- there is no ramp-out kind.
	/// - `Painted`: `tw.painter->paint(t, live)` over the composed grid, needing no snapshot; at its end, with
	///   `tw.then_fade_ms`, a `Fade` from `tw.painter->paint_end` toward the live grid, after which (or at once, with
	///   none) `tw.painter->finished`.
	///
	/// Here `t` is `(now_ms - tw.start_ms) * 65536 / tw.duration_ms`, clamped to 0..65535.
	/// `GreyOut` replaces (not stacks with) the tick's ordinary full-strength greyout pass while it
	/// runs, and applies only inside the stack's greyout mask, matching legacy's ramp
	/// (`PadLEDs::timerRoutine` in `pad_leds.cpp`) feeding the same masked `prepareColour`.
	/// @param tw The tween to play; `tw.start_ms` is the clock it is measured from.
	void start_tween(ActiveTween tw);
	/// @brief End the playing tween where it is, its painter told nothing: the grid shows the live frame again.
	void stop_tween();
	/// @return The painter of the playing tween (a `Painted` one, or the fade chained after it), or null.
	[[nodiscard]] const TweenPainter* tween_painter() const;
	/// @return Whether a tick at @p now_ms ends the playing `Painted` tween's moving part: its step there reaches the
	///         tween's duration.
	[[nodiscard]] bool painted_tween_ends_at(uint32_t now_ms) const;

	/// @name Feeding input
	/// Called by the board poll loop between ticks; both open the lowering's tick window if it is
	/// not already open (see the class note).
	/// @{
	/// @brief Lower one event from `deluge_control_poll_event`.
	/// @param ev     The event.
	/// @param now_ms The wall clock at which it arrived.
	void on_board_event(const DelugeInputEvent& ev, uint32_t now_ms);
	/// @brief Lower one pad the host feeds with the reason it claimed it (`InputLowering::on_host_pad`).
	void on_host_pad(uint8_t x, uint8_t y, uint8_t velocity, bool shortcut_without_shift, uint32_t now_ms);
	/// @brief Lower the A-pin edges one encoder has accumulated.
	/// @param index  The board's encoder index.
	/// @param edges  Signed A-pin edge count since the last call.
	/// @param now_ms The wall clock.
	/// @param time_us When the board decoded them (`InputLowering::on_encoder_edges`); 0 for none.
	void on_encoder_edges(uint8_t index, int8_t edges, uint32_t now_ms, uint64_t time_us = 0);

	/// @brief Route one MIDI-learn message through the chain **now**, and say whether anything took
	///        it.
	///
	/// The odd one out of the three feeds, in the one way that matters: `on_board_event` and
	/// `on_encoder_edges` *queue*, and nothing is routed until the next `tick()`
	/// (`pump_input`) -- so neither can report what a scene did. This one routes synchronously,
	/// because its caller is a `UI` learn offer whose answer is a bool: `PlaybackHandler` acts on the message only when
	/// the current UI did not use it, so an answer deferred to the next tick would let it act as well.
	///
	/// It is not a lowering event and does not open the lowering's tick window: \p event is built
	/// by the caller (one of the MIDI kinds, with the device, channel and data bytes), not derived from a
	/// `DelugeInputEvent`, and the held sets, shift latch and press
	/// bookkeeping `make_context` reads are levels that are as valid between ticks as within one.
	///
	/// @param event  The event; anything but the MIDI kinds is a caller error and is routed
	///               anyway (there is no shape here worth a second gate -- `Router` is total over
	///               `Kind`).
	/// @param now_ms The wall clock, for the `UiContext`.
	/// @return True if the top scene or a service reported `handled`, which the caller should
	///         return to legacy so its `else` does not also run.
	bool route_midi(const UiEvent& event, uint32_t now_ms);
	/// @brief Route a gold-knob turn a host has already lowered -- its acceleration applied --
	///        as an `Encoder` event marked `lowered`, which the knobs' service applies as it is. Like `route_midi`, it
	///        does not enter the lowering or open its tick window.
	/// @param role   The gold knob: `GoldLower` or `GoldUpper`.
	/// @param offset The turn, as the host's knob path hands it over.
	/// @param now_ms The wall clock, for the `UiContext` and the screensaver.
	/// @return True if the top scene or a service reported `handled`.
	bool route_lowered_turn(widgets::core::EncoderRole role, int8_t offset, uint32_t now_ms);
	/// @brief Route a tempo encoder turn the host has already lowered: with no scene over the root, the chain (the root
	///        scene's quantize first); with one over it, the global controls alone, as no UI over the root takes the
	///        tempo encoder (`origin/main:src/deluge/hid/encoder_input.cpp` gives the turn to the playback handler
	///        whatever the current UI, but for the clip view's and the automation note editor's quantize).
	/// @param offset The turn in detents. @param now_ms The wall clock.
	/// @return True if the root scene or the global controls took it.
	bool route_tempo_turn(int8_t offset, uint32_t now_ms);
	/// @brief Hand @p event to the stack's root scene alone, applying its result: the input a host above the root
	///        passed down because none of its own scenes takes it (a pad outside the menu's regions). Like
	///        `route_midi`, it queues nothing in the lowering and opens no tick window; a button or pad is recorded
	///        held or let go there, so the root's context reads it as the hardware has it.
	/// @param event The event. @param now_ms The wall clock, for the `UiContext` and the screensaver.
	/// @return True if the root scene reported `handled`; false with no root scene stacked.
	bool route_to_root(const UiEvent& event, uint32_t now_ms);
	/// @brief `route_to_root` for @p scene, a root scene that need not be the stack's: the input a host hands to a root
	///        view by name while another view is the root (`main`'s UIs drive the clip view whichever view is root).
	/// @param scene The scene. @param event The event. @param now_ms The wall clock.
	/// @return True if @p scene reported `handled`.
	bool route_to(Scene& scene, const UiEvent& event, uint32_t now_ms);
	/// @brief Route @p event to the scene a stacked scene hands it on to (`Scene::hand_on`), the topmost that does, as
	///        `route_to` routes it: ahead of the input top, whatever is stacked over the scene handing it on. Every
	///        scene above the root scene is asked; with none at the bottom, every scene, with no root.
	/// @param event The event. @param now_ms The wall clock.
	/// @return Whether that scene took it (`Scene::handle_handed`); nothing when no stacked scene hands it on.
	std::optional<bool> route_handed(const UiEvent& event, uint32_t now_ms);
	/// @brief May the pad at (@p x, @p y) go to the root scene now, through `route_live_pad`?
	///
	/// A press may when the root takes the input (no scene over it), claims the pad (`Scene::claims_live_pad`), and
	/// nothing waits ahead of it: no event in this tick's window, no card routine holding input, input not locked.
	/// Otherwise it goes through the lowering as any pad does, so the order of input holds. A release may whenever its
	/// press went live, so a press and its release never split between the two paths and the note it started always
	/// ends.
	/// @param on True for a press, false for a release.
	bool live_pad_open(uint8_t x, uint8_t y, bool on);
	/// @brief Hand a pad to the root scene at once, outside the lowering and its tick window, applying its result.
	///        The lowering still records the pad's level (held for the `UiContext` and the scenes after) and the
	///        sticky-shift rule a pad press applies; it queues no event. Call only when `live_pad_open` said so.
	/// @param velocity The press's velocity, 0 for a release. @param now_ms The wall clock.
	/// @return True if the root scene reported `handled`.
	bool route_live_pad(uint8_t x, uint8_t y, uint8_t velocity, uint32_t now_ms);
	/// @brief Hand the release of the pad at (@p x, @p y) to the root scene through `route_live_pad` when its press
	///        went live, whatever now takes the input: a screen opened over the root after the press never sees the
	///        release, and the note the root started ends.
	/// @param now_ms The wall clock.
	/// @return True when the release went to the root; false, doing nothing, when the press did not go live.
	bool release_live_pad(uint8_t x, uint8_t y, uint32_t now_ms);
	/// @brief The presses that went live to the root stay held there, and their releases go to whatever takes the input
	///        then: a screen opened over the root that reads the root's held presses itself (the note-row editor, whose
	///        audition pads select its row) takes their releases as `main`'s current UI does.
	void forget_live_pads() { live_pads_ = widgets::core::PadMask{}; }
	/// @}

	/// @brief Take or release the host's hold on the SD-routine lock, deferring board input while it is held.
	///
	/// The lock is held while the host holds it or a stacked scene defers input (`Scene::defers_input`). Releasing it
	/// replays the deferred queue, so this opens the lowering's tick window like any other feed does -- see the
	/// tick-window note on this class.
	/// @param busy True to take the lock.
	void set_sd_busy(bool busy);

	/// @brief When the shell next has something to do with no input at all.
	/// @return The absolute deadline in milliseconds, or `std::nullopt` when nothing is armed --
	///         the scheduler may then sleep until the next input. Recomputed at the end of every
	///         `tick()` from the surface gates, the widgets' gate, every service's `next_timer()`,
	///         and the `next_timer()` of every stacked scene for which step 8b armed no gate at all
	///         (`timer_arms_a_gate`) -- a scene whose timer did reach a gate already has its
	///         deadline read from that gate. The three that reach the scene loop are the full
	///         opt-out, a scene covered on every surface it claims, and an OLED-only claim on a
	///         profile with no OLED surfaces.
	///
	///         A frame-driven scene (`Scene::frame_driven`) is woken at the next frame boundary,
	///         `ShellConfig::frame_ms` after the last, or at its own `next_timer()` when that is sooner. So a scene
	///         that animates every frame (the audio clip's play cursor) costs one wake per frame, not one per tick,
	///         and a host that schedules on this value runs at the frame rate.
	std::optional<uint32_t> next_wake() const { return next_wake_; }
	/// @brief The router, for a spec that asks what it dropped.
	/// @return The router.
	const Router& router() const { return router_; }
	/// @brief `next_wake()`, asked between ticks: a fact raised since the last tick is a wake now.
	///
	/// `next_wake()` is computed at the bottom of each tick, so it cannot know of a fact a legacy
	/// callback raised since; the shell's own slot of the dirty set does.
	/// @param now_ms The clock now.
	/// @return \p now_ms while the shell has facts to drain, else `next_wake()`.
	std::optional<uint32_t> next_wake(uint32_t now_ms) const {
		return base::notify::dirty().pending(base::notify::DirtyConsumer::Shell) ? std::optional<uint32_t>{now_ms}
		                                                                         : next_wake_;
	}
	/// @brief Bring `next_wake()` forward to any scene's timer as it stands now.
	///
	/// For a host that acts on the scenes between ticks (the guest's drains hand a scene its answer after `tick`
	/// returned): a timer that answer moved is otherwise unseen until something else wakes the shell. Only ever
	/// earlier, never later: a deadline already set stands.
	/// @param now_ms The clock now.
	void reconsider_wake(uint32_t now_ms);
	/// @brief Drop every input fed since the last tick, and close the tick window it opened.
	///
	/// For a host whose scenes leave without a tick: what was fed for them would otherwise wait in the open window and
	/// be routed by the next tick to whatever scenes are up by then. The lowering keeps its held buttons and partial
	/// detents (`InputLowering::discard_pending`).
	void discard_pending_input();
	/// @brief Whether input was fed since the last tick: the tick window is open.
	bool input_pending() const { return tick_open_; }

	/// @name Inspection
	/// @{
	SceneStack& stack() { return stack_; }
	[[nodiscard]] const SceneStack& stack() const { return stack_; }
	/// @brief How many times the pad grid has been drawn: a step that drew it changed this. Test-only inspection: no
	///        scene or host decides from it.
	[[nodiscard]] uint32_t grid_renders() const { return grid_renders_; }
	InputLowering& lowering() { return lowering_; }
	Notices& notices() { return notices_; }
	/// @brief The slots `set_services` last installed, for a host or a spec that wants to say which
	///        objects are wired in without owning them itself.
	const Services& services() const { return services_; }
	/// @return Every gesture the stack's scenes and the services are in the middle of.
	[[nodiscard]] Gestures gestures() const;
	const SurfaceSet& surfaces() const { return surfaces_; }
	/// @brief The topmost non-empty `greyout_mask()` on the stack (`SceneStack::topmost_greyout`),
	///        as re-queried on the last tick the stack changed.
	widgets::grid::GreyoutMask greyout() const { return greyout_; }
	/// @brief How many LED declarations were dropped for naming a board LED past
	///        `LedFrame::kMaxEntries`.
	uint32_t leds_dropped() const { return leds_dropped_; }
	/// @brief Whether board LED @p led blinked on a shared phase at the last frame's LED derivation (an LED blinking is
	///        on and off on the board in turn, so its state alone does not say so).
	/// @brief Restart @p rate's shared blink from @p at_ms, as a `blinkLed` from outside the scenes does
	///        (`indicator_leds::blinkLed`: every LED blinking on that rate starts its phase again); the next tick
	///        applies it.
	/// @param rate  The phase to restart.
	/// @param at_ms When it was asked for, on the shell's clock.
	void restart_blink(widgets::core::BlinkRate rate, uint32_t at_ms) {
		pending_blink_restarts_[std::to_underlying(rate)] = at_ms;
	}
	/// @brief Where @p rate's shared blink last (re)started (`Shell::derive_leds`).
	[[nodiscard]] const widgets::core::BlinkPhase& blink_phase(widgets::core::BlinkRate rate) const {
		return blink_phases_[std::to_underlying(rate)];
	}
	[[nodiscard]] bool led_blinking(widgets::core::LedId led) const {
		const auto i = static_cast<size_t>(led);
		return i < shared_rate_.size() && shared_rate_[i] >= 0;
	}
	/// @brief How many times the idle deadline came and went with no `SceneKind::Screensaver`
	///        scene for the stack to push (`Screensaver::push_refused`).
	/// @return 0 normally; 1 once the screensaver service has latched itself off, which is what
	///         `screensaver_idle_ms > 0` does on an application that has not registered a
	///         screensaver scene.
	uint32_t screensaver_push_refused() const { return screensaver_.push_refused(); }
	/// @brief The idle period the screensaver service is running on; 0 while it is switched off.
	///        What `set_screensaver_idle_ms` last installed, or `ShellConfig`'s value if nothing has.
	uint32_t screensaver_idle_ms() const { return screensaver_.idle_ms(); }
	/// @}

	/// @brief The shell's half of the UI test harness's `.state` snapshot.
	///
	/// `"scene <KindName>[/<qualifier>]"` per stacked scene, **top first**, then `"lock input"`
	/// while the input lock is held, then `"notice <Kind> <arg>"` while the popup scene is on the
	/// stack. The surfaces' half (pads, LEDs, indicators) comes from the `SurfaceSet` side of the
	/// harness.
	///
	/// A scene of an application kind, which the shell has no name for, is spelled `app<n>`,
	/// qualified by its `SceneId::arg` when that is non-zero (`app16/3`). `Popup` is qualified by
	/// its popup type's name (`Popup/General`); every other shell kind is spelled bare. The
	/// `notice` line names the `Notice::Kind` that raised the popup and the text it resolved to
	/// (`notice Text SAVED`; an error with no l10n bridge resolves to its digits, `notice Error
	/// 248`).
	/// @return The lines, each newline-terminated; empty when nothing is stacked or locked.
	std::string state_lines() const;

private:
	/// @brief `route_to`'s delivery, to `Scene::handle_handed` when @p handed (`route_handed`'s) and `Scene::handle`
	///        otherwise.
	bool deliver(Scene& scene, const UiEvent& event, uint32_t now_ms, bool handed);
	/// @brief `on_model_changed` on every stacked scene, `Dirty::SongSwapped`'s bare re-query, and
	///        the dirty facts onto the gates.
	///
	/// `Dirty::Oled` invalidates the OLED surfaces; `GridMain`/`GridSidebar`/`ClipContent`/
	/// `NoteRows`/`FavouritesBank` invalidate the grid; every other fact is a model change with no surface named,
	/// so it invalidates both. `Dirty::SongSwapped` additionally -- once every scene has had its
	/// `on_model_changed` -- calls `replace_root(hooks.root_for_song(ctx))` if `set_song_hooks`
	/// was given real hooks; this is the narrower of the song-swap protocol's two paths (see
	/// `song_loading`'s own doc for the bracketed one) and a no-op with none set.
	/// @param dirty    This tick's drained facts.
	/// @param owed_at  Unset at the top of the tick, where this tick's render draws them; the tick's
	///                 clock at its end, where the frames are owed to the next tick and armed at a
	///                 deadline of now.
	void apply_dirty(const base::notify::DirtySet& dirty, std::optional<uint32_t> owed_at = std::nullopt);
	/// @brief Close the lowering's tick window and route everything ordinary out of it.
	/// @param now_ms The tick's wall clock.
	void pump_input(uint32_t now_ms);
	/// @brief Leave the scene over the root once BACK has been held for the long press, once a press, while the shell
	///        reads the board: legacy's `TimerName::BACK_MENU_EXIT`, which ran the current UI's `exitUI`.
	/// @param now_ms The tick's wall clock.
	void leave_on_held_back(uint32_t now_ms);
	/// @brief When a held BACK is next due to leave a scene, while it may.
	/// @return The absolute deadline, or none.
	[[nodiscard]] std::optional<uint32_t> held_back_due() const;
	/// @brief Tick the scene stack top-down, stopping below the first scene that occludes the
	///        grid, then every service.
	/// @param now_ms The tick's wall clock.
	/// @param dt_ms  Milliseconds since the previous tick.
	void tick_stack(uint32_t now_ms, uint32_t dt_ms);
	/// @brief The lowest scene an OLED surface with role \p role actually draws.
	///
	/// Walk down from the top while each scene lets the one below show through
	/// (`Scene::oled_transparent`); the scene that stops the walk is the lowest one that has to be
	/// drawn. **Per role**, because transparency is declared per role.
	///
	/// Factored out of `render_oled` so step 8b's timer arming can ask the same question the render
	/// answers -- a scene below this index cannot paint this surface, so arming its gate is a
	/// repaint and a blit that nothing can see.
	///
	/// @param role The surface's role.
	/// @return The index into `stack_.scenes()`, or 0 for an empty stack.
	size_t oled_lowest(SurfaceRole role) const;
	/// @brief Can the scene at \p index paint the pad grid at all?
	///
	/// Two conditions, and the second is easy to forget: the scene has to sit at or above
	/// `grid_base()`, *and* the profile's grid surface has to have storage -- `render_grid` returns
	/// before the stack walk without it, so on such a profile the answer is no for every scene.
	///
	/// @param index The scene's index into `stack_.scenes()`.
	/// @return True when a grid repaint armed for this scene could reach the panel.
	bool grid_paintable(size_t index);
	/// @brief Can the scene at \p index paint OLED surface \p s at all?
	///
	/// The `oled_lowest` test, plus the `Style` `render_oled` itself demands.
	///
	/// @param s     The surface.
	/// @param index The scene's index into `stack_.scenes()`.
	/// @return True when an OLED repaint armed for this scene could reach that panel.
	bool oled_paintable(const OledSurface& s, size_t index);
	/// @brief Would step 8b arm any gate for the scene at \p index?
	///
	/// The one-bool form of what step 8b does: a claimed surface only counts when this scene sits at
	/// or above that surface's base, and the OLED half only counts when the profile has an OLED
	/// surface at all. `compute_next_wake` asks it, because a scene that armed nothing has no gate
	/// deadline standing in for its timer.
	///
	/// @param index    The scene's index into `stack_.scenes()`.
	/// @param surfaces The scene's `timer_repaints()` claim.
	/// @return True when at least one gate would be armed.
	bool timer_arms_a_gate(size_t index, Scene::RepaintSurfaces surfaces);
	/// @brief The lowest scene the pad grid actually draws: the topmost non-overlay scene.
	///
	/// Everything above it is a grid overlay by construction. A stack of nothing but overlays has no
	/// base and starts at the root. Factored out of `render_grid` for the reason `oled_lowest` is.
	///
	/// @return The index into `stack_.scenes()`, or 0 for an empty stack.
	size_t grid_base() const;
	/// @brief Draw one OLED surface: the topmost opaque scene for its role, and everything above.
	/// @param s The surface.
	/// @return False when the surface could not be drawn (no `Style`), so the caller does not mark
	///         an untouched canvas for blitting.
	bool render_oled(OledSurface& s);
	/// @brief Draw the notice scenes at the top of the stack over @p s's saved frame, as `tick_notices` does.
	/// @param s      The surface: the main panel.
	/// @param now_ms The wall clock, which the scenes' timers count from.
	void render_notice_layer(OledSurface& s, uint32_t now_ms);
	/// @brief Keep @p s's canvas as the frame beneath the notices, the first time a render pass reaches them (or its
	///        end); the main panel's only.
	void save_beneath_notices(const OledSurface& s);
	/// @brief Draw the pad grid: the base scene, then the overlays, then the stack's greyout.
	/// @param now_ms The tick's wall clock.
	void render_grid(uint32_t now_ms);
	/// @brief Does stacked scene \p k render as covered (`ui::FrameInput::covered`)?
	/// @param k Index into `stack_.scenes()`.
	/// @return False for the input-frontmost scene and for one beneath it that every scene up to it
	///         passes pads to (`Scene::passes_pads_beneath`), each as the stack stood when this
	///         tick's first pad event arrived, if one did; true otherwise.
	bool covered(size_t k);
	/// @brief Count where this tick's render claimed differently from what `pump_input` decided.
	void audit_ownership();
	/// @brief Compose and resolve this tick's LED declarations into the LED surface.
	/// @param now_ms The tick's wall clock.
	void derive_leds(uint32_t now_ms);
	/// @brief Push the rendered surfaces to the hardware.
	/// @param now_ms The tick's wall clock.
	void flush(uint32_t now_ms);

	/// @brief Open the lowering's tick window if it is not already open.
	/// @param now_ms The clock to open it at.
	void ensure_tick_window(uint32_t now_ms);
	/// @brief The world around one event, as the scenes and services see it.
	/// @param now_ms The tick's wall clock.
	UiContext make_context(uint32_t now_ms) const;
	/// @brief Note that \p scene rendered this tick, at most once per tick.
	/// @param scene The scene that was just drawn.
	void append_rendered(Scene* scene);
	/// @brief The earliest deadline any gate, scene or service is waiting on.
	/// @param now_ms The tick's wall clock, which the scenes' relative timers are measured from.
	std::optional<uint32_t> compute_next_wake(uint32_t now_ms);
	/// @brief Move the frame clock past @p now_ms when a frame-driven scene is stacked: one frame on when the
	///        boundary has passed, or a fresh start a frame from now when the tick came more than a frame late.
	/// @param now_ms The clock now.
	void advance_frame_clock(uint32_t now_ms);
	/// @brief How long @p scene asks to wait: its `next_timer()`, or the time to the next frame boundary when it is
	///        frame-driven and that is sooner.
	/// @param scene A stacked scene. @param now_ms The clock now.
	/// @return Milliseconds from now, or `std::nullopt` when the scene asks for no wake.
	std::optional<uint32_t> scene_wait(const Scene& scene, uint32_t now_ms) const;
	/// @brief Rebuild `service_list_` from `services_` plus the shell's own `notices_` and
	///        `screensaver_`, each listed once.
	///
	/// Clears first, so it is idempotent and leaves nothing from a previous `services_` behind.
	/// Called from the constructor and from `set_services`, and it is deliberately the only
	/// writer of `service_list_`: the two callers sharing one body is what keeps the re-install
	/// path's dedup identical to the constructor's rather than a second copy of it that can drift.
	void rebuild_service_list();

	SurfaceSet& surfaces_;
	BoardProfile profile_;
	ShellConfig config_;
	Services services_;
	/// The shell's own scene table: the application's, plus the four overlay scenes below.
	std::array<Scene*, kMaxSceneKinds> table_{};
	SceneRegistry registry_;
	SceneStack stack_;
	InputLowering lowering_;
	Router router_;
	PopupScene popup_;
	ConsoleScene console_;
	WorkingScene working_;
	/// The horizontal-menu notification banner `Notices` draws; installed into `table_` beside the three above.
	NotificationScene notification_;
	/// The shell's own boot splash and song-loading scenes, installed into `table_` alongside
	/// `popup_`/`console_`/`working_` above -- unlike `SceneKind::Screensaver`, which names no
	/// shell-owned scene at all (see `screensaver_`'s own doc).
	LoadingScene loading_;
	/// Pushes/pops `SceneKind::Screensaver` after idle. Deliberately does *not* own a scene
	/// instance the way `popup_`/`console_`/`working_`/`loading_` do: the real animation
	/// is `ScreensaverScene` in `src/ui/scenes`, registered by the application (or a spec's stand-in) like any other
	/// scene, so `table_[Screensaver]` is left exactly as `registry.find()` reported it.
	Screensaver screensaver_;
	Notices notices_;
	/// `mod_knobs`, `global_controls`, `midi_learn`, `load_save`, `edits`, `Notices` and `Screensaver`, each listed
	/// once. Built by `rebuild_service_list()` -- from the constructor, and again from every
	/// `set_services()` call -- rather than once per tick, since the slots change only when an
	/// application says so.
	base::containers::FixedVector<Service*, 7> service_list_;
	/// The hooks `song_loading(false)` and a bare `Dirty::SongSwapped` ask for the application's
	/// song root through; unset (`root_for_song == nullptr`) until `set_song_hooks` is called.
	SongHooks song_hooks_;

	/// The stack's topmost non-empty `greyout_mask()`, re-queried whenever the stack changes.
	widgets::grid::GreyoutMask greyout_{};
	/// The sysex/MIDI display mirror `flush` drives after a real blit of the `Main` surface.
	Mirror mirror_;
	/// @brief The painted tween @p ended's end, on this tick's composed @p grid: its fade begins from the painter's end
	///        state, or with none the painter hears it has finished.
	void end_painted_tween(ActiveTween ended, ui::gfx::grid::PadGrid& grid, uint32_t now_ms);

	/// The grid tween's "from" frame: a snapshot taken by `start_tween` of the grid as it stood at
	/// that moment (none for a painted tween, until its fade). `std::nullopt` whenever `GridSurface::tween` is, and
	/// cleared together with it;
	/// held here rather than on `GridSurface` because it is a `Shell`-side concern (the surface
	/// pool has no business owning a whole extra framebuffer) and `PadGrid` has no default
	/// constructor for a plain array member to hold before a tween's first snapshot.
	std::optional<ui::gfx::grid::PadGrid> tween_from_;
	/// Scratch storage for `ScrollH`/`ScrollV` tween steps: `ui::gfx::grid::scroll_horizontal`/
	/// `scroll_vertical` read `incoming` at column/row indices other than the one they are
	/// writing, so blending straight into the live grid could read a cell this same pass already
	/// overwrote. Reused every step rather than a per-tick stack local (~1.5 KB for `kMaxGridRows`
	/// x `kMaxGridCols` `Color`s -- `PadGrid`'s own doc), since `Shell` already lives for the whole
	/// tick loop and the render path should not pay for it on every call.
	std::optional<ui::gfx::grid::PadGrid> tween_scratch_;
	/// The shared blink phases, indexed by `ui::BlinkRate`, and the rate each board LED blinked on at the last
	/// `derive_leds` (-1 for none), so an LED that starts blinking restarts its rate.
	ui::widgets::core::BlinkPhase blink_phases_[2]{};
	/// `restart_blink` asked for, and when, for the next `derive_leds`.
	std::array<std::optional<uint32_t>, 2> pending_blink_restarts_{};
	std::array<int8_t, widgets::core::LedFrame::kMaxEntries> shared_rate_ = [] {
		std::array<int8_t, widgets::core::LedFrame::kMaxEntries> a{};
		a.fill(-1);
		return a;
	}();
	/// The scenes stacked when the last tick ended; one missing from it was pushed since.
	base::containers::FixedVector<Scene*, kStackDepth> up_at_last_tick_;
	/// The scenes drawn this tick, in the order they were drawn; each gets one `after_render()`.
	base::containers::FixedVector<Scene*, kStackDepth> rendered_this_tick_;
	/// The widget-owned shapes `pump_input` left in the snapshot this tick.
	widgets::core::InputClaims owned_{};
	/// The widget-owned shapes `pump_input` withdrew and routed this tick.
	widgets::core::InputClaims routed_{};
	/// The scenes stacked, and those of them that could read pads, when this tick's first pad event came off the
	/// queue, and whether one did.
	base::containers::FixedVector<Scene*, kStackDepth> stacked_at_pads_;
	base::containers::FixedVector<Scene*, kStackDepth> pad_readers_;
	bool pads_arrived_ = false;
	/// The scene `pump_input` last asked `Scene::owns`, and whether a different one was asked earlier this tick.
	Scene* decider_ = nullptr;
	bool deciders_differ_ = false;
	std::optional<uint32_t> next_wake_;
	uint32_t last_ms_ = 0;
	/// @brief The next frame boundary for frame-driven scenes, on the shell's clock.
	uint32_t next_frame_ms_ = 0;
	/// Whether the last tick stacked a frame-driven scene: the next frame is due a frame after a run starts.
	bool frame_driven_last_tick_ = false;
	/// Whether the lowering accepted anything this tick -- `RepaintGate::needs_frame`'s
	/// `had_input`, and the port of legacy's `anything` flag in `readButtonsAndPads`
	/// (`origin/main:src/deluge/deluge.cpp`).
	bool had_input_ = false;
	/// Whether the lowering's tick window is open; see the class note on the tick window.
	bool tick_open_ = false;
	/// The pads whose press went to the root through `route_live_pad`, so their release goes the same way.
	widgets::core::PadMask live_pads_{};
	/// The pads whose press was fed to a scene over the root (`take_arriving_pad`), so their release is too.
	widgets::core::PadMask fed_pads_{};
	/// @brief A board pad, as it arrives while the shell reads the board: a live pad to the root; over the root, by the
	///        input top's claim and shortcut rule, fed to it, swallowed, or handed on.
	/// @return Whether it is decided here; false to lower it as any pad.
	bool take_arriving_pad(uint8_t x, uint8_t y, uint8_t velocity, uint32_t now_ms);
	/// @brief Tell the host's forwards the root may have moved (`HostForwards::root_may_have_moved`).
	void tell_root_may_have_moved();
	/// @brief Whether @p top, over the root, takes the pad in column @p x itself (`Scene::grid_pad_claim`).
	[[nodiscard]] bool claims_pad(const Scene& top, uint8_t x);
	/// The root visit `live_pads_` belongs to (`SceneStack::root_generation`): a new root starts with none.
	uint32_t live_root_generation_ = 0;
	/// The pad grid's draws so far (`grid_renders`).
	uint32_t grid_renders_ = 0;
	/// The host's own hold on the SD-routine lock (`set_sd_busy`); a scene's is asked each tick.
	bool host_sd_busy_ = false;
	/// @brief Hold the SD-routine lock while the host or a stacked scene asks for it; release it only when @p
	/// may_release.
	void sync_sd_busy(bool may_release);
	/// Whether `tick()` has ever run, so the first tick's `dt` is 0 rather than the boot clock.
	bool ticked_ = false;
	/// `set_owns_notices`.
	bool owns_notices_ = true;
	bool reads_board_ = false; ///< `set_reads_board`.
	/// The press time of the BACK hold that last left a scene, so one press leaves one.
	std::optional<uint32_t> back_hold_spent_;
	HostForwards* host_forwards_ = nullptr; ///< `set_host_forwards`.
	/// `set_draws_notice_popups`.
	bool draws_notice_popups_ = true;
	/// `set_draws_notification`.
	bool draws_notification_ = true;
	/// The main panel's last frame as it stood beneath the notice scenes, for `tick_notices` to draw them over.
	std::array<uint8_t, kOledStorageBytes> oled_beneath_notices_{};
	/// When `tick_notices` next redraws for a notice scene's own timer (a console step, the working animation).
	std::optional<uint32_t> notice_layer_due_ms_;
	/// `Notices::popup_retargets` as `tick_notices` last saw it.
	uint32_t notice_layer_retargets_ = 0;
	/// How many LED declarations named a board LED at or past `LedFrame::kMaxEntries` and could
	/// therefore neither be diffed nor sent. Should stay at zero; non-zero means the board profile
	/// has outgrown the shadow arrays.
	uint32_t leds_dropped_ = 0;
};

/// @brief How often a render's claims disagreed with what the shell asked its scene before it.
///
/// Process-wide rather than per `Shell`, so a test run can check every shell it built. Both counts
/// should stay at zero; non-zero means a `Scene::owns` answer has drifted from what its widgets
/// read.
struct OwnershipAudit {
	/// A widget claimed a shape its scene said it did not own: the event went to `handle()`, and
	/// the widget read nothing.
	uint32_t undeclared_claims = 0;
	/// A scene owned a shape that no widget claimed: the event went nowhere.
	uint32_t unclaimed_owned = 0;
};

/// @brief The process-wide ownership audit.
/// @return The counts, writable so a test can reset them.
OwnershipAudit& ownership_audit();

} // namespace deluge::ui::shell
