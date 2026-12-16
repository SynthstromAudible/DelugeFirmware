#pragma once

/// @file
/// @brief The host's TransportActions, built in `shell_host/transport_actions.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class TransportActions;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's TransportActions: each the call the legacy buttons make, popups included.
[[nodiscard]] deluge::ui::scenes::bind::TransportActions& transport_actions();

} // namespace deluge::gui::shell_host
