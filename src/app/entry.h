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

/// @brief Add the "pending UI" job to the app loop, every 20 ms: the notices and facts the engines raised, drained,
/// then
///        a whole-screen redraw asked for (`ports::view::redraw_screen`) told to the root view, while the pads' output
///        has room for two whole redraws.
void register_pending_ui_job();

/// @brief A whole-screen redraw asked for (`ports::view::redraw_screen`), told to the root view while it is the current
///        host; the ask is spent either way.
void tell_screen_redraw();

/// @brief Add the "ui tick" job to the app loop, after the jobs that settle what a tick reads of the input it follows:
///        each run serves the UI timers that are due, then the shell's wake, then the graphics routine, as legacy's
///        timer job did, so a run woken for any one serves all that are due.
/// @return The job, for the UI timers to ask for its runs.
deluge::runtime::JobId register_ui_tick_job();

/// @brief Run the hosts' graphics routine @p in_ms from now, then every frame period: boot starts it once the first
///        input has been read.
void start_graphics_routine(uint32_t in_ms);

/// @brief One run of the "ui tick" job's work, without asking for the next: the UI timers that are due, the shell's
///        wake if due, the graphics routine if its frame is due.
/// @return The audio sample the next wake or frame falls due after; none when neither is set.
std::optional<uint32_t> tick_ui();

} // namespace deluge::app
#endif
