#pragma once

/// @file
/// @brief The shell host's entry points that `shell_host/knob_holds.cpp` defines.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class KnobHolds;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The gold knobs' centre holds, on the board's encoders.
[[nodiscard]] deluge::ui::scenes::bind::KnobHolds& knob_holds();

} // namespace deluge::gui::shell_host
