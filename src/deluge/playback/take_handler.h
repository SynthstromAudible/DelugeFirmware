#pragma once

/// @file
/// @brief The session and playback's take handler: what a step's take facts do on undo and redo.

namespace deluge::playback {

/// @brief Installs the session and playback's take handler as the one steps hand their facts to. The playback handler
///        installs it as it is made, so every build that plays (the device, the host, the harnesses) has it.
void install_take_handler() noexcept;

} // namespace deluge::playback
