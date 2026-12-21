#pragma once

/// @file
/// @brief The fault and debug area's log channel: fault reports and sanitizer findings.

import deluge.base.log;

namespace deluge::debug {

/// @brief Fault lines: the fault pattern's pointer and commit, sanitizer reports.
using fault_log = deluge::log::Channel<"fault">;

} // namespace deluge::debug
