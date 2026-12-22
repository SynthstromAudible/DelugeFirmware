#pragma once

/// @file
/// @brief The playback area's log channel: the transport, the playhead and the sequencer.

import deluge.base.log;

namespace deluge::playback {

/// @brief Playback lines: transport, playhead and sequencer.
using playback_log = deluge::log::Channel<"playback">;

} // namespace deluge::playback
