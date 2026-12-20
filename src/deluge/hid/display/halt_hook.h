#pragma once

/// @file
/// @brief The app's halt hook: what a contract violation, a CPU fault or a Rust panic does once it has reported.

namespace deluge::hid::display {

/// @brief Installs the hook (`deluge::contract::set_hook`): it fades the audio out, draws the pad report and shows
///        the halt screen with the site, the build and the tier, after which the device halts. Call first thing in
///        boot, before anything that can check.
void install_halt_hook();

} // namespace deluge::hid::display
