#pragma once

/// @file
/// @brief The host's `ClipNotes`: a scene's pad notes on the current song's clips, sounded and recorded through the
///        live-note entry, with what legacy's keyboard did around each note.

namespace deluge::ui::scenes::bind {
class ClipNotes;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The keyboard's note-play port (`deluge/ports/clip_notes.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ClipNotes& clip_notes();

} // namespace deluge::ports
