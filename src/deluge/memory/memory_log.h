#pragma once

/// @file
/// @brief The memory reports' log channel, which tools/device_check.py reports from (tools/device_events.py lists the
/// events).

import deluge.base.log;

namespace deluge::memory {

/// @brief The memory reports' events: MEM, the heaps' and the stack's sizes and low-water marks, and STACK, each new
/// closest approach the stack guard measures. STACK is at the debug level, so the channel compiles debug in.
using memory_log = deluge::log::Channel<"memory", deluge::log::Level::Debug>;

} // namespace deluge::memory
