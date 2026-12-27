#pragma once

/// @file
/// @brief The ui pass's entry for a scheduler: run it, and when to run it again.

#include <stdint.h> // NOLINT(modernize-deprecated-headers): C reads this header too

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Run the application's ui pass on the clock @p now_ms.
/// @return Milliseconds until it wants running again; 0 to wait for input.
uint32_t deluge_app_ui_pass(uint32_t now_ms);

#ifdef __cplusplus
}

#include "runtime/app_loop.h" // JobId

import std;

namespace deluge::app {

/// @brief Add the ui pass to the app loop as its "ui" job, woken by input and the encoders, and give the board's input
///        to the shell: the root views' claims and knob presentation run in its routing.
void register_ui_job();

/// @brief Add the "ui tick" job to the app loop, after the jobs that settle what a tick reads of the input it follows:
///        each run serves the UI timers that are due, then the shell's wake, then the graphics routine, as legacy's
///        timer job did, so a run woken for any one serves all that are due.
/// @return The job, for the UI timers to ask for its runs.
deluge::runtime::JobId register_ui_tick_job();

/// @brief Run the hosts' graphics routine @p in_ms from now, then every frame period: boot starts it once the first
///        input has been read.
void start_graphics_routine(uint32_t in_ms);

/// @brief Give the board's input to the shell through the ui pass, as the firmware runs: the pass's tick asks for the
///        ui tick, the root views' claims and knob presentation run in the shell's routing, and the global controls
///        run the buttons' tail. `register_ui_job` does this; a spec that drives the board does it for its run.
void take_input_from_board();

/// @brief One run of the "ui tick" job's work, without asking for the next: the UI timers that are due, the shell's
///        wake if due, the graphics routine if its frame is due.
/// @return The audio sample the next wake or frame falls due after; none when neither is set.
std::optional<uint32_t> tick_ui();

/// @brief Leave input to legacy's handlers again, for a test that drives the legacy UIs' input handlers itself: they
///        feed the shell and run the root views' claims and the buttons' tail.
void hand_input_to_legacy();

} // namespace deluge::app
#endif
