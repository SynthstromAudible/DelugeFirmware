#pragma once

/// @file
/// @brief The shell host's entry points that `shell_host/control_facts.cpp` defines.

#include <cstdint>

namespace deluge::ui::controls {
class Facts;
} // namespace deluge::ui::controls

namespace deluge::gui::shell_host {

/// @brief The host's controls::Facts: the knobs' reads.
[[nodiscard]] const deluge::ui::controls::Facts& control_facts();

} // namespace deluge::gui::shell_host
