#pragma once

/// @file
/// @brief The host's SoundWrites, built in `shell_host/sound_writes.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class SoundWrites;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's SoundWrites: the sound's source edits, applied to the current song.
[[nodiscard]] deluge::ui::scenes::bind::SoundWrites& sound_writes();

} // namespace deluge::gui::shell_host
