#pragma once

/// @file
/// @brief The host's ClipWrites, built in `shell_host/clip_writes.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class ClipWrites;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's ClipWrites: the clip edits, applied to the current song.
[[nodiscard]] deluge::ui::scenes::bind::ClipWrites& clip_writes();

} // namespace deluge::gui::shell_host
