#pragma once

/// @file
/// @brief The runtime's log channel: the main loop, its jobs and the hardware it polls.

import deluge.base.log;

namespace deluge {

/// @brief Runtime lines: the main loop, its job report, and the PIC, headphone and mic states it polls.
using runtime_log = deluge::log::Channel<"runtime">;

} // namespace deluge
