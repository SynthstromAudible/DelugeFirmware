#pragma once

/// @file
/// @brief The session and playback's take actions: what a take record put back does to them (edits::TakeActions).

namespace deluge::playback {

/// @brief Installs the session and playback's take actions as what every song's take follower does. The playback
///        handler installs them as it is made, so every build that plays (the device, the host, the harnesses) has
///        them.
void install_take_actions() noexcept;

} // namespace deluge::playback
