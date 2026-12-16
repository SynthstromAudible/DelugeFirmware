#pragma once

/// @file
/// @brief The host's ClipCommands: each command resolved from its clip's or row's address and run on the song, so both
///        clip views' pad, button and encoder arms run this one body.
///
/// The clip screen's own movements a command asks for stay the clip root's (`instrument_clip_root.h`): its zoom and the
/// menu note editors' entries.

#include "project/note_params.h"
#include <cstdint>

namespace deluge::project {
struct ClipAddress;
struct NoteRowAddress;
} // namespace deluge::project

namespace deluge::ui::scenes::bind {
class ClipCommands;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The clip screen's commands beyond the clip edits (`shell_host/clip_commands.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ClipCommands& clip_commands();

/// @brief Send the functions below to @p commands instead of `clip_commands()`, for specs, which record what the
///        automation view asks. Nothing outside a spec calls this.
/// @param commands The commands, or null to put the host's back.
void route_clip_commands(deluge::ui::scenes::bind::ClipCommands* commands);

/// @name The automation view's clip-screen commands, through `clip_commands()`
/// @{

bool transpose_clip_key(project::ClipAddress clip, int32_t offset);

bool save_kit_row(project::NoteRowAddress row);

void learn_mute_pad(project::RowAddress row, bool on);

void learn_audition_pad(project::RowAddress row, bool on);

bool stop_quantize(project::ClipAddress clip);

bool double_clip_length(project::ClipAddress clip);

/// @}

} // namespace deluge::gui::shell_host
