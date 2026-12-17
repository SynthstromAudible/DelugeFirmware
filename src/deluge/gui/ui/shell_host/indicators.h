#pragma once

/// @file
/// @brief The host's Indicators, built in `shell_host/indicators.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class Indicators;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's Indicators: the pads' tick squares, through `PadLEDs`.
[[nodiscard]] deluge::ui::scenes::bind::Indicators& indicators();

} // namespace deluge::gui::shell_host
