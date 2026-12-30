#include "app/ui_host.h"

#include "app/guest.h"
#include "app/rearm.h"
#include "app/ui_clock.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "boot_log.h"
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"       // send_engine_decisions
#include "gui/ui/shell_action_dispatch.h" // hostInhibitsScreensaver
#include "gui/ui/shell_slice_ops.h"
#include "io/midi/device_registry.h"
#include "libdeluge/board.h"
#include "libdeluge/control_surface.h"
#include "libdeluge/scheduler.h" // getSystemTime()
#include "ports/clip_view_transitions.h"
#include "processing/engines/audio_engine.h" // audioSampleTimer
#include "project/while_recording.h"
#include "storage/flash_storage.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/scene_stack.h"
#include "ui/shell/shell.h"
#include "ui/shell/surfaces.h"

import std.compat;

import deluge.base.log;

namespace deluge::app {

namespace {

/// @brief The current host's next tick, on the audio sample clock `UiHost::now_ms` counts, from its asking.
struct Wake {
	std::optional<uint32_t> at; ///< The sample it falls due after; none to wait for input.
	std::optional<int32_t> in;  ///< The delay asked for, in milliseconds.
};

/// @brief The wake, and what asking for one asks of the scheduler (`set_wake_request`).
struct WakeState {
	Wake wake;
	void (*request)(uint32_t in_ms) = nullptr;
};

WakeState& wake_state() {
	PLACE_SDRAM_BSS static WakeState state;
	return state;
}

void ask(int32_t in_ms) {
	WakeState& state = wake_state();
	state.wake = {.at = AudioEngine::audioSampleTimer + (static_cast<uint32_t>(in_ms) * UiClock::kSamplesPerMs),
	              .in = in_ms};
	if (state.request != nullptr) {
		state.request(static_cast<uint32_t>(in_ms));
	}
}

constexpr auto kMinRearmMs = static_cast<int32_t>(kUiMinRearmMs);

/// @brief Every scene over @p stack's root but the notices and the popup layer taken away, top first.
void drop_scenes_over_root(deluge::ui::shell::SceneStack& stack) {
	const std::span<deluge::ui::shell::Scene* const> scenes = stack.scenes();
	std::array<deluge::ui::shell::SceneKind, deluge::ui::shell::kStackDepth> over{};
	size_t count = 0;
	for (size_t i = 1; i < scenes.size(); ++i) {
		if (!deluge::ui::shell::is_notice_scene(scenes[i]->kind()) && !scenes[i]->in_popup_slot()) {
			over[count++] = scenes[i]->kind();
		}
	}
	for (size_t i = count; i-- > 0;) {
		(void)stack.remove(over[i]);
	}
}

/// @brief The device's hold time, which the settings menu may have moved since the last event: `main` re-read
///        `FlashStorage::holdTime` on every press.
void sync_hold_time(deluge::ui::shell::Shell& shell) {
	// Through the FPU (the A9 has no divide): a double quotient of these integers truncates as the integer one would.
	shell.lowering().set_hold_time_ms(
	    static_cast<uint16_t>(static_cast<double>(FlashStorage::holdTime) * 1000.0 / static_cast<double>(kSampleRate)));
}

} // namespace

UiHost::UiHost(const deluge::ui::shell::SceneRegistry& registry, const DelugeBoard& board,
               const deluge::ui::shell::BoardProfile& profile)
    : surfaces_(board, profile), shell_(surfaces_, profile, registry, deluge::ui::shell::Services{}, config_) {
	// `Services{}` and a `ShellConfig` whose only set fields are board facts, on purpose. The services each take this
	// shell's own `SceneStack&`, so they cannot exist before it: the `App` builds them over `shell()` and installs them
	// (`App::install_services`). This object is built on first use, which may come before flash is read, so no real
	// setting is read here: the screensaver's idle time is seated by `pushShellScreensaver()`, the hold time on every
	// event fed (`feed`).
	//
	// The scenes stacked are part of what the engine's decisions are made of (a menu's note editor, a pattern load,
	// the scale list), so the engine hears each change of them.
	shell_.stack().set_observer(&deluge::gui::ui::send_engine_decisions);
}

std::optional<Host> UiHost::root_host() const {
	const deluge::ui::shell::Scene* const root = shell_.stack().root();
	return root != nullptr && root->is_root() ? std::optional{Host::Root} : std::nullopt;
}

std::optional<Host> UiHost::current_host() const {
	if (guest_ != nullptr && guest_->is_open()) {
		return Host::Guest;
	}
	return root_host();
}

std::optional<deluge::ui::shell::SceneKind> UiHost::root_kind() const {
	const deluge::ui::shell::Scene* const root = shell_.stack().root();
	return root != nullptr && root->is_root() ? std::optional{root->kind()} : std::nullopt;
}

bool UiHost::has_root_scene(deluge::ui::shell::SceneKind kind) const {
	const deluge::ui::shell::Scene* const scene = shell_.stack().registry().find(kind);
	return scene != nullptr && scene->is_root();
}

void UiHost::seat_root(deluge::ui::shell::SceneKind kind, bool beneath) {
	deluge::ui::shell::SceneStack& stack = shell_.stack();
	if (root_kind() != kind) {
		const deluge::ui::shell::SceneId id{.kind = kind};
		(void)(beneath ? stack.insert_root(id) : stack.replace_root(id));
	}
	else if (!beneath) {
		drop_scenes_over_root(stack);
	}
}

void UiHost::take_down_scenes() {
	// The next song's ticks would otherwise poll the slicer's sample and audition over a clip they were never opened
	// on.
	deluge::gui::ui::releaseShellSlicerBeforeClose();
	shell_.song_loading(true);
}

void UiHost::release_held_pads() {
	const uint32_t now = now_ms();
	shell_.lowering().release_held_pads(now);
	shell_.route_input(now);
}

uint32_t UiHost::now_ms() const {
	return clock_.advance(AudioEngine::audioSampleTimer);
}

uint32_t UiHost::acceleration_clock_ms() {
	const double seconds = getSystemTime();
	// The negated `>` is false for a NaN too: before the scheduler starts there is no elapsed time to report.
	if (!(seconds > 0.0)) {
		return 0;
	}
	return static_cast<uint32_t>(static_cast<uint64_t>(seconds * 1000.0));
}

bool UiHost::route_midi_learn(deluge::ui::shell::UiEvent::Kind kind, deluge::midi::GroupRef from, int32_t channel,
                              int32_t data1, int32_t data2) {
	return shell_.route_midi(deluge::ui::shell::UiEvent{.kind = kind,
	                                                    .channel = static_cast<uint8_t>(channel),
	                                                    .data1 = static_cast<uint8_t>(data1),
	                                                    .data2 = static_cast<uint8_t>(data2),
	                                                    .device = deluge::midi::id_of(from.device())},
	                         now_ms());
}

void UiHost::tick(uint32_t now_ms, std::optional<Host> owner) {
	shell_.set_screensaver_inhibit(deluge::gui::ui::hostInhibitsScreensaver());
	shell_.set_acceleration_clock_ms(acceleration_clock_ms());
	shell_.set_owns_notices(current_host() == owner);
	draw_notice_popups_for(owner);
	deluge::gui::clip_transition_before_tick(now_ms);
	{
		// Restored however the tick leaves, a contract failure's unwind included, so a spec's teardown that runs
		// between ticks is not taken for one inside it.
		struct Restore {
			bool* flag;
			bool outer;
			~Restore() { *flag = outer; }
		};
		const Restore restore{.flag = &ticking_, .outer = std::exchange(ticking_, true)};
		shell_.tick(now_ms);
	}
	deluge::gui::clip_transition_after_tick();
	log_first_frame();
}

void UiHost::draw_notice_popups_for(std::optional<Host> owner) {
	shell_.set_draws_notice_popups(root_notice_popups_drawn_ || owner != root_host());
	shell_.set_draws_notification(root_notice_popups_drawn_);
}

void UiHost::log_first_frame() {
	if (first_frame_logged_) {
		return;
	}
	const deluge::ui::shell::OledSurface* main = surfaces_.oled(deluge::ui::shell::SurfaceRole::Main);
	if (main != nullptr && main->frames_sent > 0) {
		first_frame_logged_ = true;
		// Boot timing (tools/device_check.py): when the app first hands the panel a frame.
		using namespace deluge::log::literals;
		deluge::boot_log::info("BOOT-FIRST-FRAME"_f);
	}
}

void UiHost::rearm(uint32_t now_ms, Host owner) {
	if (current_host() != owner) {
		return;
	}
	std::optional<uint32_t> deadline = shell_.next_wake(now_ms);
	if (deluge::gui::ui::shellSlicerBusy()) {
		const uint32_t poll = now_ms + deluge::gui::ui::kShellSlicerPollMs;
		deadline = deadline.has_value() && static_cast<int32_t>(*deadline - poll) < 0 ? *deadline : poll;
	}
	if (!deadline.has_value()) {
		// Nothing armed anywhere in the shell (`Shell::next_wake`): it sleeps until the next input, and every path that
		// can wake it asks for a tick (`arm_tick_soon`). A press held back by the SD-routine lock waits on a fact no
		// scene can express as a deadline, so the shell polls for it while the lock is held.
		if (shell_.lowering().sd_busy()) {
			ask(kMinRearmMs);
		}
		return;
	}
	// A deadline at or before `now`, which `Shell::next_wake()` reports routinely, is due a millisecond on.
	ask(std::max(static_cast<int32_t>(*deadline - now_ms), kMinRearmMs));
}

void UiHost::show_notices_with_no_ui() {
	(void)shell_.tick_notices(now_ms());
	log_first_frame();
}

void UiHost::feed(const DelugeInputEvent& ev) {
	sync_hold_time(shell_);
	shell_.on_board_event(ev, now_ms());
}

void arm_tick_soon() {
	ask(kMinRearmMs);
}

std::optional<uint32_t> wake_at(uint32_t now_ms) {
	const Wake& wake = wake_state().wake;
	if (!wake.at.has_value()) {
		return std::nullopt;
	}
	const auto left = static_cast<int32_t>(*wake.at - AudioEngine::audioSampleTimer);
	// Rounded up, so the job never runs before the sample it is due after; through the FPU, not a divide.
	const float ms = left > 0 ? std::ceil(static_cast<float>(left) / static_cast<float>(UiClock::kSamplesPerMs)) : 0.0f;
	return now_ms + static_cast<uint32_t>(ms);
}

std::optional<uint32_t> wake_sample() {
	return wake_state().wake.at;
}

std::optional<int32_t> wake_in() {
	return wake_state().wake.in;
}

bool take_due_wake() {
	Wake& wake = wake_state().wake;
	const bool due = wake.at.has_value() && static_cast<int32_t>(AudioEngine::audioSampleTimer - *wake.at) > 0;
	if (due) {
		wake = {};
	}
	return due;
}

void cancel_wake() {
	wake_state().wake = {};
}

void set_wake_request(void (*request)(uint32_t in_ms)) {
	wake_state().request = request;
}

UiHost& ui_host() {
	// SDRAM: the shell and its scene stack are menu-time state, never read by the audio tier or an interrupt. The
	// scenes' profile, not the shell's: it carries the l10n bridge, so a popup a scene raises by string id shows its
	// text.
	PLACE_SDRAM_BSS static UiHost host{deluge::ui::scenes::scene_registry(), deluge::ui::shell::kDelugeBoard,
	                                   deluge::ui::scenes::deluge_profile()};
	return host;
}

deluge::project::WhileRecording user_write_while_recording() {
	return deluge::project::while_recording(ui_host().shell().lowering().shift());
}

void pad_to_root(int32_t x, int32_t y, int32_t velocity) {
	UiHost& host = ui_host();
	deluge::ui::shell::Shell& shell = host.shell();
	const uint32_t now = host.now_ms();
	const auto px = static_cast<uint8_t>(x);
	const auto py = static_cast<uint8_t>(y);
	if (velocity == 0) {
		if (!shell.release_live_pad(px, py, now)) {
			(void)shell.route_to_root(pad_event(x, y, velocity), now);
		}
	}
	else if (shell.live_pad_open(px, py, true)) {
		(void)shell.route_live_pad(px, py, pad_velocity(velocity), now);
	}
	else {
		(void)shell.route_to_root(pad_event(x, y, velocity), now);
	}
	arm_tick_soon();
}

} // namespace deluge::app
