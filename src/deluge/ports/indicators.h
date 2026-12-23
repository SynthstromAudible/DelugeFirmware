#pragma once

/// @file
/// @brief The host's Indicators, built in `deluge/ports/indicators.cpp`.

namespace deluge::ui::scenes::bind {
class Indicators;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's Indicators: the pads' tick squares, through `PadLEDs`.
[[nodiscard]] deluge::ui::scenes::bind::Indicators& indicators();

} // namespace deluge::ports
