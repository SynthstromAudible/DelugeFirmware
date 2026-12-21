#pragma once

/// @file
/// @brief The utility area's log channel.

import deluge.base.log;

namespace deluge {

/// @brief Utility lines. The alias sits in `deluge`, not `deluge::util`, so it doesn't hide `::util` in files that
/// include it.
using util_log = deluge::log::Channel<"util">;

} // namespace deluge
