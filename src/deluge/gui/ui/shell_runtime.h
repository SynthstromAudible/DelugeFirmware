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

#pragma once

#include "board_layout.hpp"
#include "definitions_cxx.hpp" // USE_DEFAULT_VELOCITY
#include "gui/ui/shell_clock.h"
#include "gui/ui/shell_guest_surfaces.h"
#include "hid/display/oled_canvas/canvas.h"
#include "libdeluge/board.h"
#include "libdeluge/control_surface.h"
#include "project/while_recording.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/input.h"

import std.compat;

import deluge.midi.device;
import deluge.ui.gfx.color;
import deluge.ui.gfx.oled.geometry;

class UI;

namespace deluge::gui::ui {

/// @brief The firmware's one shell: its surfaces, its clock, its tick and its timer, shared by every legacy `UI`
///        that hosts scenes (the guest, `ShellHostUI`, and the root views whose body is a scene).
///
/// A host owns none of these. It feeds input into `shell()`, calls `tick` from its `timerCallback`, and re-arms with
/// `rearm`; the runtime keeps the one stack, so a menu opened over a root scene is the same shell's next scene.
///
/// @par The unit mismatch: an absolute deadline against a duration
///
/// `Shell::next_wake()` is an **absolute** millisecond deadline, recomputed at the bottom of every
/// tick. `UITimerManager::setTimer` takes a **duration**
/// and converts it to audio samples with `ms * 44` (`gui/ui_timer_manager.cpp`). The
/// conversion is therefore `in = (int32_t)(deadline - now)`, in the wrap-safe difference form
/// `Shell::compute_next_wake` and `RepaintGate` both use -- a plain `<` across the ~49.7-day `uint32_t` wrap picks the
/// wrong one of two straddling deadlines -- and then clamped to `kMinRearmMs .. kMaxRearmMs`.
///
///  - **A deadline already past** (`in <= 0`) arms `kMinRearmMs`, not zero. It is not an error: the
///    shell asks for `now_ms` routinely (a router repaint armed at a zero-millisecond deadline),
///    and there is nothing to catch up on -- the tick that just ran was
///    the one it was waiting for.
///  - **Arming earlier than asked is always safe; arming later is not.** The next tick recomputes
///    `next_wake()` from scratch, so an early wake costs one tick and corrects itself. That is why
///    the clamp is one-sided in its consequences and why `kMaxRearmMs` may exist at all.
///
/// @par Why the floor is 1 ms and not 0 -- a 0 floor is a busy loop
///
/// `Scene::next_timer()` may legally return **0**, meaning "next tick" (`Scene::next_timer`), and
/// `Shell::next_wake()` reports `now_ms` routinely (a router repaint, a fact raised mid-tick). A
/// per-frame animation is not one of those: it is `Scene::frame_driven`, woken at the frame period.
/// The shell only ticks when its host asks it to, and **this class arms that ask**, so the floor is here.
///
/// `setTimer(UI_SPECIFIC, 0)` would put `triggerTime` at exactly `AudioEngine::audioSampleTimer`
/// (`UITimerManager::setTimerSamples` in `gui/ui_timer_manager.cpp`) and `timeNextEvent` with it. **`kMinRearmMs` (1 ms
/// = 44 samples) is the smallest duration `setTimer`'s `ms * 44` can express that leaves `triggerTime` strictly in the
/// future**, and that is the whole of the argument: with zero, `triggerTime` is already behind the audio sample timer
/// by the time `UITimerManager::routine` is next called at all -- audio advances at 44.1 kHz, far faster than the main
/// loop the routine is called from -- so `timeNextEvent` is past, the early return there (`gui/ui_timer_manager.cpp`)
/// does not fire, and the timer's own due test in `UITimerManager::routine` is true. The whole timer sweep and the
/// shell's whole tick would then run on **every** pass of the main loop, for as long as a host kept re-arming at
/// zero. With 44 samples they run at most once a millisecond.
///
/// 1 ms rather than the 15 ms graphics routine, because a larger floor would put its latency on the repaint after
/// *every* button press, and legacy has none there: `doAnyPendingUIRendering` runs from the main loop rather than
/// from a timer (`gui/ui/ui.cpp`). Frame animations are paced by `ShellConfig::frame_ms`, not by this floor.
///
/// @note Precisely at the instant of arming, `timeNextEvent - audioSampleTimer` is **0**, and
///       `routine`'s guard is `>= 0`, so the early return *is* taken and the timer does not fire
///       that instant -- it becomes due one audio sample (~22.7 us) later. A zero arm does not
///       "defeat the early return"; the conclusion rests on the sample timer advancing between two
///       calls of `routine`, not on the guard being wrong.
class ShellRuntime {
public:
	/// @brief Build the shell over @p board and @p registry.
	/// @param registry The application's scene table. `Shell` copies the pointers out of it into its own table, so a
	///                 temporary is fine.
	/// @param board    Board capability descriptor; the real Deluge unless a spec says otherwise.
	/// @param profile  The matching board profile.
	explicit ShellRuntime(const deluge::ui::shell::SceneRegistry& registry,
	                      const DelugeBoard& board = deluge::ui::shell::kDelugeBoard,
	                      const deluge::ui::shell::BoardProfile& profile = deluge::ui::shell::deluge_profile());
	ShellRuntime(const ShellRuntime&) = delete;
	ShellRuntime& operator=(const ShellRuntime&) = delete;

	/// @brief The shell; the input lowering, the services and the stack are reached through here.
	[[nodiscard]] deluge::ui::shell::Shell& shell() { return shell_; }
	/// @brief The surfaces the shell renders through.
	[[nodiscard]] GuestSurfaceSet& surfaces() { return surfaces_; }
	/// @copydoc surfaces()
	[[nodiscard]] const GuestSurfaceSet& surfaces() const { return surfaces_; }
	/// @brief The config the shell was built from; `edges_per_detent` is read back out of it.
	[[nodiscard]] const deluge::ui::shell::ShellConfig& config() const { return config_; }

	/// @name The timer's two clamps
	/// @{
	/// @brief What `UITimerManager::setTimer` multiplies a millisecond duration by
	///        (`gui/ui_timer_manager.cpp`).
	static constexpr int32_t kTimerSamplesPerMs = SampleClockMs::kSamplesPerMs;
	/// @brief The shortest re-arm a host will ask for. See `@par Why the floor is 1 ms`.
	static constexpr int32_t kMinRearmMs = 1;
	/// @brief The longest, and it is arithmetic rather than policy: `setTimer` computes `ms * 44`
	///        into an `int32_t`, so anything above this is signed overflow. A deadline further out
	///        than ~13.6 hours is woken early instead, which is always safe (see `@par The unit
	///        mismatch`).
	static constexpr int32_t kMaxRearmMs = 2147483647 / kTimerSamplesPerMs;
	/// @}

	/// @brief The shell's clock, in milliseconds, for every hook that has to stamp one, and for
	///        host code that reads a scene's clock-driven state between ticks.
	///
	/// It is legacy's UI clock: `AudioEngine::audioSampleTimer` at 44 samples a millisecond, the count
	/// `UITimerManager::setTimer` arms legacy's timers in and the shell's own wake (`UI_SPECIFIC`) with
	/// them. On one base, a blink the shell times and one legacy times keep their phase, and both stop
	/// when the audio stops, as legacy's do. A wall clock is forbidden inside `src/ui/shell/**` and
	/// `src/ui/**` (`shell-no-clock`); supplying one is exactly what a host is for.
	///
	/// @return Milliseconds since start, wrapping every ~49.7 days, carried on across the counter's own
	///         wrap (`SampleClockMs`). The shell's own arithmetic is unsigned differences throughout, so
	///         the wrap costs one interval, not correctness.
	[[nodiscard]] uint32_t nowMs() const;
	/// @brief The clock `main` times an encoder's acceleration on: the scheduler's seconds (`getSystemTime()`), as
	///        `main`'s `ContinuousEncoder::calcNextKnobSpeed` and `HorizontalMenu::calcNextKnobSpeed` read them, in
	///        milliseconds. The gold knobs are timed by the board instead (`ContinuousEncoder::actionTurns`).
	///        Legacy keeps the two apart, and so does the shell (`UiContext::acceleration_clock_ms`).
	/// @return Milliseconds since the scheduler started; 0 before it has.
	[[nodiscard]] static uint32_t accelerationClockMs();

	/// @brief A MIDI learn offer (a note-on, CC, program change or pitch bend on @p cable) as the shell's event, routed
	///        through the input chain: the input-top scene, then the services, the song view's learn among them.
	/// @param channel The channel or MPE zone. @param data1 The note, CC, program or bend's low byte. @param data2 The
	///        velocity, value or bend's high byte (0 for a program change).
	/// @return Whether a scene or service took it; when none did, the caller's own learn answers it.
	bool route_midi_learn(deluge::ui::shell::UiEvent::Kind kind, deluge::midi::GroupRef from, int32_t channel,
	                      int32_t data1, int32_t data2);

	/// @brief Run one shell tick for @p owner: the screensaver's legacy-side inhibitors, the acceleration clock, the
	///        notice queue while @p owner is the current UI, then `Shell::tick`.
	/// @param now_ms The clock now.
	/// @param owner The `UI` ticking: the guest or a root view. The shell shows the notices while it is the current
	///              UI; under a legacy UI over it they wait on the queue.
	void tick(uint32_t now_ms, const ::UI* owner);
	/// @brief Whether a tick is running now; a stack reset from inside one would pull the stack from under it.
	[[nodiscard]] bool ticking() const { return ticking_; }

	/// @brief The legacy root view whose body is the root scene at the bottom of the stack, or null: the root view
	///        sets it as it opens, and the guest keeps that scene across its own sessions only while that view is
	///        still the root.
	[[nodiscard]] const ::UI* rootHost() const { return root_host_; }
	/// @brief Whether a root view's ticks draw the scenes the notices show (`Shell::set_draws_notice_popups`), and any
	///        tick the notification banner (`Shell::set_draws_notification`); the guest's draw its other notices
	///        always. A differential sets false: the legacy frames it compares drew a root view's popups and console,
	///        and the banner, on a layer of their own, and it compares the popups apart from the frames.
	void setRootNoticePopupsDrawn(bool drawn) { root_notice_popups_drawn_ = drawn; }
	/// @brief Draw the notices' scenes as @p owner's frames do (`setRootNoticePopupsDrawn`): each tick, and as the
	///        guest closes onto the root, whose frames follow before its next tick.
	/// @param owner The guest or a root view.
	void drawNoticePopupsFor(const ::UI* owner) {
		shell_.set_draws_notice_popups(root_notice_popups_drawn_ || owner != root_host_);
		shell_.set_draws_notification(root_notice_popups_drawn_);
	}
	/// @brief Show the notices while no UI is current (a song swap), as legacy's display kept showing its popups over
	///        its last image: the shell draws only its notice scenes over the main panel's last frame
	///        (`Shell::tick_notices`), and the frame goes straight to the panel.
	void showNoticesWithNoUI();
	/// @brief Record @p host as the root scene's root view, or null when none is.
	/// @param host The root view.
	void setRootHost(const ::UI* host) { root_host_ = host; }

	/// @brief Re-arm `TimerName::UI_SPECIFIC` from the shell's own deadline, while @p owner is the current UI.
	///
	/// `UI_SPECIFIC` is the current UI's timer: `UITimerManager::routine` dispatches it to `getCurrentUI()`, so an
	/// arm while something else is current would deliver this shell's tick to a stranger. Called right after `tick`,
	/// because `Shell::next_wake()` is only authoritative immediately after a tick recomputed it. A `std::nullopt`
	/// deadline arms nothing ("sleep until the next input"), except while the lowering holds the SD-routine lock,
	/// whose deferred queue waits on a fact no scene can name, so the shell keeps polling. A slicer load out polls
	/// too (`kShellSlicerPollMs`).
	/// @param now_ms The clock the tick just ran on. @param owner The host that ran it.
	void rearm(uint32_t now_ms, const ::UI* owner);

	/// @brief Whether the application's ui pass lowers the board's input into the shell, rather than legacy's input
	///        handlers feeding it through the current UI.
	[[nodiscard]] static bool passDrivesInput();
	/// @brief Set whether the ui pass lowers the board's input (`passDrivesInput`).
	static void setPassDrivesInput(bool drives);
	/// @brief Ask for a tick at the earliest moment legacy can express.
	///
	/// For every path that changes the shell's state from *outside* a tick: `Shell::next_wake()` is stale there, so
	/// the only correct answer is "soon". Arming earlier than necessary costs one tick; not arming at all freezes the
	/// shell until something else happens to.
	static void armTickSoon();

	/// @name Feeding the shell, as every host does
	/// @{
	/// @brief Feed one decoded board event, stamped with `nowMs()`, after taking up the device's hold time.
	/// @param ev The event.
	void feed(const DelugeInputEvent& ev);
	/// @brief Feed one pad a host claimed, with the reason it claimed it (`Shell::on_host_pad`).
	/// @param x The column. @param y The row. @param velocity 0 is a release.
	/// @param shortcutWithoutShift An audition held over the instrument clip view made the press a shortcut.
	void feedPad(uint8_t x, uint8_t y, int32_t velocity, bool shortcutWithoutShift);
	/// @brief Feed @p detents of @p role's encoder as the board's edges, clamped to what one edge count holds.
	/// @param role The encoder. @param detents Signed detents. @param time_us When the board decoded the turn.
	void feedDetents(deluge::ui::widgets::core::EncoderRole role, int32_t detents, uint64_t time_us = 0);
	/// @}

	/// @brief Run @p visit on each button of the board's matrix: its id and its matrix cell (@p x, @p y), walked row by
	///        row with the cell counted rather than divided out (a press path).
	// TODO(c++26): take std::function_ref<void(deluge::ui::shell::ButtonId, uint8_t, uint8_t)> once the device's
	// libstdc++ provides it (arm-none-eabi GCC 16; 15.2.1 does not).
	template <typename Visit>
	void for_each_matrix_button(Visit&& visit) {
		const deluge::ui::shell::BoardProfile& p = shell().lowering().profile();
		uint8_t x = 0;
		uint8_t y = 0;
		for (const deluge::ui::shell::ButtonId b : p.button_by_matrix) {
			if (b != deluge::ui::shell::ButtonId::None) {
				visit(b, x, y);
			}
			if (++x == p.button_cols) {
				x = 0;
				++y;
			}
		}
	}
	/// @return Whether the hardware holds the button at matrix cell (@p x, @p y) (`Buttons::isButtonPressed`).
	[[nodiscard]] static bool legacy_button_held(uint8_t x, uint8_t y);

	/// @brief Run @p use on the context of an event a legacy root hands a scene by name, outside the shell's input
	///        (the automation view's arranger context on the arranger's sidebar pads): the buttons held as the
	///        hardware holds them, which the lowering does not track under a legacy root, no pads, shift as legacy
	///        reads it, and the clock now.
	/// @return What @p use returns.
	// TODO(c++26): take std::function_ref<deluge::ui::shell::Result(const deluge::ui::shell::UiContext&)> once the
	// device's libstdc++ provides it (arm-none-eabi GCC 16; 15.2.1 does not).
	template <typename Use>
	decltype(auto) with_legacy_context(Use&& use) {
		deluge::ui::shell::ButtonSet held{};
		for_each_matrix_button([&](deluge::ui::shell::ButtonId b, uint8_t x, uint8_t y) {
			if (legacy_button_held(x, y)) {
				held.set(b, true);
			}
		});
		const deluge::ui::widgets::core::PadMask pads{};
		const deluge::ui::shell::UiContext ctx{.held = held,
		                                       .held_pads = pads,
		                                       .shift = legacy_shift_held(),
		                                       .sticky = false,
		                                       .now_ms = nowMs(),
		                                       .profile = shell().lowering().profile()};
		return std::forward<Use>(use)(ctx);
	}

	/// @name Serving what the shell drew to legacy's renderers
	/// @{
	/// @brief Copy the shell's grid into @p image for columns @p x0 to @p x1 and the rows @p whichRows selects.
	/// @param whichRows Bit `y` selects row `y`. @param image Legacy's pad image; null copies nothing.
	/// @param x0 First column. @param x1 One past the last.
	void copyGrid(uint32_t whichRows, deluge::ui::gfx::Color image[][kDisplayWidth + kSideBarWidth], int32_t x0,
	              int32_t x1);
	/// @brief Copy the shell's main OLED page into @p canvas, when the two are the same shape.
	/// @param canvas Legacy's main canvas.
	/// @param only The rectangle to copy, in panel coordinates, leaving the rest of @p canvas as it is; the whole page
	///             when none.
	void copyOled(deluge::hid::display::oled_canvas::Canvas& canvas,
	              std::optional<deluge::ui::gfx::oled::Rect> only = std::nullopt);
	/// @}

private:
	/// @return Whether shift is held as legacy reads it (`Buttons::isShiftButtonPressed`).
	[[nodiscard]] static bool legacy_shift_held();

	/// The milliseconds `nowMs()` counts from the audio-sample counter; a reading moves it on, hence `mutable`.
	mutable SampleClockMs clock_;
	/// Declared before `shell_`, which copies it.
	deluge::ui::shell::ShellConfig config_{.lowering = {.edges_per_detent = deluge::ui::shell::kDelugeEdgesPerDetent},
	                                       .greys_in_send_path = true,
	                                       .frame_ms = deluge::ui::shell::kGraphicsRoutineMs};
	GuestSurfaceSet surfaces_;
	deluge::ui::shell::Shell shell_;
	bool ticking_ = false;
	const ::UI* root_host_ = nullptr;
	/// `setRootNoticePopupsDrawn`.
	bool root_notice_popups_drawn_ = true;
};

/// @brief The firmware's one shell runtime.
/// @return The runtime, built over the scenes' registry and the Deluge board.
[[nodiscard]] ShellRuntime& shellRuntime();

/// @brief A pad's velocity as a scene reads it: the strike's own, or `USE_DEFAULT_VELOCITY` left whole so the
///        instrument's default velocity sounds.
[[nodiscard]] inline uint8_t padVelocity(int32_t velocity) {
	return velocity == USE_DEFAULT_VELOCITY ? static_cast<uint8_t>(USE_DEFAULT_VELOCITY)
	                                        : static_cast<uint8_t>(std::clamp<int32_t>(velocity, 0, 127));
}

/// @brief The pad at (@p x, @p y) pressed at @p velocity, or let go at 0, as one `UiEvent`.
[[nodiscard]] inline deluge::ui::shell::UiEvent padEvent(int32_t x, int32_t y, int32_t velocity) {
	return deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Pad,
	                                  .x = static_cast<uint8_t>(x),
	                                  .y = static_cast<uint8_t>(y),
	                                  .velocity = padVelocity(velocity),
	                                  .on = velocity != 0};
}

/// @brief What a user's write to a lane does while the lane records: with SHIFT held or latched on the shell, it
/// deletes the lane's automation. Every user write the host makes (a knob, a menu, a learned or followed MIDI knob, an
/// expression, the automation editor, a performance pad) reads it at the write, as each read SHIFT there in main.
[[nodiscard]] deluge::project::WhileRecording userWriteWhileRecording();

} // namespace deluge::gui::ui
