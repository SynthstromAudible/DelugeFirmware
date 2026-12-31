#pragma once

/// @file
/// @brief The host's half of the root views' steps (`deluge/ports/root_steps.cpp`).

namespace deluge::ui::scenes::bind {
class RootSteps;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The root views' steps on the host's state.
[[nodiscard]] deluge::ui::scenes::bind::RootSteps& root_steps();

} // namespace deluge::ports
