#pragma once

/// @file
/// @brief The host's half of the automation view's steps (`deluge/ports/automation_root.cpp`).

namespace deluge::ui::scenes::bind {
class AutomationRoot;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The automation view's steps on the host's state.
[[nodiscard]] deluge::ui::scenes::bind::AutomationRoot& automation_root();

} // namespace deluge::ports
