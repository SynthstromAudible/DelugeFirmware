#pragma once

/// @file
/// @brief The debug tools' log channel: what the MIDI debug cable and the developer sysex commands say they did.

import deluge.base.log;

namespace deluge::debug {

/// @brief The debug tools' events: EVENTS-DRAIN when the MIDI debug cable starts or stops draining the event ring.
using debug_log = deluge::log::Channel<"debug", deluge::log::Level::Info>;

} // namespace deluge::debug
