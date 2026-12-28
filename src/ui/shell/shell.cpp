#include "ui/shell/shell.h"

#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"
#include "libdeluge/control_surface.h"
#include "ui/shell/gesture.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/leds.h"
#include "ui/shell/notices.h"
#include "ui/shell/profile.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/service.h"
#include "ui/shell/surfaces.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/grid/effects.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/oled/frame.h"

import std.compat;

import deluge.ui.gfx.grid.tween;

namespace deluge::ui::shell {

namespace {

using base::notify::Dirty;

/// @brief Legacy's full greyout strength, as `ui::widgets::grid::greyout`'s `amount` argument.
///
/// The toolkit's `amount` *is* legacy's `greyProportion` (`ui/widgets/grid/effects.h`: "Legacy's `greyProportion`, the
/// argument `Color::grey_out` takes"), and `greyProportion` is not the 0..1 float the callers pass --
/// `setGreyoutAmount(float)` scales it: `greyProportion = newAmount * 6500000` (`hid/led/pad_leds.cpp`). Every place
/// that greys a whole view outright asks for the full amount, `setGreyoutAmount(1)` (`PadLEDs::reassessGreyout`'s
/// instant branch, `skipGreyoutFade`, `doGreyoutInstantly`, and the end of the fade in `timerRoutine`), so the scaled
/// constant is `1 * 6500000`. (The fractional values at `timerRoutine` (`pad_leds.cpp`) are a transition ramping the
/// same scale in and out, which the tween driver owns.) `Color::grey_out` then reads it as `0x808080 - proportion` plus
/// `totalRGB * (proportion >> 5)` over a 23-bit shift (`Color::grey_out`), which is why the number is this size
/// rather than 0..255.
constexpr int32_t kGreyoutAmountFull = 6500000;

/// @brief Does \p f name a surface the shell can invalidate on its own?
///
/// `Oled` names the OLED surfaces; the grid facts (`TickSquares` among them: the playhead is drawn over the main pads,
/// and `FavouritesBank`: a browser's favourites row is main pads) name the grid. Deliberately a *denylist*:
/// a fact added to `notify::Dirty` later is untargeted until someone says otherwise, which
/// over-invalidates. An allowlist of the untargeted facts would instead leave a new fact
/// repainting nothing at all -- the one failure mode a dirty flag must not have.
bool names_a_surface(Dirty f) {
	return f == Dirty::Oled || f == Dirty::GridMain || f == Dirty::GridSidebar || f == Dirty::ClipContent
	       || f == Dirty::NoteRows || f == Dirty::TickSquares || f == Dirty::FavouritesBank;
}

/// @brief Is \p f a fact for a service alone, which repaints whatever it changes itself? `ViewLeds` is about the LEDs,
///        which derive every tick; `PlayedAutomation` tells the knobs a notice is waiting; `CountIn` tells the global
///        controls the count-in's popup moved; `ActiveClipChanged` tells the knobs on a held track to follow;
///        `TransportLeds` and `BatteryLed` are about the LEDs.
bool is_service_fact(Dirty f) {
	return f == Dirty::ViewLeds || f == Dirty::PlayedAutomation || f == Dirty::CountIn || f == Dirty::ActiveClipChanged
	       || f == Dirty::TransportLeds || f == Dirty::BatteryLed;
}

/// @brief Does \p dirty carry a fact that names no particular surface?
///
/// Such a fact is a model change whose consequences the shell cannot attribute, so it invalidates
/// both sides. A service's own fact (`is_service_fact`) is not one.
bool has_untargeted_fact(const base::notify::DirtySet& dirty) {
	for (uint8_t i = 0; i < static_cast<uint8_t>(Dirty::Count); i++) {
		const Dirty f = static_cast<Dirty>(i);
		if (!names_a_surface(f) && !is_service_fact(f) && dirty.has(f)) {
			return true;
		}
	}
	return false;
}

/// @brief Darken the columns of \p regions in \p grid: the main columns for `Main`, the sidebar's for `Sidebar`.
void clear_regions(ui::gfx::grid::PadGrid& grid, PadRegions regions) {
	const ui::gfx::grid::GridDimensions dims = grid.dims();
	const bool main = holds(regions, PadRegions::Main);
	const bool sidebar = holds(regions, PadRegions::Sidebar);
	if (!main && !sidebar) {
		return;
	}
	const uint8_t first = main ? 0 : dims.main_cols;
	const uint16_t last = sidebar ? dims.cols() : dims.main_cols;
	for (uint8_t y = 0; y < dims.rows; y++) {
		for (uint16_t x = first; x < last; x++) {
			grid.set(static_cast<uint8_t>(x), y, gfx::Color{});
		}
	}
}

/// @brief Assemble column pair \p pair_index's 16 pad colours from \p grid.
///
/// Legacy order (`PadLEDs::sortLedsForCol`, `hid/led/pad_leds.cpp`): column
/// `pair_index * 2` rows 0..7, then column `pair_index * 2 + 1` rows 0..7 -- `doubleColumn`'s two
/// back-to-back fills, each over `kDisplayHeight` (8) rows.
ColumnPair read_column_pair(const ui::gfx::grid::PadGrid& grid, uint8_t pair_index) {
	ColumnPair out{};
	const uint8_t rows = std::min<uint8_t>(grid.dims().rows, kColumnPairLeds / 2);
	const uint8_t x0 = static_cast<uint8_t>(pair_index * 2);
	const uint8_t x1 = static_cast<uint8_t>(x0 + 1);
	uint8_t idx = 0;
	for (uint8_t y = 0; y < rows; y++) {
		out.colours[idx++] = grid.row(y)[x0];
	}
	for (uint8_t y = 0; y < rows; y++) {
		out.colours[idx++] = grid.row(y)[x1];
	}
	return out;
}

/// @brief Elementwise equality for `KnobIndicator`, which (unlike `ColumnPair`) declares no
///        `operator==` of its own. Iterates the real extent of `levels` rather than a hardcoded
///        4, so this does not silently go stale if that array's size ever changes.
bool same_indicator(const widgets::core::KnobIndicator& a, const widgets::core::KnobIndicator& b) {
	for (size_t i = 0; i < std::size(a.levels); i++) {
		if (a.levels[i] != b.levels[i]) {
			return false;
		}
	}
	return true;
}

/// @brief How many knob indicators the board has: `IndicatorId::Lower` and `::Upper`.
///
/// `IndicatorId` (`ui/widgets/core/led_frame.h`) declares no `Count`, and `LedFrame::indicator_in_range`
/// hardcodes this same "2" privately -- this is the shell's own name for that same fact, not a
/// duplicate source of truth to keep in sync with a differently-spelled one.
constexpr uint8_t kIndicatorCount = 2;

/// @brief Legacy's "come back in a little while" retry interval for backpressured pad sends.
///
/// `setTimerForSoon` (`hid/led/pad_leds.cpp`) re-arms `TimerName::MATRIX_DRIVER` at
/// 20 ms when `deluge_control_pad_output_space()` was too small to send (the `sendOutMainPadColours`
/// / `timerRoutine` backpressure paths).
constexpr uint32_t kBackpressureRetryMs = 20;

/// @brief The tween's blend parameter, 0..65535, from elapsed time over its duration.
///
/// `elapsed * 65536 / duration` rather than `* 65535`: at `elapsed == duration / 2` this lands on
/// an exact half (e.g. 100/200 -> 32768) instead of landing one short of it.
/// @pre `duration_ms > 0` and `elapsed_ms < duration_ms` -- the caller never asks once a tween has
///      run its full duration (it clears instead), so the unreachable `t == 65536` overflow of a
///      true 0..65535 scale, and the zero-duration divide, never arise.
uint16_t tween_progress(uint32_t elapsed_ms, uint32_t duration_ms) {
	const uint64_t t = (static_cast<uint64_t>(elapsed_ms) * 65536u) / duration_ms;
	return static_cast<uint16_t>(std::min<uint64_t>(t, 65535u));
}

/// @brief How often a running tween should ask for its next step, per `ActiveTween::Kind`.
///
/// Only `Fade` and the greyout ramp have a legacy per-kind timer to cite; `ScrollH`'s legacy
/// counterpart has its own faster one, and `ScrollV`'s has none at all (its caller drives it
/// directly rather than the animation re-arming itself) -- ported values are cited per kind below.
/// This cadence only governs `Shell::next_wake()`'s reported deadline: the driver itself
/// re-evaluates every tick regardless, so a caller ticking faster than this still animates
/// correctly. Used both by `Shell::start_tween` (the initial deadline) and `render_grid` (each
/// mid-tween step's re-arm).
/// @param kind Which tween is running.
/// @return Milliseconds until the next step should be considered due.
uint32_t tween_cadence_ms(ActiveTween::Kind kind) {
	switch (kind) {
	case ActiveTween::Kind::Fade:
		// `renderFade` re-arms `TimerName::MATRIX_DRIVER` at `UI_MS_PER_REFRESH`
		// (`hid/led/pad_leds.cpp`; 50 ms, `board_config.h`).
		return 50;
	case ActiveTween::Kind::ScrollH:
		// `horizontal::renderScroll` re-arms at `UI_MS_PER_REFRESH_SCROLLING`
		// (`origin/main:src/deluge/hid/led/pad_leds.cpp`; 7 ms, `board_config.h`).
		return 7;
	case ActiveTween::Kind::ScrollV:
		// `vertical::renderScroll` (`origin/main:src/deluge/hid/led/pad_leds.cpp`) re-arms no timer of its own
		// at all -- its caller drives each step directly. `UI_MS_PER_REFRESH` (50 ms) is this
		// port's own choice for "how often to ask", not a legacy value; there is none to cite.
		return 50;
	case ActiveTween::Kind::GreyOut:
		// The greyout ramp re-arms at `UI_MS_PER_REFRESH` too (`timerRoutine` in `pad_leds.cpp`; 50 ms).
		return 50;
	case ActiveTween::Kind::Painted:
		// A painted tween names its own (`ActiveTween::cadence_ms`); this is the fallback.
		return 50;
	}
	return 50;
}

/// @brief @p tw's step cadence: its own, else its kind's.
uint32_t cadence_of(const ActiveTween& tw) {
	return tw.cadence_ms != 0 ? tw.cadence_ms : tween_cadence_ms(tw.kind);
}

} // namespace

const char* scene_kind_name(SceneKind k) {
	switch (k) {
	case SceneKind::Null:
		return "Null";
	case SceneKind::Popup:
		return "Popup";
	case SceneKind::Console:
		return "Console";
	case SceneKind::Working:
		return "Working";
	case SceneKind::Loading:
		return "Loading";
	case SceneKind::Screensaver:
		return "Screensaver";
	case SceneKind::Notification:
		return "Notification";
	default:
		return nullptr;
	}
}

Shell::Shell(SurfaceSet& surfaces, const BoardProfile& profile, const SceneRegistry& registry, Services services,
             ShellConfig config)
    : surfaces_(surfaces), profile_(profile), config_(config), services_(services),
      registry_{std::span<Scene* const>{table_}}, stack_(registry_), lowering_(profile, config.lowering),
      router_(stack_, services, lowering_), screensaver_(stack_, config.screensaver_idle_ms, config.seed),
      notices_(stack_, profile_, popup_, console_, working_, notification_) {
	for (size_t i = 0; i < table_.size(); i++) {
		table_[i] = registry.find(static_cast<SceneKind>(i));
	}
	// The shell owns these kinds outright: `Notices` drives the first three instances directly and
	// `song_loading()` drives `Loading`, so a scene an application registered in one of those slots
	// could never be told anything. `SceneKind::Screensaver` is deliberately
	// absent from this list -- see `screensaver_`'s own doc.
	table_[static_cast<size_t>(SceneKind::Popup)] = &popup_;
	table_[static_cast<size_t>(SceneKind::Console)] = &console_;
	table_[static_cast<size_t>(SceneKind::Working)] = &working_;
	table_[static_cast<size_t>(SceneKind::Notification)] = &notification_;
	table_[static_cast<size_t>(SceneKind::Loading)] = &loading_;

	rebuild_service_list();
}

void Shell::set_services(Services services) {
	// Three things hold the slots and all three must move together: this shell's own copy, the
	// `Router`'s by-value copy (which is what routing actually reads -- `Router::route` consults
	// `services_.mod_knobs` etc., not `service_list_`), and the deduplicated per-tick list. A
	// change that updated two of the three would leave a shell that either ticks services it never
	// routes to or routes to services it never ticks, and each half passes the other's tests.
	services_ = services;
	router_.set_services(services);
	rebuild_service_list();
}

void Shell::rebuild_service_list() {
	// The slots change only when an application installs them, so the deduplicated list is built
	// here rather than three times a tick. The `Services` slots default to the one shared
	// `null_service()`, and nothing stops an application putting one object in two of them; a
	// service must be ticked, asked for LEDs and asked for its timer exactly once.
	//
	// The clear is what makes a *re*-install correct: rebuilt from scratch, so a service installed
	// by an earlier call is not left behind, and installing the same set twice cannot double an
	// entry (which would double-tick it and ask it for LEDs twice in one frame).
	service_list_.clear();
	Service* const all[] = {services_.mod_knobs, services_.global_controls, services_.midi_learn,
	                        services_.load_save, services_.edits,           &notices_,
	                        &screensaver_};
	for (Service* service : all) {
		if (service == nullptr) {
			continue;
		}
		bool seen = false;
		for (Service* already : service_list_) {
			seen = seen || already == service;
		}
		if (!seen) {
			(void)service_list_.try_push_back(service);
		}
	}
}

void Shell::drain_outcomes() {
	base::notify::Outcome outcome{};
	while (base::notify::outcomes().pop(outcome)) {
		for (Service* service : service_list_) {
			service->on_outcome(outcome);
		}
	}
}

void Shell::init(SceneId initial) {
	stack_.push(initial);
}

void Shell::boot() {
	// No `init()` call: nothing goes on the stack here, so the panels stay blank until the
	// application pushes its own root. See the header for why `boot()` puts up no splash.
	for (OledSurface& s : surfaces_.oled()) {
		s.gate.request_repaint();
	}
	surfaces_.grid().gate.request_repaint();
	lowering_.widgets_gate().request_repaint();
}

void Shell::set_highlighting(ui::widgets::core::Highlighting h) {
	surfaces_.set_highlighting(h);
	for (OledSurface& s : surfaces_.oled()) {
		s.gate.request_repaint();
	}
}

void Shell::set_rounded(bool rounded) {
	surfaces_.set_rounded(rounded);
	for (OledSurface& s : surfaces_.oled()) {
		s.gate.request_repaint();
	}
}

void Shell::song_loading(bool loading) {
	if (loading) {
		stack_.reset();
		(void)stack_.push(SceneId{SceneKind::Loading, 0});
		return;
	}
	stack_.pop(SceneKind::Loading);
	if (song_hooks_.root_for_song != nullptr) {
		(void)stack_.replace_root(song_hooks_.root_for_song(song_hooks_.ctx));
	}
	// No hooks: the stack is left exactly as `pop` leaves it -- empty, `top()` the `NullScene` --
	// per this method's own doc.
}

// -- Feeding ----------------------------------------------------------------------------------

void Shell::route_input(uint32_t now_ms) {
	sync_sd_busy(/*may_release=*/true);
	pump_input(now_ms);
	leave_on_held_back(now_ms);
}

void Shell::ensure_tick_window(uint32_t now_ms) {
	if (!tick_open_) {
		lowering_.begin_tick(now_ms);
		tick_open_ = true;
	}
}

void Shell::discard_pending_input() {
	lowering_.discard_pending();
	tick_open_ = false;
}

void Shell::on_board_event(const DelugeInputEvent& ev, uint32_t now_ms) {
	// Before lowering, not instead of it: see `Screensaver::note_activity`'s doc on why the event
	// that wakes the screensaver must still reach the scene beneath it.
	screensaver_.note_activity(now_ms);
	if (reads_board_ && ev.kind == DELUGE_EVENT_PAD
	    && take_arriving_pad(ev.x, ev.y, static_cast<uint8_t>(std::clamp<int16_t>(ev.value, 0, 255)), now_ms)) {
		return;
	}
	ensure_tick_window(now_ms);
	lowering_.on_board_event(ev, now_ms);
}

bool Shell::claims_pad(const Scene& top, uint8_t x) {
	const uint8_t audition = static_cast<uint8_t>(surfaces_.grid().grid().dims().main_cols + 1);
	const Scene* const root = stack_.root();
	switch (top.grid_pad_claim()) {
	case GridPadClaim::All:
		return true;
	case GridPadClaim::None:
	case GridPadClaim::ShortcutsOnly: // decided press by press (`Scene::shortcut_press`)
		return false;
	case GridPadClaim::AllButAudition:
		return x != audition || root == nullptr || !root->takes_audition_column();
	case GridPadClaim::AllButClipAudition:
		return x != audition;
	case GridPadClaim::AuditionOnly:
		return x == audition;
	}
	return true;
}

bool Shell::take_arriving_pad(uint8_t x, uint8_t y, uint8_t velocity, uint32_t now_ms) {
	const bool on = velocity != 0;
	// A press that went live to the root ends there, whatever is over the root now.
	if (!on && release_live_pad(x, y, now_ms)) {
		tell_root_may_have_moved();
		return true;
	}
	if (on && live_pad_open(x, y, true)) {
		(void)route_live_pad(x, y, velocity, now_ms);
		return true;
	}
	Scene* const root = stack_.root();
	Scene& top = stack_.input_top();
	if (&top == root || !stack_.has_input_scene_above_root()) {
		return false;
	}
	// A scene over the root: the pad is decided as it arrives, as what the scene reads to decide it (SHIFT, a held
	// audition) can change before the tick.
	const UiEvent pad{.kind = UiEvent::Kind::Pad, .x = x, .y = y, .velocity = velocity, .on = on};
	// The release of a press fed to the scene is the scene's too, whatever its claim says now.
	const bool release_of_fed = !on && fed_pads_.test(x, y);
	ShortcutPress shortcut = ShortcutPress::Pass;
	if (!release_of_fed && top.grid_pad_claim() == GridPadClaim::ShortcutsOnly) {
		shortcut = top.shortcut_press(pad, root);
	}
	if (shortcut == ShortcutPress::Swallow || shortcut == ShortcutPress::Taken) {
		if (shortcut == ShortcutPress::Taken) {
			tell_root_may_have_moved();
		}
		return true;
	}
	if (release_of_fed || shortcut != ShortcutPress::Pass || claims_pad(top, x)) {
		fed_pads_.set(x, y, on);
		ensure_tick_window(now_ms);
		lowering_.on_host_pad(x, y, velocity, shortcut == ShortcutPress::FeedWithoutShift, now_ms);
		return true;
	}
	// A pad the scene leaves: the root's audition column, the view beneath as it is, or wherever the stack hands it.
	const GridPadClaim claim = top.grid_pad_claim();
	if (claim == GridPadClaim::AllButClipAudition || claim == GridPadClaim::AuditionOnly) {
		if (root != nullptr && root->is_root()
		    && (claim == GridPadClaim::AuditionOnly || root->takes_audition_column())) {
			(void)deliver(*root, pad, now_ms, true);
		}
		tell_root_may_have_moved();
		return true;
	}
	(void)route_handed(pad, now_ms);
	tell_root_may_have_moved();
	return true;
}

void Shell::tell_root_may_have_moved() {
	if (host_forwards_ != nullptr) {
		host_forwards_->root_may_have_moved();
	}
}

void Shell::on_host_pad(uint8_t x, uint8_t y, uint8_t velocity, bool shortcut_without_shift, uint32_t now_ms) {
	ensure_tick_window(now_ms);
	screensaver_.note_activity(now_ms); // as `on_board_event`
	lowering_.on_host_pad(x, y, velocity, shortcut_without_shift, now_ms);
}

void Shell::on_encoder_edges(uint8_t index, int8_t edges, uint32_t now_ms, uint64_t time_us) {
	ensure_tick_window(now_ms);
	screensaver_.note_activity(now_ms);
	lowering_.on_encoder_edges(index, edges, now_ms, time_us);
}

bool Shell::route_midi(const UiEvent& event, uint32_t now_ms) {
	// No `ensure_tick_window` and no `note_activity`, and both omissions are decisions.
	//
	// The window: this event is not lowered and never enters `InputLowering`'s queue, so there is
	// nothing for `begin_tick`/`end_tick` to assemble on its behalf. Opening one here would reset
	// the tick-scoped detent sums and press edges of a window the board feeds have already opened
	// -- `ensure_tick_window` is idempotent per tick, but the first MIDI message of a tick would be
	// the one that opened it, and a board event arriving afterwards would then share it. Harmless
	// today and pointless always: nothing this routes reads tick-scoped state.
	//
	// The screensaver: legacy does not wake it for MIDI either. Main's callers of `Screensaver::noteActivity()` are the
	// board's presses (`readButtonsAndPadsMeasuring`, `origin/main:src/deluge/deluge.cpp`) and turns
	// (`interpretEncoders`), and none of `PlaybackHandler`'s MIDI dispatchers is one. A MIDI message is not a user
	// touching the box.
	return router_.route(event, make_context(now_ms));
}

bool Shell::route_lowered_turn(widgets::core::EncoderRole role, int8_t offset, uint32_t now_ms) {
	// A user touched the box, as the board feeds note.
	screensaver_.note_activity(now_ms);
	UiEvent e{UiEvent::Kind::Encoder};
	e.encoder = role;
	e.delta = offset;
	e.lowered = true;
	return router_.route(e, make_context(now_ms));
}

bool Shell::route_tempo_turn(int8_t offset, uint32_t now_ms) {
	if (!stack_.has_input_scene_above_root()) {
		return route_lowered_turn(widgets::core::EncoderRole::Tempo, offset, now_ms);
	}
	screensaver_.note_activity(now_ms);
	const UiEvent e{
	    .kind = UiEvent::Kind::Encoder, .encoder = widgets::core::EncoderRole::Tempo, .delta = offset, .lowered = true};
	return router_.route_to_global_controls(e, make_context(now_ms));
}

bool Shell::route_to_root(const UiEvent& event, uint32_t now_ms) {
	Scene* const root = stack_.root();
	if (root == nullptr || !root->is_root()) {
		return false;
	}
	return route_to(*root, event, now_ms);
}

std::optional<bool> Shell::route_handed(const UiEvent& event, uint32_t now_ms) {
	Scene* const bottom = stack_.root();
	Scene* const root = bottom != nullptr && bottom->is_root() ? bottom : nullptr;
	const auto& scenes = stack_.scenes();
	for (size_t i = scenes.size(); i-- > 0;) {
		if (scenes[i] == root) {
			break;
		}
		if (Scene* const taker = scenes[i]->hand_on(event, root); taker != nullptr) {
			return deliver(*taker, event, now_ms, true);
		}
	}
	return std::nullopt;
}

bool Shell::route_to(Scene& scene, const UiEvent& event, uint32_t now_ms) {
	return deliver(scene, event, now_ms, false);
}

bool Shell::deliver(Scene& scene, const UiEvent& event, uint32_t now_ms, bool handed) {
	screensaver_.note_activity(now_ms);
	// The root reads what is held as the hardware has it, though the UI over it saw these first
	if (event.kind == UiEvent::Kind::Button) {
		lowering_.note_routed_button(event.button, event.on, now_ms);
	}
	else if (event.kind == UiEvent::Kind::Pad) {
		lowering_.note_live_pad(event.x, event.y, event.velocity);
	}
	const UiContext ctx = make_context(now_ms);
	const Result r = handed ? scene.handle_handed(event, ctx) : scene.handle(event, ctx);
	router_.apply(r);
	if (r.handled) {
		return true;
	}
	// A root view's own button handler ends in `View::buttonAction`'s arms, which a handed-down button reaches too.
	return event.kind == UiEvent::Kind::Button && router_.offer_view_arms(event, ctx);
}

bool Shell::live_pad_open(uint8_t x, uint8_t y, bool on) {
	if (live_root_generation_ != stack_.root_generation()) {
		// The root the live presses went to has gone, and their notes with it: the new root's pads start unmarked.
		live_pads_ = widgets::core::PadMask{};
		live_root_generation_ = stack_.root_generation();
	}
	if (!on) {
		return live_pads_.test(x, y);
	}
	Scene* const root = stack_.root();
	return root != nullptr && root->is_root() && &stack_.input_top() == root && root->claims_live_pad(x, y)
	       && !tick_open_ && !lowering_.sd_busy() && !lowering_.input_locked();
}

bool Shell::route_live_pad(uint8_t x, uint8_t y, uint8_t velocity, uint32_t now_ms) {
	const bool down = velocity != 0;
	live_pads_.set(x, y, down);
	live_root_generation_ = stack_.root_generation();
	lowering_.note_live_pad(x, y, velocity);
	Scene* const root = stack_.root();
	if (root == nullptr) {
		return false;
	}
	UiEvent e{UiEvent::Kind::Pad};
	e.x = x;
	e.y = y;
	e.velocity = velocity;
	e.on = down;
	screensaver_.note_activity(now_ms);
	// Through the root's own claims first when the shell reads the board (`Scene::handle_routed`).
	const Result r = root->handle_routed(e, make_context(now_ms));
	router_.apply(r);
	return r.handled;
}

bool Shell::release_live_pad(uint8_t x, uint8_t y, uint32_t now_ms) {
	if (!live_pad_open(x, y, false)) {
		return false;
	}
	(void)route_live_pad(x, y, 0, now_ms);
	return true;
}

void Shell::set_sd_busy(bool busy) {
	// Releasing the lock replays the whole deferred queue through the ordinary lowering path
	// (`InputLowering::set_sd_busy`), which writes the tick-scoped state -- the detent sums, the pad
	// events, the press edges and `had_input_this_tick`. Those are exactly what `begin_tick`
	// clears, so a replay into a *closed* window would be thrown away by the next `pump_input`
	// before anything could route it: every deferred edge lost, which is the one thing the deferral
	// queue exists to prevent. Opening the window first makes the replay a feed like any other.
	//
	// `last_ms_` is the clock to open at: `begin_tick`'s stamp is provisional (`end_tick(now_ms)`
	// overwrites it with the tick's own), and each replayed event carries the clock it originally
	// arrived at, so nothing downstream reads this value.
	host_sd_busy_ = busy;
	ensure_tick_window(last_ms_);
	lowering_.set_sd_busy(busy
	                      || std::ranges::any_of(stack_.scenes(), [](const Scene* s) { return s->defers_input(); }));
}

void Shell::sync_sd_busy(bool may_release) {
	const bool want =
	    host_sd_busy_ || std::ranges::any_of(stack_.scenes(), [](const Scene* s) { return s->defers_input(); });
	if (want == lowering_.sd_busy() || (!want && !may_release)) {
		return;
	}
	ensure_tick_window(last_ms_);
	lowering_.set_sd_busy(want);
}

// -- The tick ---------------------------------------------------------------------------------

void Shell::tick(uint32_t now_ms) {
	// A shell first ticked at a non-zero clock has no previous tick to measure from; handing every
	// scene `now_ms` as its first `dt` would fast-forward every animation by the boot time.
	if (!ticked_) {
		last_ms_ = now_ms;
		ticked_ = true;
	}
	const uint32_t dt = now_ms - last_ms_;
	// 1. Model facts -> the gates and every stacked scene.
	apply_dirty(base::notify::dirty().drain(base::notify::DirtyConsumer::Shell));
	// 2. Presentation requests -> the overlay scenes, while this shell owns the queue.
	if (owns_notices_) {
		drain_outcomes();
		notices_.drain(base::notify::notices(), now_ms);
	}
	// 3. Lower, route and apply, in arrival order. A widget-owned shape the input-frontmost scene's
	// widgets own stays in the snapshot for step 5's render instead. A scene that stopped waiting on the card since
	// the last tick lets the input held for it go first, so it is routed here with the rest.
	sync_sd_busy(/*may_release=*/true);
	pump_input(now_ms);
	leave_on_held_back(now_ms);
	// The notices the input just raised, shown in the tick that routed it, as legacy's display showed them at once; a
	// scene's `Popup` action, applied below, came after them.
	if (owns_notices_) {
		drain_outcomes();
		notices_.drain(base::notify::notices(), now_ms);
	}
	// A `Action::Kind::Popup` applied anywhere above leaves its string id on the router; the
	// router has no l10n and `Notices` takes text, so the shell is the one place both are in
	// scope. Read and cleared together, per `Router::clear_pending_popup`.
	if (router_.pending_popup_string() != 0) {
		// `scratch` outlives `text`, which points into it when the profile has no `text` hook and
		// the id is spelled as digits instead (`BoardProfile::text_or_digits`); `show_popup` copies
		// before either goes out of scope.
		TextScratch scratch;
		const std::string_view text = profile_.text_or_digits(router_.pending_popup_string(), scratch);
		const bool popup_up =
		    std::ranges::any_of(stack_.scenes(), [](const Scene* scene) { return scene->kind() == SceneKind::Popup; });
		if (!router_.pending_popup_if_free() || !popup_up) {
			notices_.show_popup(text, router_.pending_popup_type(), now_ms);
		}
		router_.clear_pending_popup();
	}
	// A popup re-targeted in place changed its text and no stack: repaint the panels it draws on.
	if (notices_.take_popup_retargeted()) {
		for (OledSurface& s : surfaces_.oled()) {
			s.gate.request_repaint();
		}
	}
	// 4. Time.
	tick_stack(now_ms, dt);
	// A stack that moved may have changed what is greyed and what is drawn over what, and
	// `changed_since_last_query` is deliberately conservative, so re-query and invalidate together.
	if (stack_.changed_since_last_query()) {
		greyout_ = stack_.topmost_greyout();
		for (OledSurface& s : surfaces_.oled()) {
			s.gate.request_repaint();
		}
		surfaces_.grid().gate.request_repaint();
		lowering_.widgets_gate().request_repaint();
	}
	else if (const widgets::grid::GreyoutMask now = stack_.topmost_greyout();
	         now.cols != greyout_.cols || now.rows != greyout_.rows) {
		// A scene whose mask follows its own state (the sample browser's, as its pads change) changes the greyout
		// with no stack change.
		greyout_ = now;
		surfaces_.grid().gate.request_repaint();
	}
	rendered_this_tick_.clear();
	// `model_dirty` is deliberately `false` at all three `needs_frame` sites below. The gate's
	// third argument fires *every* gate, which would make step 1's careful attribution dead
	// weight: `apply_dirty` has already called `request_repaint()` on exactly the gates this
	// tick's facts name, and on every gate for a fact that names none. Passing `dirty.any()` as
	// well -- the coarse alternative, which ignores that finer channel -- would
	// repaint the OLED for a note-row change and the grid for an OLED one.
	//
	// The widgets' gate is shell-wide and `needs_frame` *consumes* the request, so it is evaluated
	// exactly once and the answer OR'd into every surface's own decision -- asking it per surface
	// would give the request to whichever surface happened to be checked first.
	const bool widgets_want_frame = lowering_.ctx().gate.needs_frame(now_ms, had_input_, false);
	lowering_.select_on_release(stack_.input_top().select_acts_on_release(),
	                            stack_.input_top().select_release_blocked());
	// 5. OLED.
	for (OledSurface& s : surfaces_.oled()) {
		if (s.gate.needs_frame(now_ms, had_input_, false) || widgets_want_frame || router_.repaint_requested(s.role)) {
			// Only a surface that actually drew has anything to push: `render_oled` refuses a
			// surface with no style, and blitting its untouched canvas would push a blank frame.
			if (render_oled(s)) {
				s.blit_pending = true;
			}
		}
	}
	// 6. Grid.
	GridSurface& g = surfaces_.grid();
	// `router_.grid_repaint_requested()` is the grid's half of `Action::Kind::RepaintAll`, and it
	// belongs here for the same reason `repaint_requested(s.role)` belongs one step up: a scene that
	// changed what the pads show from `handle()` or `after_render()` has no other way to say so.
	// Its own gate is not one -- `render_grid` is what arms that.
	if (g.gate.needs_frame(now_ms, had_input_, false) || widgets_want_frame || router_.grid_repaint_requested()) {
		render_grid(now_ms);
		g.dirty = true;
	}
	// Every render decision that could read a router repaint request has now been made, so the
	// requests those decisions consumed are cleared *here* rather than at the bottom of the tick.
	// Steps 7 and 8 below both run `router_.apply()`, and a `Repaint`/`RepaintAll` either of them
	// produces must survive to be acted on -- clearing after them set and wiped it inside one tick
	// with no reader in between. See the "Repaint requests" invariant on `Shell` (`shell.h`).
	router_.clear_repaint_requests();
	audit_ownership();
	// 7. Navigation derived from what this tick's render observed.
	//
	// Applied as we go rather than collected first: the tick order gives every rendered scene
	// exactly one `after_render()` call, so an early scene whose `Result` pops the stack still
	// leaves the later calls to run -- deliberately, on scenes that may no longer be stacked. A
	// scene's `after_render` is about the frame it just drew, which happened either way.
	for (Scene* scene : rendered_this_tick_) {
		router_.apply(scene->after_render());
	}
	// A repaint requested by step 7 is for the *next* tick -- this tick's frames are already
	// built. Arming the surface's own gate at a zero-millisecond deadline is what makes that next
	// tick happen at all: `compute_next_wake` reads gate deadlines, so `next_wake()` reports
	// `now_ms` and a scheduler that would otherwise sleep until the next input wakes immediately
	// instead. (A bare `request_repaint()` would fire the gate but arm no deadline, so the frame
	// would wait for an unrelated wake.) The router's own flags are deliberately left standing too:
	// the next tick's step-5 loop reads them before clearing them above.
	for (OledSurface& s : surfaces_.oled()) {
		if (router_.repaint_requested(s.role)) {
			s.gate.request_repaint_after(0, now_ms);
		}
	}
	// And the grid, for the identical reason. Not folded into the loop above because the grid has
	// no `SurfaceRole` to look up (`SurfaceRole` in `ui/shell/profile.h`) -- `RepaintAll` is the only action that
	// reaches it, through `grid_repaint_requested()`. Without this line the flag is read by the
	// next tick's step 6 but nothing makes that tick happen any sooner: today `RepaintAll` always
	// sets the OLED flags as well, so the loop above arms a wake and the grid comes along with it,
	// which is exactly the kind of accident a profile with no OLED surfaces would end.
	if (router_.grid_repaint_requested()) {
		surfaces_.grid().gate.request_repaint_after(0, now_ms);
	}
	// 8b. A scene timer is a repaint request, not merely a wake.
	//
	// `Scene::next_timer` feeds `compute_next_wake` and, through this fold, the repaint gate too, so a
	// scene whose blink must move does not arm the gate itself from inside `render_*`. Folding the
	// two together here makes the *default* correct: overriding `next_timer()` is enough, and `Scene::timer_repaints()`
	// is the explicit, per-scene declaration of which surfaces (if any) that deadline actually has a visible
	// consequence on.
	//
	// Same shape as the router arming just above -- `request_repaint_after`, not `request_repaint`:
	// the deadline is what `compute_next_wake` reads, so this both fires the gate when the moment
	// comes and tells a sleeping scheduler when that is.
	//
	// **Per surface KIND, not a guess at which surface this tick happened to paint.** A `Scene`
	// declares no per-tick surface set: `render_oled` is called for it on every OLED surface in the
	// pass and `render_grid` on the grid, so narrowing the arm to whatever the scene painted *this*
	// tick would be exactly wrong -- the tick a timer exists to rescue is the quiet one where the
	// scene painted nothing, and a scene that armed nothing could never paint again.
	// `timer_repaints()` is a static claim instead ("my timer matters to the grid", "to the OLED
	// panels", or both), not a per-tick one.
	//
	// **Why the OLED half is not free to over-arm the way the grid half is.** The grid's own `Shell::flush` diffs
	// against `last_sent` and blits nothing when a repaint changed no pixel, so arming it needlessly costs a repaint,
	// not a blit. The OLED panels have no such diff -- `flush` blits an OLED surface unconditionally once it has
	// rendered -- so arming them from a timer that never touches OLED content (`MenuScene`'s shortcut/source pad blink
	// cadence, purely a grid concern) turned into both panels blitting unconditionally at that
	// cadence, forever, with no pixel ever changing. `Scene::timer_repaints()`'s doc has the full
	// account; `MenuScene::timer_repaints()` is the fix.
	//
	// **And only from where the scene can actually paint.** A claim is a
	// claim about surfaces, not about visibility, and the render functions draw from a base up:
	// `render_grid` from `grid_base()`, `render_oled` from `oled_lowest(role)`, per role. A scene
	// below that base is covered, so arming its gate buys a repaint it can never appear in --
	// which on the OLED is a blit, since that flush has no diff. Two live cases, both regressions
	// the fold itself introduced: a covered `MenuScene` with source pads on its focused node
	// (exactly the node that opens Browser/Marker/Recorder) would keep the grid gate at 20 ms for the
	// whole life of the scene above it (an arm made inside `MenuScene::render_grid` simply stops
	// being called when covered; the fold has to match); and `RecorderScene`, whose own opaque clipping `PopupScene`
	// covers it on the OLED, would arm every OLED gate every 10 ms for the popup's lifetime -- a 100 Hz
	// two-panel blit with no pixel changing. The per-surface mask cannot see either one: the surface
	// is the right surface, the scene is just not the drawn one.
	//
	// `Shell::timer_arms_a_gate` is the same question asked as one bool, and `compute_next_wake`
	// asks it -- a scene that armed nothing here has no gate deadline standing in for its timer.
	//
	// A frame-driven scene's wait is the time to the next frame boundary when that is sooner than its
	// own timer (`scene_wait`), so the frame clock moves first.
	advance_frame_clock(now_ms);
	const std::span<Scene* const> timer_scenes = stack_.scenes();
	for (size_t k = 0; k < timer_scenes.size(); k++) {
		Scene* const scene = timer_scenes[k];
		const Scene::RepaintSurfaces surfaces = scene->timer_repaints();
		if (!surfaces.any()) {
			continue;
		}
		const std::optional<uint32_t> in = scene_wait(*scene, now_ms);
		if (!in.has_value()) {
			continue;
		}
		if (surfaces.oled) {
			for (OledSurface& s : surfaces_.oled()) {
				if (oled_paintable(s, k)) {
					s.gate.request_repaint_after(*in, now_ms);
				}
			}
		}
		if (surfaces.grid && grid_paintable(k)) {
			surfaces_.grid().gate.request_repaint_after(*in, now_ms);
		}
	}
	// 8c. And the same fold for the SERVICES.
	//
	// A service draws nothing, so what its timer arms is the repaint of whichever scene reads the
	// state that timer advances. `MidiLearn`'s flash is the case that needed it: legacy's
	// `View::midiLearnFlash` toggles `midiLearnFlashOn` and then asks the ROOT UI to repaint
	// (`origin/main:src/deluge/gui/views/view.cpp`, `getRootUI()->midiLearnFlash()`), and every reader of that bit
	// in the tree is a pad renderer. Without this loop the phase advanced on the wake
	// `compute_next_wake` already granted and nothing ever repainted with it.
	//
	// No `oled_paintable`/`grid_paintable` narrowing: those answer "is this scene at or above the
	// surface's base", and a service has no stack index. See `Service::timer_repaints`, whose
	// default is `{false, false}` precisely so this loop changes nothing for the services that
	// existed before it.
	for (Service* service : service_list_) {
		const Scene::RepaintSurfaces surfaces = service->timer_repaints();
		if (!surfaces.any()) {
			continue;
		}
		const std::optional<uint32_t> in = service->next_timer();
		if (!in.has_value()) {
			continue;
		}
		if (surfaces.oled) {
			for (OledSurface& s : surfaces_.oled()) {
				s.gate.request_repaint_after(*in, now_ms);
			}
		}
		if (surfaces.grid) {
			surfaces_.grid().gate.request_repaint_after(*in, now_ms);
		}
	}
	// 8d. Facts this tick raised after step 1 -- in `handle()`, `tick()` or `after_render()` -- reach
	// the scenes now, and the frames they name are owed to the next tick, at a deadline of now so
	// `next_wake()` says so.
	apply_dirty(base::notify::dirty().drain(base::notify::DirtyConsumer::Shell), now_ms);
	// 9. LEDs, every tick.
	derive_leds(now_ms);
	flush(now_ms);
	next_wake_ = compute_next_wake(now_ms);
	last_ms_ = now_ms;
	up_at_last_tick_.clear();
	for (Scene* scene : stack_.scenes()) {
		(void)up_at_last_tick_.try_push_back(scene);
	}
	// A scene that started waiting on the card this tick holds what arrives before the next one.
	sync_sd_busy(/*may_release=*/false);
	// The lowering's tick window closes here and not before: the render's claims and the press
	// edges belong to this tick until the *next* `begin_tick()` clears them.
	tick_open_ = false;
}

void Shell::apply_dirty(const base::notify::DirtySet& dirty, std::optional<uint32_t> owed_at) {
	if (!dirty.any()) {
		return;
	}
	const auto request = [&](widgets::core::RepaintGate& gate) {
		if (owed_at.has_value()) {
			gate.request_repaint_after(0, *owed_at);
		}
		else {
			gate.request_repaint();
		}
	};
	for (Service* service : service_list_) {
		service->on_model_changed(dirty);
	}
	for (Scene* scene : stack_.scenes()) {
		scene->on_model_changed(dirty);
	}
	// A bare `SongSwapped` (no preceding `song_loading(true)`/`(false)` bracket) only re-queries
	// the root -- the song-swap protocol's narrower form. Run after the `on_model_changed` loop
	// above, never inside it: `replace_root` tears down and rebuilds the stack `scenes()` is a
	// view over, and `SceneStack` is explicitly not reentrant from within a lifecycle hook. With
	// no hooks set this is a no-op, per this method's own doc.
	if (dirty.has(Dirty::SongSwapped) && song_hooks_.root_for_song != nullptr) {
		(void)stack_.replace_root(song_hooks_.root_for_song(song_hooks_.ctx));
	}
	const bool untargeted = has_untargeted_fact(dirty);
	if (dirty.has(Dirty::Oled) || untargeted) {
		for (OledSurface& s : surfaces_.oled()) {
			request(s.gate);
		}
	}
	if (dirty.has(Dirty::GridMain) || dirty.has(Dirty::GridSidebar) || dirty.has(Dirty::ClipContent)
	    || dirty.has(Dirty::NoteRows) || dirty.has(Dirty::TickSquares) || dirty.has(Dirty::FavouritesBank)
	    || untargeted) {
		request(surfaces_.grid().gate);
	}
}

UiContext Shell::make_context(uint32_t now_ms) const {
	return UiContext{
	    .held = lowering_.held(),
	    .held_pads = lowering_.held_pads(),
	    .shift = lowering_.shift(),
	    .sticky = lowering_.sticky(),
	    .now_ms = now_ms,
	    .profile = profile_,
	    .lowering = &lowering_,
	    .acceleration_clock_ms = lowering_.acceleration_clock_ms(),
	    .reads_board = reads_board_,
	};
}

void Shell::pump_input(uint32_t now_ms) {
	// A tick with no input at all still has to open and close a window, so that `begin_tick`'s
	// per-tick reset runs and `end_tick` assembles a snapshot for this tick's frames to read.
	ensure_tick_window(now_ms);
	lowering_.end_tick(now_ms);
	pad_readers_.clear();
	stacked_at_pads_.clear();
	pads_arrived_ = false;
	owned_ = {};
	routed_ = {};
	decider_ = nullptr;
	deciders_differ_ = false;
	widgets::core::InputClaims owned_presses{};
	UiEvent event{UiEvent::Kind::AllReleased};
	while (lowering_.next(event)) {
		// A scene that waits on the card holds input until it stops: what this tick lowered after the event that set
		// it waiting is routed on the tick after, as what arrives while it waits is (`sync_sd_busy`).
		if (std::ranges::any_of(stack_.scenes(), [](const Scene* s) { return s->defers_input(); })) {
			lowering_.defer_rest(event);
			break;
		}
		// Asked per event: an earlier event this tick may have pushed the scene that takes this one.
		const bool widget = is_widget_owned_shape(event) && lowering_.last_in_snapshot();
		Scene& top = stack_.input_top();
		const bool owned = widget && top.owns(event);
		// What the render owns takes effect when it draws, so once it owns something an event that would act now, or
		// a second press of an edge it already owns, waits for the next tick: it must find what came before it applied,
		// as legacy's serial dispatch does.
		const bool press =
		    event.on && (event.kind == UiEvent::Kind::Button || event.kind == UiEvent::Kind::EncoderButton);
		if (owned_.any() && (!owned || (press && claim_covers(owned_presses, event)))) {
			lowering_.defer_rest(event);
			break;
		}
		// The pads go to whoever could read them when they arrived: a press that closes the scene over
		// a keyboard is not typed into it as well, as legacy's `ContextMenu::padAction` consumes it.
		if (event.kind == UiEvent::Kind::Pad && !pads_arrived_) {
			const std::span<Scene* const> scenes = stack_.scenes();
			for (size_t k = 0; k < scenes.size(); k++) {
				(void)stacked_at_pads_.try_push_back(scenes[k]);
				if (!covered(k)) {
					(void)pad_readers_.try_push_back(scenes[k]);
				}
			}
			pads_arrived_ = true;
		}
		// Reading the board, the shell runs legacy's pre-arms itself, ahead of every UI, and at once, as legacy's
		// display took them: a popup the event's own arm then shows stays up.
		if (reads_board_ && router_.pre_arm(event, make_context(now_ms)).cancel_popup) {
			notices_.cancel_popup();
		}
		// An event a scene stacked over the root hands on goes to the scene it names, and then the host's own arms
		// (`HostForwards`), as a host feeding the shell from legacy UIs took them before feeding the rest. Pads were
		// decided as they arrived (`take_arriving_pad`).
		if (reads_board_ && event.kind != UiEvent::Kind::Pad && stack_.has_input_scene_above_root()) {
			HostForwards::Taken taken =
			    route_handed(event, now_ms).has_value() ? HostForwards::Taken::Yes : HostForwards::Taken::No;
			if (taken == HostForwards::Taken::No && host_forwards_ != nullptr) {
				taken = host_forwards_->take(event, now_ms);
			}
			if (taken == HostForwards::Taken::TailOnly) {
				(void)router_.route_to_global_controls(event, make_context(now_ms));
			}
			else if (taken == HostForwards::Taken::SceneOnly) {
				router_.apply(stack_.input_top().handle_routed(event, make_context(now_ms)));
			}
			if (taken != HostForwards::Taken::No) {
				if (widget) {
					lowering_.withdraw(event);
				}
				continue;
			}
		}
		if (widget) {
			deciders_differ_ = deciders_differ_ || (decider_ != nullptr && decider_ != &top);
			decider_ = &top;
			if (owned) {
				add_claim(owned_, event);
				if (press) {
					add_claim(owned_presses, event);
				}
				continue;
			}
			lowering_.withdraw(event);
			add_claim(routed_, event);
		}
		router_.route(event, make_context(now_ms));
	}
	had_input_ = lowering_.had_input_this_tick();
}

void Shell::tick_stack(uint32_t now_ms, uint32_t dt_ms) {
	const std::span<Scene* const> scenes = stack_.scenes();
	// A scene pushed since the last tick ended -- by a host between ticks, a notice or this tick's
	// input -- was not up for the time `dt_ms` covers, so its clock starts here, as a legacy UI's
	// timer starts when it opens.
	for (size_t k = scenes.size(); k-- > 0;) {
		const bool pushed_since = std::ranges::find(up_at_last_tick_, scenes[k]) == up_at_last_tick_.end();
		scenes[k]->tick_at(now_ms, pushed_since ? 0 : dt_ms);
		// A scene that covers the grid completely is the only thing anyone can see, so nothing
		// beneath it needs its clock advanced -- legacy's `PadLEDs::renderingLock` era kept every
		// UI running underneath and paid for it in wasted work.
		if (scenes[k]->occludes_grid()) {
			break;
		}
	}
	for (Service* service : service_list_) {
		service->tick(now_ms, dt_ms);
	}
}

// -- Rendering --------------------------------------------------------------------------------

void Shell::append_rendered(Scene* scene) {
	for (Scene* already : rendered_this_tick_) {
		if (already == scene) {
			return;
		}
	}
	(void)rendered_this_tick_.try_push_back(scene);
}

size_t Shell::oled_lowest(SurfaceRole role) const {
	const std::span<Scene* const> scenes = stack_.scenes();
	if (scenes.empty()) {
		return 0;
	}
	// The port of `OLED::sendMainImage`'s if-chain (`hid/display/oled.cpp`), which asked the
	// same question with two hard-coded layers (console over main, popup over that) and a
	// `copyBackgroundAroundForeground` blit per layer; here it is a property each scene declares.
	size_t lowest = scenes.size() - 1;
	while (lowest > 0 && scenes[lowest]->oled_transparent(role)) {
		lowest--;
	}
	return lowest;
}

bool Shell::grid_paintable(size_t index) {
	// `render_grid` gives up before it walks the stack at all on a profile whose grid surface has
	// no storage, so on such a profile *no* scene paints the grid, at any index. That is the same
	// shape as an OLED claim on a profile with no OLED panels, which `oled_paintable`'s callers get
	// for free by having nothing to iterate -- but the grid is a single surface reached directly,
	// so it needs saying: without this the predicate would return true for a gate no render could
	// ever service.
	return surfaces_.grid().grid_storage.has_value() && index >= grid_base();
}

bool Shell::oled_paintable(const OledSurface& s, size_t index) {
	// `render_oled` refuses a surface with no `Style` before it draws anything ("such a surface must
	// not be rendered"), so it is not a surface any scene can paint either.
	return s.style != nullptr && index >= oled_lowest(s.role);
}

bool Shell::timer_arms_a_gate(size_t index, Scene::RepaintSurfaces surfaces) {
	if (surfaces.grid && grid_paintable(index)) {
		return true;
	}
	if (surfaces.oled) {
		for (OledSurface& s : surfaces_.oled()) {
			if (oled_paintable(s, index)) {
				return true;
			}
		}
	}
	return false;
}

size_t Shell::grid_base() const {
	const std::span<Scene* const> scenes = stack_.scenes();
	for (size_t k = scenes.size(); k-- > 0;) {
		if (!scenes[k]->is_grid_overlay()) {
			return k;
		}
	}
	return 0;
}

bool Shell::render_oled(OledSurface& s) {
	// A surface with no style cannot be drawn (`surfaces.h`: "such a surface must not be
	// rendered"), and a board profile that leaves one null is a profile bug, not a frame to guess
	// the metrics for.
	if (s.style == nullptr) {
		return false;
	}
	s.canvas.clear();
	const std::span<Scene* const> scenes = stack_.scenes();
	if (scenes.empty()) {
		return true;
	}
	// The lowest scene that has to be drawn -- the same walk step 8b's arming reads, so there is one
	// copy of it (`Shell::oled_lowest`).
	const size_t lowest = oled_lowest(s.role);
	Scene* const focus = &stack_.input_top();
	// The scene that takes the input is drawn even under an opaque passive layer (a popup, the
	// screensaver), because its render is where its widgets read that input; the layer then draws
	// on a cleared panel, so what shows is unchanged.
	size_t first = lowest;
	for (size_t k = 0; k < lowest; k++) {
		if (scenes[k] == focus) {
			first = k;
		}
	}
	bool saved_beneath = false;
	for (size_t k = first; k < scenes.size(); k++) {
		if (k > first && k < lowest) {
			continue; // hidden, and not the scene that takes the input
		}
		if (is_notice_scene(scenes[k]->kind())) {
			if (!saved_beneath) {
				save_beneath_notices(s);
				saved_beneath = true;
			}
			if (!draws_notice_popups_ || (!draws_notification_ && scenes[k]->kind() == SceneKind::Notification)) {
				continue;
			}
		}
		else if (!draws_notice_popups_ && scenes[k]->in_popup_slot()) {
			continue; // an application's popup-slot scene (the knob value popup), drawn as the notices are
		}
		if (k == lowest && k != first) {
			s.canvas.clear();
		}
		// Exactly one scene per pass owns the tick's input, and it is the same one the router hands
		// events to: the input-frontmost scene (`Scene::input_transparent`). Everything else in the
		// pass -- beneath it, or a passive layer above it -- draws with `InputMask::none()`, so its
		// widgets still paint but read 0/false and claim nothing (`ui/widgets/oled/frame.h`, `root_frame`'s
		// `mask` note). Keying this on the *topmost* scene instead would let a console line or the
		// working animation, which route nothing, deafen the view they are drawn over.
		const widgets::core::InputMask mask =
		    scenes[k] == focus ? widgets::core::InputMask::all() : widgets::core::InputMask::none();
		ui::widgets::oled::OledFrame frame =
		    ui::widgets::oled::root_frame(s.canvas, *s.style, lowering_.ctx(), mask, covered(k));
		scenes[k]->render_oled(s.role, frame);
		append_rendered(scenes[k]);
	}
	if (!saved_beneath) {
		save_beneath_notices(s);
	}
	return true;
}

void Shell::save_beneath_notices(const OledSurface& s) {
	if (s.role != SurfaceRole::Main) {
		return;
	}
	const std::span<const uint8_t> canvas = s.canvas.bytes();
	std::copy_n(canvas.begin(), std::min(canvas.size(), oled_beneath_notices_.size()), oled_beneath_notices_.begin());
}

void Shell::render_notice_layer(OledSurface& s, uint32_t now_ms) {
	const std::span<uint8_t> canvas = s.canvas.bytes();
	std::copy_n(oled_beneath_notices_.begin(), std::min(canvas.size(), oled_beneath_notices_.size()), canvas.begin());
	// A context of its own, holding no input and the clock: the lowering's, and the input it holds for the next full
	// tick, stay as they are.
	widgets::core::InputSnapshot input{};
	input.now_ms = now_ms;
	widgets::core::RepaintGate gate;
	widgets::core::FrameContext ctx{.input = input, .gate = gate};
	ctx.begin_tick(now_ms);
	std::optional<uint32_t> due;
	for (Scene* scene : stack_.scenes()) {
		if (!is_notice_scene(scene->kind())) {
			continue;
		}
		ui::widgets::oled::OledFrame frame =
		    ui::widgets::oled::root_frame(s.canvas, *s.style, ctx, widgets::core::InputMask::none(), /*covered=*/true);
		scene->render_oled(s.role, frame);
		if (const std::optional<uint32_t> in = scene->next_timer(); in.has_value()) {
			due = due.has_value() ? std::min(*due, *in) : *in;
		}
	}
	notice_layer_due_ms_.reset();
	if (due.has_value()) {
		notice_layer_due_ms_ = now_ms + *due;
	}
}

bool Shell::tick_notices(uint32_t now_ms) {
	OledSurface* main = nullptr;
	for (OledSurface& s : surfaces_.oled()) {
		if (s.role == SurfaceRole::Main && s.style != nullptr) {
			main = &s;
		}
	}
	// What the layer shows, to tell a change by: the stack's own change flag is the full tick's to read.
	const auto layer = [this] {
		std::array<const Scene*, 8> shown{};
		size_t n = 0;
		for (const Scene* scene : stack_.scenes()) {
			if (is_notice_scene(scene->kind()) && n < shown.size()) {
				shown[n++] = scene;
			}
		}
		return shown;
	};
	const auto before = layer();
	drain_outcomes();
	notices_.drain(base::notify::notices(), now_ms);
	notices_.tick(now_ms, 0);
	// Counted, not taken: the full tick repaints for it too.
	const bool retargeted =
	    std::exchange(notice_layer_retargets_, notices_.popup_retargets()) != notices_.popup_retargets();
	const bool timer_due =
	    notice_layer_due_ms_.has_value() && static_cast<int32_t>(now_ms - *notice_layer_due_ms_) >= 0;
	if (main == nullptr || !(layer() != before || retargeted || timer_due)) {
		return false;
	}
	render_notice_layer(*main, now_ms);
	// The next full tick redraws everything over the stack as it then stands.
	main->gate.request_repaint();
	return true;
}

bool Shell::covered(size_t k) {
	// Only the scene that takes the input, and a scene beneath it every scene up to it passes pads
	// to, read the pads and the levels; the passive layers above it take no input at all.
	const std::span<Scene* const> scenes = stack_.scenes();
	// A scene stacked then that could not read the pads cannot now; one pushed since answers as the
	// stack stands.
	if (pads_arrived_ && std::ranges::find(stacked_at_pads_, scenes[k]) != stacked_at_pads_.end()
	    && std::ranges::find(pad_readers_, scenes[k]) == pad_readers_.end()) {
		return true;
	}
	const Scene* const focus = &stack_.input_top();
	for (size_t i = k; i < scenes.size(); i++) {
		if (scenes[i] == focus) {
			return false;
		}
		if (i + 1 < scenes.size() && !scenes[i + 1]->passes_pads_beneath()) {
			return true;
		}
	}
	return true;
}

void Shell::render_grid(uint32_t now_ms) {
	GridSurface& g = surfaces_.grid();
	if (!g.grid_storage.has_value()) {
		return;
	}
	ui::gfx::grid::PadGrid& grid = g.grid();
	grid.clear();
	++grid_renders_;
	const std::span<Scene* const> scenes = stack_.scenes();
	if (scenes.empty()) {
		return;
	}
	// The topmost scene that is not a grid overlay -- the same walk step 8b's arming reads, so there
	// is one copy of it (`Shell::grid_base`).
	const size_t base = grid_base();
	const bool has_overlay = scenes.size() > base + 1;

	// Same focus rule as `render_oled`: the input-frontmost scene, not simply the topmost one.
	Scene* const focus = &stack_.input_top();
	{
		const widgets::core::InputMask mask =
		    scenes[base] == focus ? widgets::core::InputMask::all() : widgets::core::InputMask::none();
		ui::widgets::grid::GridFrame frame =
		    ui::widgets::grid::root_grid_frame(grid, lowering_.ctx(), mask, &g.flashes, &g.gate, covered(base));
		scenes[base]->render_grid(frame);
		append_rendered(scenes[base]);
	}

	if (has_overlay) {
		for (size_t k = base + 1; k < scenes.size(); k++) {
			// A region an overlay draws is its own, dark where it paints nothing: what is beneath shows only in the
			// regions it leaves (`SaveUI::opened` clears the sidebar, `QwertyUI::drawKeys` the main pads).
			clear_regions(grid, scenes[k]->pad_regions());
			const widgets::core::InputMask mask =
			    scenes[k] == focus ? widgets::core::InputMask::all() : widgets::core::InputMask::none();
			ui::widgets::grid::GridFrame frame =
			    ui::widgets::grid::root_grid_frame(grid, lowering_.ctx(), mask, &g.flashes, &g.gate, covered(k));
			scenes[k]->render_grid(frame);
			append_rendered(scenes[k]);
		}
	}

	// A `GreyOut` tween ramps `greyout_`'s own mask in place -- legacy's ramp
	// (`timerRoutine` in `pad_leds.cpp`) is the only thing that ever changes `greyProportion` gradually,
	// and `prepareColour` applies whichever value is current to the same masked pads
	// regardless of whether it is ramping or settled. So while that tween is running, it *replaces*
	// this static full-strength pass rather than stacking underneath it; running both would grey
	// the frame twice; the tween block below applies the masked `ui::widgets::grid::greyout` itself, at the
	// ramped or (on completion) full proportion.
	//
	// A host that greys in its send path (`ShellConfig::greys_in_send_path`) gets an ungreyed grid
	// from every one of the three passes: greying here as well would grey its pads twice.
	const bool greyout_tween_active = g.tween.has_value() && g.tween->kind == ActiveTween::Kind::GreyOut;
	const bool greys_here = !config_.greys_in_send_path && (greyout_.cols != 0 || greyout_.rows != 0);
	if (!greyout_tween_active && greys_here) {
		// Last, and once: `ui::widgets::grid::greyout` mutates the grid rather than tinting on the way out,
		// so anything painted after it would escape the tint (`ui/widgets/grid/effects.h`'s warning).
		// `InputMask::none()`: an effect pass paints, it does not consume input.
		ui::widgets::grid::GridFrame frame =
		    ui::widgets::grid::root_grid_frame(grid, lowering_.ctx(), widgets::core::InputMask::none());
		ui::widgets::grid::greyout(frame, greyout_, kGreyoutAmountFull);
	}

	// A grid tween blends the whole composed frame above -- scenes and greyout alike
	// -- so it runs last, from the snapshot `start_tween` took of the grid at the moment it was
	// called toward *this* tick's freshly composed grid (which plays "to"). A painted tween draws over it instead.
	if (g.tween.has_value() && (g.tween->kind == ActiveTween::Kind::Painted || tween_from_.has_value())) {
		ActiveTween& tw = *g.tween;
		if (tw.stepped() && now_ms - tw.step_ms >= cadence_of(tw)) {
			tw.step_ms = now_ms;
		}
		const uint32_t drawn_ms = tw.stepped() ? tw.step_ms : now_ms;
		const uint32_t elapsed = drawn_ms - tw.start_ms;
		if (elapsed >= tw.duration_ms && tw.kind == ActiveTween::Kind::Painted) {
			end_painted_tween(tw, grid, now_ms);
		}
		else if (elapsed >= tw.duration_ms) {
			if (greyout_tween_active && greys_here) {
				// The ramp has reached its target; settle at full strength once, matching legacy's
				// `amountDone > 1` snap to `setGreyoutAmount(1)` (`timerRoutine` in `pad_leds.cpp`) -- the
				// static pass above was skipped this tick precisely because this tween was still
				// live when that check ran.
				ui::widgets::grid::GridFrame frame =
				    ui::widgets::grid::root_grid_frame(grid, lowering_.ctx(), widgets::core::InputMask::none());
				ui::widgets::grid::greyout(frame, greyout_, kGreyoutAmountFull);
			}
			// Otherwise the live grid above is already the final frame; nothing left to blend. A fade chained after a
			// painted tween ends it.
			TweenPainter* const painter = tw.kind == ActiveTween::Kind::Fade ? tw.painter : nullptr;
			g.tween.reset();
			tween_from_.reset();
			tween_scratch_.reset();
			if (painter != nullptr) {
				painter->finished(now_ms);
			}
		}
		else {
			const uint16_t t = tween_progress(elapsed, tw.duration_ms);
			switch (tw.kind) {
			case ActiveTween::Kind::Fade:
				ui::gfx::grid::fade(*tween_from_, grid, t, grid);
				break;
			case ActiveTween::Kind::ScrollH: {
				// Unlike fade()/grey_out(), scroll_horizontal() reads `incoming` at column indices
				// other than the one it is writing, so passing `grid` as both `incoming` and `out`
				// could read a column this same pass already overwrote. `tween_scratch_` keeps the
				// read and write sides distinct; it is then copied back onto the live grid.
				const int32_t offset = static_cast<int32_t>((static_cast<int64_t>(tw.param) * t) / 65536);
				ui::gfx::grid::scroll_horizontal(*tween_from_, grid, offset, *tween_scratch_);
				grid = *tween_scratch_;
				break;
			}
			case ActiveTween::Kind::ScrollV: {
				const int32_t offset = static_cast<int32_t>((static_cast<int64_t>(tw.param) * t) / 65536);
				ui::gfx::grid::scroll_vertical(*tween_from_, grid, offset, *tween_scratch_);
				grid = *tween_scratch_;
				break;
			}
			case ActiveTween::Kind::GreyOut: {
				// Masked, not `ui::gfx::grid::grey_out`'s unconditional "every main column": see the
				// class comment above on why this replaces the static pass rather than adding to it.
				if (!config_.greys_in_send_path) {
					const int32_t proportion = static_cast<int32_t>((static_cast<int64_t>(tw.param) * t) / 65536);
					ui::widgets::grid::GridFrame frame =
					    ui::widgets::grid::root_grid_frame(grid, lowering_.ctx(), widgets::core::InputMask::none());
					ui::widgets::grid::greyout(frame, greyout_, proportion);
				}
				break;
			}
			case ActiveTween::Kind::Painted:
				tw.painter->paint(t, grid);
				break;
			}
			// Still mid-tween: ask for another frame at this kind's step cadence so the animation
			// keeps stepping even with no input and no model change -- and so `next_wake()` can
			// actually see it (`request_repaint()` alone arms no deadline).
			g.gate.request_repaint_after(cadence_of(tw), drawn_ms);
		}
	}
}

void Shell::audit_ownership() {
	// Judged only where one scene answered every question this tick and still takes the input: a
	// scene that took the input after another declined an event claims an edge that is no longer in
	// the snapshot, which reads nothing.
	Scene* const taker = &stack_.input_top();
	if (decider_ != taker || deciders_differ_) {
		return;
	}
	const widgets::core::InputClaims& claimed = lowering_.ctx().claims;
	const auto count = [&](bool widgets::core::InputClaims::* bit) {
		if ((routed_.*bit) && (claimed.*bit)) {
			ownership_audit().undeclared_claims++;
		}
		if ((owned_.*bit) && !(claimed.*bit)) {
			ownership_audit().unclaimed_owned++;
		}
	};
	for (bool widgets::core::InputClaims::* bit :
	     {&widgets::core::InputClaims::turn, &widgets::core::InputClaims::edit0, &widgets::core::InputClaims::edit1,
	      &widgets::core::InputClaims::horizontal, &widgets::core::InputClaims::vertical,
	      &widgets::core::InputClaims::select, &widgets::core::InputClaims::back}) {
		count(bit);
	}
}

OwnershipAudit& ownership_audit() {
	static OwnershipAudit audit;
	return audit;
}

void Shell::derive_leds(uint32_t now_ms) {
	LedSurface& leds = surfaces_.leds();
	leds.frame.begin(now_ms);
	LedCompose::compose(leds.frame, std::span<Service* const>{service_list_.begin(), service_list_.size()},
	                    stack_.scenes());
	for (const ui::widgets::core::BlinkRate rate :
	     {ui::widgets::core::BlinkRate::Normal, ui::widgets::core::BlinkRate::Fast}) {
		const std::optional<uint32_t> at =
		    std::exchange(pending_blink_restarts_[std::to_underlying(rate)], std::nullopt);
		if (at.has_value() && !leds.frame.restart_requested(rate)) {
			leds.frame.restart(rate, true, at);
		}
	}
	// One phase per rate, as `indicator_leds::ledBlinkState[blinkingType]`: restarted where a declarer
	// asks (its `blinkLed` call), and whenever an LED starts blinking on it, since every legacy blink
	// begins with a `blinkLed`. A rate nothing declares stops, as legacy's timer does.
	bool declared[2] = {};
	bool started[2] = {};
	std::array<int8_t, widgets::core::LedFrame::kMaxEntries> shared_now;
	shared_now.fill(-1);
	for (const auto& [id, state] : leds.frame.entries()) {
		const size_t board_led = static_cast<size_t>(static_cast<uint8_t>(id));
		if (state.kind != widgets::core::LedState::Kind::Shared || board_led >= widgets::core::LedFrame::kMaxEntries) {
			continue;
		}
		const auto r = static_cast<int8_t>(std::to_underlying(state.rate));
		shared_now[board_led] = r;
		declared[r] = true;
		started[r] = started[r] || shared_rate_[board_led] != r;
	}
	shared_rate_ = shared_now;
	for (const ui::widgets::core::BlinkRate rate :
	     {ui::widgets::core::BlinkRate::Normal, ui::widgets::core::BlinkRate::Fast}) {
		const size_t r = std::to_underlying(rate);
		if (const std::optional<bool> initially_on = leds.frame.restart_requested(rate)) {
			blink_phases_[r] = ui::widgets::core::BlinkPhase{
			    .origin_ms = leds.frame.restart_at(rate), .initially_on = *initially_on, .running = true};
		}
		else if (started[r]) {
			blink_phases_[r] =
			    ui::widgets::core::BlinkPhase{.origin_ms = now_ms, .initially_on = true, .running = true};
		}
		else if (!declared[r]) {
			blink_phases_[r].running = false;
		}
	}
	leds.desired_on.fill(false);
	leds.desired_declared.fill(false);
	for (const auto& [id, state] : leds.frame.entries()) {
		const size_t board_led = static_cast<size_t>(static_cast<uint8_t>(id));
		if (board_led >= widgets::core::LedFrame::kMaxEntries) {
			// A board LED past the shadow arrays cannot be diffed or sent. `LedFrame::set` returns
			// a bool precisely so a dropped declaration is not swallowed, and neither is this one:
			// the count is the diagnostic that a board profile has outgrown `kMaxEntries`.
			leds_dropped_++;
			continue;
		}
		leds.desired_declared[board_led] = true;
		leds.desired_on[board_led] = led_is_on(state, now_ms, blink_phases_);
	}
}

void Shell::start_tween(ActiveTween tw) {
	GridSurface& g = surfaces_.grid();
	if (!g.grid_storage.has_value()) {
		// No grid to snapshot or animate yet (the surfaces haven't been `build()`-t). Refuse
		// outright, and clear any stale state, rather than leaving a tween armed to activate later
		// against whatever the grid happens to hold once `build()` finally runs -- `render_grid`'s
		// guard requires both `g.tween` and `tween_from_`, so a half-set pair here would otherwise
		// sit inert indefinitely and then fire against an unrelated snapshot.
		g.tween.reset();
		tween_from_.reset();
		tween_scratch_.reset();
		return;
	}
	// A painted tween paints from what its painter captured, and needs no snapshot.
	if (tw.kind == ActiveTween::Kind::Painted) {
		tween_from_.reset();
		tween_scratch_.reset();
	}
	else {
		tween_from_.emplace(g.grid());
		tween_scratch_.emplace(g.grid().dims());
	}
	g.tween = tw;
	g.tween->step_ms = tw.start_ms;
	// Arms the deadline `next_wake()` needs to see, not just the request `needs_frame` consumes --
	// `request_repaint()` alone leaves no deadline for a scheduler to wake on. A painted tween's first frame is due at
	// its start, as legacy drew a transition's first frame as it began.
	g.gate.request_repaint_after(tw.kind == ActiveTween::Kind::Painted ? 0 : cadence_of(tw), tw.start_ms);
	// `next_wake()` is otherwise only refreshed at the end of `tick()`; a caller starting a tween
	// from outside the tick loop (e.g. in response to some external event) needs an up-to-date
	// answer without first forcing a whole tick just to find out.
	next_wake_ = compute_next_wake(tw.start_ms);
}

void Shell::stop_tween() {
	GridSurface& g = surfaces_.grid();
	g.tween.reset();
	tween_from_.reset();
	tween_scratch_.reset();
	g.gate.request_repaint();
}

const TweenPainter* Shell::tween_painter() const {
	const std::optional<ActiveTween>& tween = surfaces_.grid().tween;
	return tween.has_value() ? tween->painter : nullptr;
}

bool Shell::painted_tween_ends_at(uint32_t now_ms) const {
	const std::optional<ActiveTween>& tw = surfaces_.grid().tween;
	if (!tw.has_value() || tw->kind != ActiveTween::Kind::Painted) {
		return false;
	}
	// The step `render_grid` would draw at @p now_ms.
	const uint32_t step_ms = now_ms - tw->step_ms >= cadence_of(*tw) ? now_ms : tw->step_ms;
	return step_ms - tw->start_ms >= tw->duration_ms;
}

void Shell::end_painted_tween(ActiveTween ended, ui::gfx::grid::PadGrid& grid, uint32_t now_ms) {
	GridSurface& g = surfaces_.grid();
	TweenPainter* const painter = ended.painter;
	const uint32_t fade_ms = ended.then_fade_ms;
	if (fade_ms == 0) {
		// The tick it ends on shows the live grid, as legacy's last step drew the view it ended in.
		g.tween.reset();
		painter->finished(now_ms);
		return;
	}
	// Legacy's fade after an explode or a collapse: from the animation's end state toward what the entered view draws.
	tween_from_.emplace(grid.dims());
	painter->paint_end(*tween_from_);
	tween_scratch_.emplace(grid.dims());
	g.tween = ActiveTween{.kind = ActiveTween::Kind::Fade,
	                      .start_ms = now_ms,
	                      .duration_ms = fade_ms,
	                      .param = 0,
	                      .painter = painter,
	                      .step_ms = now_ms};
	ui::gfx::grid::fade(*tween_from_, grid, 0, grid);
	g.gate.request_repaint_after(tween_cadence_ms(ActiveTween::Kind::Fade), now_ms);
}

void Shell::flush(uint32_t now_ms) {
	bool any_sent = false;

	// OLED: one blit per surface that rendered this tick, skipping (and leaving `blit_pending`
	// armed on) a panel the backend says cannot take a frame right now.
	//
	// Legacy has no `deluge_display_busy` skip around `OLED::sendMainImage`: it
	// (`OLED::sendMainImage` in `hid/display/oled.cpp`) gates only on its own `needsSending` flag, and
	// no file under `src/deluge/` calls `deluge_display_busy` or `deluge_display_busy_n` at all -- the
	// only callers in the tree are the BSPs that define them and `board_surfaces.cpp`. What legacy
	// actually consults before pushing a panel is the pad-output gate in `doAnyPendingUIRendering`
	// (`gui/ui/ui.cpp`, the `deluge_control_pad_output_space()` test), which guards the grid and the
	// OLED render together. `oled_busy` is therefore whatever the backend's own
	// pre-push condition is: `deluge_display_busy_n` for `BoardSurfaceSet`, that legacy gate for
	// the guest (`gui/ui/shell_guest_surfaces.cpp`).
	for (OledSurface& s : surfaces_.oled()) {
		if (!s.blit_pending) {
			continue;
		}
		if (surfaces_.oled_busy(s.index)) {
			continue;
		}
		surfaces_.blit(s.index, s.canvas.bytes(), s.geometry.width, s.geometry.height);
		s.blit_pending = false;
		any_sent = true;
		// `HIDSysex` mirrors the one main panel, not every OLED a board might have
		// (`sendMainImage` -> `HIDSysex::sendDisplayIfChanged`, `hid/display/oled.cpp`).
		if (s.role == SurfaceRole::Main) {
			mirror_.after_blit(s, now_ms);
		}
	}
	// Deliver a frame the throttle held back, once its interval has passed -- independent of
	// whether anything blitted *this* tick, since the deferred send must still go out on its own
	// schedule (`Mirror::retry`'s doc).
	mirror_.retry(now_ms);

	// Grid: send the column pairs that changed since `last_sent`, budgeted by the control
	// surface's free pad-output space. Port of `sendOutMainPadColours`'s backpressure check
	// (`hid/led/pad_leds.cpp`, gated on `kNumBytesInMainPadRedraw`) generalised to a
	// per-pair budget instead of an all-or-nothing gate, so a large backlog drains over several
	// ticks instead of stalling until the whole frame fits at once -- the same spirit as
	// `timerRoutine`'s retry-soon and `doAnyPendingUIRendering`'s *2 headroom, but pin the tick, not
	// the byte count, as the unit of back-pressure retry.
	GridSurface& g = surfaces_.grid();
	if (g.dirty && !g.grid_storage.has_value()) {
		// Dirty with nothing to read: clear the flag rather than latching it. `render_grid` only
		// sets `dirty` after its own `grid_storage` check, so this is unreachable today -- but the
		// set and the clear live in different functions and only one of them is guarded, so the
		// pair is closed here rather than left to stay closed by coincidence.
		g.dirty = false;
	}
	if (g.dirty) {
		const ui::gfx::grid::PadGrid& grid = g.grid();
		const uint32_t budget = surfaces_.pad_output_space() / kBytesPerColumnPair;
		uint32_t sent = 0;
		bool any_remaining = false;
		for (uint8_t pair = 0; pair < g.pairs; pair++) {
			const ColumnPair current = read_column_pair(grid, pair);
			if (g.sent_once[pair] && current == g.last_sent[pair]) {
				continue;
			}
			if (sent >= budget) {
				// Changed, but no budget left this tick: leave it dirty for the next flush to
				// retry, in ascending order again (today's `sendOutMainPadColoursSoon`).
				any_remaining = true;
				continue;
			}
			surfaces_.send_columns(pair, current);
			g.last_sent[pair] = current;
			g.sent_once[pair] = true;
			any_sent = true;
			sent++;
		}
		g.dirty = any_remaining;
		if (any_remaining) {
			// Arms a real deadline (not just a request), so `next_wake()` reports it and a
			// scheduler that would otherwise sleep until the next input instead wakes to retry.
			g.gate.request_repaint_after(kBackpressureRetryMs, now_ms);
		}
	}
	// Pad flashes go out after the column pairs, so a flash plays over the colours this tick sent.
	// Each is an event of this tick: sent once and dropped. No budget, as legacy's `flashMainPad`
	// checks none.
	for (const ui::widgets::grid::PadFlash& flash : g.flashes.flashes()) {
		surfaces_.flash_pad(flash.x, flash.y, flash.colour);
		any_sent = true;
	}
	g.flashes.clear();

	// LEDs: diff this tick's desired on/off (`Shell::derive_leds`) against what was last sent.
	// `i` is `LedId`'s own underlying value -- the shadow-array index `derive_leds` and
	// `led_send_needed` both use -- and the board profile maps that to the physical board LED
	// `SurfaceSet::set_led` takes.
	LedSurface& leds = surfaces_.leds();
	for (size_t i = 0; i < widgets::core::LedFrame::kMaxEntries; i++) {
		if (leds.sent_once[i] && !leds.desired_declared[i]) {
			// Sent before and declared by nothing now: the LED goes back to its owner, once. Clearing
			// `sent_once` makes a later declaration send even a state equal to `last_on`, since the
			// owner may have moved the LED in between.
			leds.sent_once[i] = false;
			if (i < profile_.led_by_button.size() && profile_.led_by_button[i] >= 0) {
				surfaces_.release_led(static_cast<uint8_t>(profile_.led_by_button[i]));
				any_sent = true;
			}
			continue;
		}
		if (!led_send_needed(leds, i)) {
			continue;
		}
		// Whether or not there is a board LED to actually send this id to, the shadow is marked
		// caught-up either way: an id with no mapping can never become "not needed" any other way,
		// and leaving it unmarked would make `led_send_needed` re-flag (and this loop re-look-up)
		// the same unmapped id every single tick forever.
		leds.last_on[i] = leds.desired_on[i];
		leds.sent_once[i] = true;
		if (i >= profile_.led_by_button.size()) {
			// Past the buttons: an LED the board drives through a signal, if the profile names one.
			const size_t s = i - std::to_underlying(ButtonId::Count);
			if (i >= std::to_underlying(ButtonId::Count) && s < profile_.signal_by_led.size()
			    && profile_.signal_by_led[s] >= 0) {
				surfaces_.set_signal_led(static_cast<uint8_t>(profile_.signal_by_led[s]), leds.desired_on[i]);
			}
			continue;
		}
		const int8_t board_index = profile_.led_by_button[i];
		if (board_index < 0) {
			continue; // -1: this id names no board LED.
		}
		surfaces_.set_led(static_cast<uint8_t>(board_index), leds.desired_on[i]);
		any_sent = true;
	}

	// Knob indicators: diff against `last_indicators`, only while declared this tick -- an
	// indicator nothing declared is left exactly as it was, the same rule as an undeclared LED.
	for (uint8_t which = 0; which < kIndicatorCount; which++) {
		const widgets::core::KnobIndicator* ind =
		    leds.frame.indicator_or_null(static_cast<widgets::core::IndicatorId>(which));
		if (ind == nullptr) {
			continue;
		}
		if (leds.indicators_sent[which] && !surfaces_.indicator_overwritten(which)
		    && same_indicator(*ind, leds.last_indicators[which])) {
			continue;
		}
		surfaces_.set_indicator(which, *ind);
		leds.last_indicators[which] = *ind;
		leds.indicators_sent[which] = true;
		any_sent = true;
	}

	if (any_sent) {
		surfaces_.flush();
	}
}

void Shell::reconsider_wake(uint32_t now_ms) {
	for (Scene* scene : stack_.scenes()) {
		const std::optional<uint32_t> in = scene_wait(*scene, now_ms);
		if (!in.has_value()) {
			continue;
		}
		const uint32_t at = now_ms + *in;
		if (!next_wake_.has_value() || static_cast<int32_t>(at - *next_wake_) < 0) {
			next_wake_ = at;
		}
	}
}

void Shell::advance_frame_clock(uint32_t now_ms) {
	bool any = false;
	for (const Scene* scene : stack_.scenes()) {
		any = any || scene->frame_driven();
	}
	const bool started = any && !frame_driven_last_tick_;
	frame_driven_last_tick_ = any;
	if (!any) {
		return;
	}
	// A run starts from the clock the last one left, which may be any age: past half the wrap the difference below
	// reads it as ahead of now and would wait for it, so it is due now instead.
	if (started && static_cast<int32_t>(now_ms - next_frame_ms_) < 0) {
		next_frame_ms_ = now_ms;
	}
	// Difference form, as every deadline here: the clock wraps.
	const auto late = static_cast<int32_t>(now_ms - next_frame_ms_);
	if (late < 0) {
		return;
	}
	// On time, the frames keep their phase; more than a frame late (the first frame-driven tick, or a host that
	// slept), they start again a frame from now, as legacy's graphics routine re-arms from when it ran.
	next_frame_ms_ =
	    late < static_cast<int32_t>(config_.frame_ms) ? next_frame_ms_ + config_.frame_ms : now_ms + config_.frame_ms;
}

std::optional<uint32_t> Shell::scene_wait(const Scene& scene, uint32_t now_ms) const {
	std::optional<uint32_t> in = scene.next_timer();
	if (scene.frame_driven()) {
		const auto to_frame = static_cast<int32_t>(next_frame_ms_ - now_ms);
		const uint32_t frame_in = to_frame > 0 ? static_cast<uint32_t>(to_frame) : 0u;
		if (!in.has_value() || frame_in < *in) {
			in = frame_in;
		}
	}
	return in;
}

std::optional<uint32_t> Shell::held_back_due() const {
	if (!reads_board_ || !lowering_.held().has(ButtonId::Back)) {
		return std::nullopt;
	}
	const uint32_t since = lowering_.held_since(ButtonId::Back);
	if (back_hold_spent_ == since) {
		return std::nullopt;
	}
	return since + kBackHoldMs;
}

void Shell::leave_on_held_back(uint32_t now_ms) {
	const std::optional<uint32_t> due = held_back_due();
	if (!due || static_cast<int32_t>(now_ms - *due) < 0) {
		return;
	}
	back_hold_spent_ = lowering_.held_since(ButtonId::Back);
	// `ShellHostUI::exitUI`, legacy's only `exitUI`: the input top over the root goes, whatever depth it had reached.
	if (stack_.has_input_scene_above_root()) {
		(void)stack_.remove(stack_.input_top().kind());
	}
}

std::optional<uint32_t> Shell::compute_next_wake(uint32_t now_ms) {
	std::optional<uint32_t> best;
	// Difference form, not `*at < *best`: these are absolute clocks that wrap at ~49.7 days of
	// uptime, and a plain `<` across the wrap picks the *later* of two deadlines that straddle it.
	// `now_ms + *in` below may itself wrap, which is exactly why the comparison must not care.
	// Same form as `RepaintGate::request_repaint_after`.
	const auto consider = [&best](std::optional<uint32_t> at) {
		if (at.has_value() && (!best.has_value() || static_cast<int32_t>(*at - *best) < 0)) {
			best = at;
		}
	};
	consider(held_back_due());
	// Input `pump_input` deferred to the next tick is due now.
	if (lowering_.has_queued()) {
		consider(now_ms);
	}
	// Gate deadlines are absolute; scene and service timers are "milliseconds from now".
	for (OledSurface& s : surfaces_.oled()) {
		consider(s.gate.next_deadline());
	}
	consider(surfaces_.grid().gate.next_deadline());
	consider(lowering_.ctx().gate.next_deadline());
	consider(mirror_.next_deadline());
	// Every scene whose timer did NOT reach a gate. The skip is on the *arm having happened*, not on
	// the mask being non-empty: step 8b arms a scene's claimed surfaces only
	// where that scene can actually paint, so three cases reach this loop with no gate deadline
	// standing in for them -- the full opt-out (`RepaintSurfaces::any() == false`), a scene covered
	// on every surface it claims, and an OLED-only claim on a profile with no OLED surfaces. A
	// mask-only test misses the last of those.
	//
	// A covered scene still needs the wake, which is why this is not "a scene that can paint nothing
	// needs no wake": `Shell::tick_stack` calls `Scene::tick(dt)` on every scene down to the first
	// `occludes_grid()`, whatever the render pass decides, so a covered scene's clock still advances
	// and the moment it asked to be woken at is still the moment it wants to be ticked at. (What it
	// does *not* get while covered is `after_render()`, which runs only for `rendered_this_tick_`.)
	const std::span<Scene* const> scenes = stack_.scenes();
	for (size_t k = 0; k < scenes.size(); k++) {
		if (timer_arms_a_gate(k, scenes[k]->timer_repaints())) {
			continue;
		}
		if (const std::optional<uint32_t> in = scene_wait(*scenes[k], now_ms); in.has_value()) {
			consider(now_ms + *in);
		}
	}
	for (Service* service : service_list_) {
		if (const std::optional<uint32_t> in = service->next_timer(); in.has_value()) {
			consider(now_ms + *in);
		}
	}
	// **A declared blink is a wake source too.** Every source above is
	// something a scene or service *asked* for; a `LedState::Kind::Blink` asks for nothing, because
	// `led_is_on` derives its phase from `now_ms` alone (`ui/shell/leds.cpp`). So without this loop a
	// declared blink froze at whatever phase the last tick left it in for as long as nothing else
	// happened -- and that was live rather than theoretical: `MenuScene::leds` declares BACK and
	// LEARN as `Blink(kFlashTime)` unconditionally (`MenuScene::leds`, `MenuLearn::leds`) while
	// `MenuScene::next_timer` (`pad_next_timer`, `ui/scenes/menu/pads.cpp`) answers `nullopt` for any
	// focused node with neither source pads nor a shortcut position.
	//
	// Read from the frame `derive_leds` composed a few lines earlier in `tick()`, so this is the
	// same declaration `flush` is about to send. `start_tween`'s out-of-band call sees the previous
	// tick's frame, which is the right answer for a blink that is still declared and a harmless
	// early wake for one that is not.
	//
	// It also removes an aliasing hazard rather than merely a freeze: a scene whose own timer
	// happens to be armed at some unrelated cadence (`MenuScene`'s 180 ms pad blink) does not
	// divide the LED's 110 ms period, so even an "armed" system rendered the blink at beat
	// frequencies. The wake now lands on the LED's own boundaries.
	for (const auto& [id, state] : surfaces_.leds().frame.entries()) {
		if (const std::optional<uint32_t> in = led_next_change(state, now_ms, blink_phases_); in.has_value()) {
			consider(now_ms + *in);
		}
	}
	return best;
}

std::string Shell::state_lines() const {
	std::string out;
	const std::span<Scene* const> scenes = stack_.scenes();
	bool popup_shown = false;
	for (size_t k = scenes.size(); k-- > 0;) {
		const SceneKind kind = scenes[k]->kind();
		const uint16_t arg = stack_.id_at(k).arg;
		out += "scene ";
		if (const char* name = scene_kind_name(kind); name != nullptr) {
			out += name;
			// The one shell kind whose *flavour* is visible on screen, and therefore the one worth
			// qualifying: two popups with the same text but different `PopupType`s draw different
			// boxes. Every other shell scene is spelled bare -- their `arg`s (the screensaver's
			// seed, say) are inputs to an animation, not something a snapshot can be read against.
			if (kind == SceneKind::Popup) {
				popup_shown = true;
				out += '/';
				if (const char* type = popup_type_name(popup_.popup_type()); type != nullptr) {
					out += type;
				}
				else {
					out += std::to_string(static_cast<unsigned>(popup_.popup_type()));
				}
			}
		}
		else {
			// An application kind, which the shell has no vocabulary for: spelled numerically,
			// qualified by the `arg` that selects *which* clip/section/track the scene is showing.
			// Omitted when zero, so the common "the scene, no argument" case stays `app16`.
			out += "app";
			out += std::to_string(static_cast<unsigned>(kind));
			if (arg != 0) {
				out += '/';
				out += std::to_string(static_cast<unsigned>(arg));
			}
		}
		out += '\n';
	}
	if (lowering_.input_locked()) {
		// One lock, one reason: `InputLowering` models the stem-export/song-load gate as a bare
		// bool (`set_input_lock`), so there is no reason to spell. If it ever grows one, this is
		// where the reason's name goes -- the line's shape already has room for it.
		out += "lock input\n";
	}
	if (popup_shown) {
		out += "notice ";
		out += notice_kind_name(notices_.last_notice_kind());
		out += ' ';
		out += notices_.last_popup_text();
		out += '\n';
	}
	return out;
}

Gestures Shell::gestures() const {
	Gestures held;
	for (const Scene* const scene : stack_.scenes()) {
		held |= scene->gestures();
	}
	for (const Service* const service :
	     {services_.mod_knobs, services_.global_controls, services_.midi_learn, services_.load_save, services_.edits}) {
		held |= service->gestures();
	}
	return held;
}

} // namespace deluge::ui::shell
