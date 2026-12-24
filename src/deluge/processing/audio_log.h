#pragma once

/// @file
/// @brief The audio area's log channel: the engine, sounds and their voices.

import deluge.base.log;

namespace deluge::audio {

/// @brief Audio lines: the engine, sounds and voices. Render-tier calls stay at debug.
using audio_log = deluge::log::Channel<"audio">;

} // namespace deluge::audio
