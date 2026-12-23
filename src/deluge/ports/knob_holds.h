#pragma once

/// @file
/// @brief The shell host's entry points that `deluge/ports/knob_holds.cpp` defines.

namespace deluge::ui::scenes::bind {
class KnobHolds;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The gold knobs' centre holds, on the board's encoders.
[[nodiscard]] deluge::ui::scenes::bind::KnobHolds& knob_holds();

} // namespace deluge::ports
