#pragma once

/// @file
/// @brief The MIDI area's log channel: devices, sysex and the MIDI follow and learn paths.

import deluge.base.log;

namespace deluge::midi {

/// @brief MIDI lines: devices, sysex, MIDI follow and learn.
using midi_log = deluge::log::Channel<"midi">;

} // namespace deluge::midi
