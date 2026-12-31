#pragma once

/// @file
/// @brief The host's Transport, built in `deluge/ports/transport.cpp`.

namespace deluge::ui::scenes::bind {
class Transport;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's Transport: playback, the clocks, recording and the metronome from `playbackHandler`, what undo
///        allows from `actionLogger`, and the current song's pending overdubs.
[[nodiscard]] const deluge::ui::scenes::bind::Transport& transport();

} // namespace deluge::ports
