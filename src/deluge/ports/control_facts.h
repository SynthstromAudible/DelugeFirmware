#pragma once

/// @file
/// @brief The shell host's entry points that `ports/control_facts.cpp` defines.

namespace deluge::ui::controls {
class Facts;
} // namespace deluge::ui::controls

namespace deluge::ports {

/// @brief The host's controls::Facts: the knobs' reads.
[[nodiscard]] const deluge::ui::controls::Facts& control_facts();

} // namespace deluge::ports
