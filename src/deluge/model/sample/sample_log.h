#pragma once

/// @file
/// @brief The sample area's log channel: sample loading, pitch detection and the voices that play samples.

import deluge.base.log;

namespace deluge::sample {

/// @brief Sample lines: loading, pitch detection and sample voices.
using sample_log = deluge::log::Channel<"sample">;

} // namespace deluge::sample
