#pragma once

/// @file
/// @brief The host's Indicators, built in `deluge/ports/indicators.cpp`.

namespace deluge::ui::scenes::bind {
class Indicators;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's Indicators: an output type change's LEDs, on the shell's knobs.
[[nodiscard]] deluge::ui::scenes::bind::Indicators& indicators();

} // namespace deluge::ports
