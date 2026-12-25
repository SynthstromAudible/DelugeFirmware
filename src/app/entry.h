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

namespace deluge::app {

/// @brief Add the ui pass to the app loop as its "ui" job, woken by input and the encoders, and give the board's input
///        to the shell: the root views' claims and knob presentation run in its routing.
void register_ui_job();

/// @brief Leave input to legacy's handlers again, for a test that drives the legacy UIs' input handlers itself: they
///        feed the shell and run the root views' claims and the buttons' tail.
void hand_input_to_legacy();

} // namespace deluge::app
#endif
