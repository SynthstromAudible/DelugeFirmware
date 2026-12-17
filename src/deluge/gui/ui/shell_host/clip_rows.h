#pragma once

/// @file
/// @brief The host's `ClipRowFacts`: what an instrument clip's rows show on the main pads, read from the song.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class ClipRowFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief What an instrument clip's rows show on the main pads (`shell_host/clip_rows.cpp`).
[[nodiscard]] const deluge::ui::scenes::bind::ClipRowFacts& clip_row_facts();

} // namespace deluge::gui::shell_host
