#pragma once

/// @file
/// @brief The host's `ClipNotes`: a scene's pad notes on the current song's clips, sounded and recorded through the
///        live-note entry, with what legacy's keyboard did around each note.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class ClipNotes;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The keyboard's note-play port (`shell_host/clip_notes.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ClipNotes& clip_notes();

} // namespace deluge::gui::shell_host
