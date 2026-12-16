#pragma once

/// @file
/// @brief The host's Transport, built in `shell_host/transport.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class Transport;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's Transport: playback, the clocks, recording and the metronome from `playbackHandler`, what undo
///        allows from `actionLogger`, and the current song's pending overdubs.
[[nodiscard]] const deluge::ui::scenes::bind::Transport& transport();

} // namespace deluge::gui::shell_host
