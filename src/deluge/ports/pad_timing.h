#pragma once

/// @file
/// @brief The pads' timing the device ports step and set: the app's own (`deluge::app::PadTiming`), installed at its
///        construction. With none installed, a step does nothing and answers what the pads start at.

import std.compat;

namespace deluge::app {
class PadTiming;
}

namespace deluge::ports::pad_timing {

/// @brief The timing the ports step and set; null for none.
void install(deluge::app::PadTiming* timing);

/// @return The timing installed; null for none.
[[nodiscard]] deluge::app::PadTiming* installed();

} // namespace deluge::ports::pad_timing
