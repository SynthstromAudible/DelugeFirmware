#pragma once

/// @file
/// @brief The host's ViewActions, built in `deluge/ports/view_actions.cpp`.

namespace deluge::ui::scenes::bind {
class ViewActions;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's ViewActions: each the call the legacy opener it names makes on the root view.
[[nodiscard]] deluge::ui::scenes::bind::ViewActions& view_actions();

} // namespace deluge::ports
