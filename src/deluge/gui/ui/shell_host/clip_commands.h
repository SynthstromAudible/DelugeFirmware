#pragma once

/// @file
/// @brief The host's ClipCommands: each command resolved from its clip's or row's address and run on the song, so both
///        clip views' pad, button and encoder arms run this one body.
///
/// The clip screen's own movements a command asks for stay the clip root's (`instrument_clip_root.h`): its zoom and the
/// menu note editors' entries.

namespace deluge::ui::scenes::bind {
class ClipCommands;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The clip screen's commands beyond the clip edits (`shell_host/clip_commands.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ClipCommands& clip_commands();

} // namespace deluge::gui::shell_host
