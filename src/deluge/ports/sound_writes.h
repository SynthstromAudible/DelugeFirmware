#pragma once

/// @file
/// @brief The host's SoundWrites, built in `deluge/ports/sound_writes.cpp`.

namespace deluge::ui::scenes::bind {
class SoundWrites;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's SoundWrites: the sound's source edits, applied to the current song.
[[nodiscard]] deluge::ui::scenes::bind::SoundWrites& sound_writes();

} // namespace deluge::ports
