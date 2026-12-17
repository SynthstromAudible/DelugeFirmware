#pragma once

/// @file
/// @brief The host's DeviceActions, built in `shell_host/device_actions.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class DeviceActions;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's DeviceActions: the device's own actions, each the legacy call it names.
[[nodiscard]] deluge::ui::scenes::bind::DeviceActions& device_actions();

} // namespace deluge::gui::shell_host
