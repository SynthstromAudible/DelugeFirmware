/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "gui/ui/shell_runtime.h"

#include "board_config.h" // PLACE_SDRAM_BSS
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h" // IWYU pragma: keep — host: cannot initialize return object of type 'const ::UI *' with an rvalue of type 'RootUI *'
#include "gui/ui/shell_action_dispatch.h" // hostInhibitsScreensaver
#include "gui/ui/shell_clock.h"
#include "gui/ui/shell_guest_surfaces.h"
#include "gui/ui/shell_slice_ops.h"
#include "gui/ui/ui.h"
#include "gui/views/clip_view_transitions.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/display/oled_canvas/canvas.h"
#include "io/midi/device_registry.h"
#include "libdeluge/board.h"
#include "libdeluge/control_surface.h"
#include "libdeluge/scheduler.h"             // getSystemTime()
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
#include "ui/shell/surfaces.h"
#include "ui/widgets/core/input.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.oled.geometry;

using deluge::ui::gfx::Color;

namespace deluge::gui::ui {

namespace {

/// @brief The current host's next tick, on the audio sample clock `nowMs()` counts, from the moment it was asked for.
struct Wake {
	std::optional<uint32_t> at; ///< The sample it falls due after; none to wait for input.
	std::optional<int32_t> in;  ///< The delay asked for, in milliseconds.
};
PLACE_SDRAM_BSS Wake g_wake;
PLACE_SDRAM_BSS void (*g_wake_request)(uint32_t in_ms) = nullptr;

void ask(int32_t in_ms) {
	g_wake = {.at = AudioEngine::audioSampleTimer + (static_cast<uint32_t>(in_ms) * SampleClockMs::kSamplesPerMs),
	          .in = in_ms};
	if (g_wake_request != nullptr) {
		g_wake_request(static_cast<uint32_t>(in_ms));
	}
}
} // namespace

ShellRuntime::ShellRuntime(const deluge::ui::shell::SceneRegistry& registry, const DelugeBoard& board,
                           const deluge::ui::shell::BoardProfile& profile)
    : surfaces_(board, profile), shell_(surfaces_, profile, registry, deluge::ui::shell::Services{}, config_) {
	// `Services{}` and a `ShellConfig` whose only set fields are board facts (`greys_in_send_path`, because legacy's
	// `prepareColour` greys every pad a host sends; `frame_ms`) on purpose, and both stay that way.
	//
	// The services each take this shell's own `SceneStack&`, so they cannot exist before it. The `App` builds them
	// over `shell()` (`app/app.h`) and installs them through `Shell::set_services` from `wireShellGuestServices()`,
	// called at boot and from the guest's `opened()`. This object is a static-init global, so the constructor is not a
	// place a real service (or a real setting) can be reached from at all: `screensaver_idle_ms` is seated through
	// `Shell::set_screensaver_idle_ms` from `Screensaver::settingsChanged()`, and `lowering.hold_time_ms` through
	// `InputLowering::set_hold_time_ms` on every event a host feeds.
	surfaces_.observe(shell_.stack());
	// The scenes stacked are part of what the engine's decisions are made of (a menu's note editor, a pattern load,
	// the scale list), so the engine hears each change of them.
	shell_.stack().set_observer(&send_engine_decisions);
}

bool ShellRuntime::legacy_button_held(uint8_t x, uint8_t y) {
	return Buttons::isButtonPressed(deluge::hid::button::fromXY(x, y));
}

bool ShellRuntime::legacy_shift_held() {
	return Buttons::isShiftButtonPressed();
}

const ::UI* ShellRuntime::rootHost() const {
	return getRootUI();
}

std::optional<deluge::ui::shell::SceneKind> ShellRuntime::rootKind() {
	const deluge::ui::shell::Scene* const root = shell_.stack().root();
	return root != nullptr && root->is_root() ? std::optional{root->kind()} : std::nullopt;
}

bool ShellRuntime::hasRootScene(deluge::ui::shell::SceneKind kind) {
	const deluge::ui::shell::Scene* const scene = shell_.stack().registry().find(kind);
	return scene != nullptr && scene->is_root();
}

namespace {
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
} // namespace

void ShellRuntime::seatRoot(deluge::ui::shell::SceneKind kind, bool beneath) {
	deluge::ui::shell::SceneStack& stack = shell_.stack();
	if (rootKind() != kind) {
		const deluge::ui::shell::SceneId id{.kind = kind};
		(void)(beneath ? stack.insert_root(id) : stack.replace_root(id));
	}
	else if (!beneath) {
		drop_scenes_over_root(stack);
	}
}

void ShellRuntime::takeDownScenes() {
	// The slicer's open sample and audition go with the scenes, as the guest's close lets them go: the next song's
	// ticks would otherwise poll them over a clip they were never opened on.
	releaseShellSlicerBeforeClose();
	if (shell_.stack().depth() > 0) {
		shell_.stack().reset();
	}
}

uint32_t ShellRuntime::nowMs() const {
	return clock_.advance(AudioEngine::audioSampleTimer);
}

bool ShellRuntime::route_midi_learn(deluge::ui::shell::UiEvent::Kind kind, deluge::midi::GroupRef from, int32_t channel,
                                    int32_t data1, int32_t data2) {
	return shell().route_midi(deluge::ui::shell::UiEvent{.kind = kind,
	                                                     .channel = static_cast<uint8_t>(channel),
	                                                     .data1 = static_cast<uint8_t>(data1),
	                                                     .data2 = static_cast<uint8_t>(data2),
	                                                     .device = deluge::midi::id_of(from.device())},
	                          nowMs());
}

uint32_t ShellRuntime::accelerationClockMs() {
	const double seconds = getSystemTime();
	if (!(seconds > 0.0)) {
		// Also the NaN arm: every comparison against a NaN is false, so the negated `>` catches it.
		// Before the scheduler starts there is no elapsed time to report and 0 is the honest answer.
		return 0;
	}
	return static_cast<uint32_t>(static_cast<uint64_t>(seconds * 1000.0));
}

void ShellRuntime::tick(uint32_t now_ms, const ::UI* owner) {
	shell_.set_screensaver_inhibit(hostInhibitsScreensaver());
	shell_.set_acceleration_clock_ms(accelerationClockMs());
	shell_.set_owns_notices(getCurrentUI() == owner);
	drawNoticePopupsFor(owner);
	deluge::gui::clip_transition_before_tick(now_ms);
	{
		// Restored however the tick leaves, a host violation's unwind included, so a spec's teardown that runs
		// between ticks is not taken for one inside it.
		struct Restore {
			bool& flag;
			bool outer;
			~Restore() { flag = outer; }
		};
		const Restore restore{.flag = ticking_, .outer = std::exchange(ticking_, true)};
		shell_.tick(now_ms);
	}
	deluge::gui::clip_transition_after_tick();
}

void ShellRuntime::rearm(uint32_t now_ms, const ::UI* owner) {
	// The guard is on `getCurrentUI()`, not on a list of the paths that open a UI over the host, so it does not go
	// stale when that list does. Returning early cannot strand the host: when the UI opened above it closes,
	// `closeUI` cancels the wake and calls the host's `focusRegained()`, which asks for a tick unconditionally.
	if (getCurrentUI() != owner) {
		return;
	}

	std::optional<uint32_t> deadline = shell_.next_wake(now_ms);
	if (shellSlicerBusy()) {
		const uint32_t poll = now_ms + kShellSlicerPollMs;
		deadline = deadline.has_value() && static_cast<int32_t>(*deadline - poll) < 0 ? *deadline : poll;
	}
	if (!deadline.has_value()) {
		// Nothing armed anywhere in the shell -- no gate deadline, no scene or service timer, no declared blink
		// (`Shell::next_wake`) -- so the wake is left spent: the shell sleeps until the next input, and every path that
		// can wake it asks for a tick (`armTickSoon`). Except one, which no scene can express as a deadline: a press
		// held back by the SD-routine lock is waiting on a fact outside the shell entirely, so the shell polls for it,
		// and only while the lock is held.
		if (shell_.lowering().sd_busy()) {
			ask(kMinRearmMs);
		}
		return;
	}
	// A deadline at or before `now` -- which `Shell::next_wake()` reports routinely -- is due a millisecond on.
	ask(std::max(static_cast<int32_t>(*deadline - now_ms), kMinRearmMs));
}

void ShellRuntime::showNoticesWithNoUI() {
	if (!surfaces_.canReachMainPanel() || !shell_.tick_notices(nowMs())) {
		return;
	}
	copyOled(deluge::hid::display::OLED::main);
	deluge::hid::display::OLED::markChanged();
	deluge::hid::display::OLED::sendMainImage();
}

void ShellRuntime::armTickSoon() {
	ask(kMinRearmMs);
}

std::optional<uint32_t> ShellRuntime::wakeAt(uint32_t now_ms) {
	if (!g_wake.at.has_value()) {
		return std::nullopt;
	}
	const auto left = static_cast<int32_t>(*g_wake.at - AudioEngine::audioSampleTimer);
	// Rounded up, so the pass never runs before the sample it is due after; through the FPU, not a divide.
	const float ms =
	    left > 0 ? std::ceil(static_cast<float>(left) / static_cast<float>(SampleClockMs::kSamplesPerMs)) : 0.0f;
	return now_ms + static_cast<uint32_t>(ms);
}

std::optional<uint32_t> ShellRuntime::wakeSample() {
	return g_wake.at;
}

std::optional<int32_t> ShellRuntime::wakeIn() {
	return g_wake.in;
}

bool ShellRuntime::takeDueWake() {
	// Past the sample, as legacy's timers fell due.
	const bool due = g_wake.at.has_value() && static_cast<int32_t>(AudioEngine::audioSampleTimer - *g_wake.at) > 0;
	if (due) {
		g_wake = {};
	}
	return due;
}

void ShellRuntime::cancelWake() {
	g_wake = {};
}

void ShellRuntime::setWakeRequest(void (*request)(uint32_t in_ms)) {
	g_wake_request = request;
}

namespace {
/// @brief Take up the device's hold time, which the settings menu may have moved since the last event: legacy re-reads
///        `FlashStorage::holdTime` on every press.
void syncHoldTime(deluge::ui::shell::Shell& shell) {
	shell.lowering().set_hold_time_ms(
	    static_cast<uint16_t>(static_cast<uint32_t>(FlashStorage::holdTime) * 1000u / kSampleRate));
}
} // namespace

void ShellRuntime::feed(const DelugeInputEvent& ev) {
	syncHoldTime(shell_);
	shell_.on_board_event(ev, nowMs());
}

void ShellRuntime::feedPad(uint8_t x, uint8_t y, int32_t velocity, bool shortcutWithoutShift) {
	syncHoldTime(shell_);
	shell_.on_host_pad(x, y, static_cast<uint8_t>(velocity), shortcutWithoutShift, nowMs());
}

void ShellRuntime::feedDetents(deluge::ui::widgets::core::EncoderRole role, int32_t detents, uint64_t time_us) {
	if (detents == 0) {
		return;
	}
	const std::span<const deluge::ui::widgets::core::EncoderRole> byIndex =
	    shell_.lowering().profile().encoder_by_index;
	// Whole cycles, so each is one detent whichever way the encoder last clicked; a turn wider than one call carries
	// goes over in several.
	const int32_t per = config_.lowering.edges_per_detent > 0 ? config_.lowering.edges_per_detent : 1;
	const int32_t limit = 127 / per;
	for (size_t i = 0; i < byIndex.size(); i++) {
		if (byIndex[i] != role) {
			continue;
		}
		while (detents != 0) {
			const int32_t step = std::clamp(detents, -limit, limit);
			shell_.on_encoder_edges(static_cast<uint8_t>(i), static_cast<int8_t>(step * per), nowMs(), time_us);
			detents -= step;
		}
		return;
	}
}

void ShellRuntime::copyGrid(uint32_t whichRows, Color image[][kDisplayWidth + kSideBarWidth], int32_t x0, int32_t x1) {
	if (image == nullptr) {
		return;
	}
	const deluge::ui::gfx::grid::PadGrid& grid = surfaces_.grid().grid();
	const deluge::ui::gfx::grid::GridDimensions dims = grid.dims();
	const int32_t rows = std::min<int32_t>(dims.rows, kDisplayHeight);
	const int32_t last = std::min<int32_t>(x1, dims.cols());
	for (int32_t y = 0; y < rows; y++) {
		if ((whichRows & (1u << y)) == 0) {
			continue;
		}
		for (int32_t x = x0; x < last; x++) {
			image[y][x] = grid.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
		}
	}
}

void ShellRuntime::copyOled(deluge::hid::display::oled_canvas::Canvas& canvas,
                            std::optional<deluge::ui::gfx::oled::Rect> only) {
	if (!surfaces_.canReachMainPanel()) {
		return;
	}
	const deluge::ui::shell::OledSurface* main = surfaces_.oled(deluge::ui::shell::SurfaceRole::Main);
	if (main == nullptr) {
		return;
	}
	const std::span<const uint8_t> src = main->canvas.bytes();
	const std::span<uint8_t> dest = canvas.bytes();
	if (src.size() != dest.size()) {
		return;
	}
	copyOledPage(src, dest, canvas.geometry().width, canvas.geometry().height, only);
}

} // namespace deluge::gui::ui

namespace {
// SDRAM: the shell and its scene stack are menu-time state, never read by the audio tier or an interrupt. The scenes'
// profile, not the shell's: it carries the l10n bridge, so a popup a scene raises by string id shows its text.
PLACE_SDRAM_BSS deluge::gui::ui::ShellRuntime theShellRuntime{
    deluge::ui::scenes::scene_registry(), deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()};
} // namespace

deluge::gui::ui::ShellRuntime& deluge::gui::ui::shellRuntime() {
	return theShellRuntime;
}

deluge::project::WhileRecording deluge::gui::ui::userWriteWhileRecording() {
	return deluge::project::while_recording(theShellRuntime.shell().lowering().shift());
}

void deluge::gui::ui::padToRoot(int32_t x, int32_t y, int32_t velocity) {
	deluge::ui::shell::Shell& shell = theShellRuntime.shell();
	const uint32_t now = theShellRuntime.nowMs();
	const auto px = static_cast<uint8_t>(x);
	const auto py = static_cast<uint8_t>(y);
	if (velocity == 0 && shell.release_live_pad(px, py, now)) {}
	else if (velocity != 0 && shell.live_pad_open(px, py, true)) {
		(void)shell.route_live_pad(px, py, padVelocity(velocity), now);
	}
	else {
		(void)shell.route_to_root(padEvent(x, y, velocity), now);
	}
	ShellRuntime::armTickSoon();
}
