#pragma once

/// @file
/// @brief The DSP benchmark's log channel: its results, metadata and errors, which tools/dsp_bench.py reads as events
/// (tools/device_events.py lists them).

import deluge.base.log;

namespace deluge::bench {

/// @brief The DSP benchmark's events: BENCH, BENCH-INFO, BENCH-DONE and BENCH-ERROR.
using bench_log = deluge::log::Channel<"bench", deluge::log::Level::Info>;

} // namespace deluge::bench
