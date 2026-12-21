#pragma once

/// @file
/// @brief The model area's log channel: song, clip, instrument and edit lines.

import deluge.base.log;

namespace deluge::model {

/// @brief Model lines: songs, clips, instruments, params and edits; refused edits at info.
using model_log = deluge::log::Channel<"model">;

} // namespace deluge::model
