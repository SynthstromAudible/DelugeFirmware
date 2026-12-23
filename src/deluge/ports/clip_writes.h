#pragma once

/// @file
/// @brief The host's ClipWrites, built in `deluge/ports/clip_writes.cpp`.

namespace deluge::ui::scenes::bind {
class ClipWrites;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's ClipWrites: the clip edits, applied to the current song.
[[nodiscard]] deluge::ui::scenes::bind::ClipWrites& clip_writes();

} // namespace deluge::ports
