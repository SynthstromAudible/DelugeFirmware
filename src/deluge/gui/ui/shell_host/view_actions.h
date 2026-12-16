#pragma once

/// @file
/// @brief The host's ViewActions, built in `shell_host/view_actions.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class ViewActions;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's ViewActions: each the call the legacy opener it names makes on the root view.
[[nodiscard]] deluge::ui::scenes::bind::ViewActions& view_actions();

} // namespace deluge::gui::shell_host
