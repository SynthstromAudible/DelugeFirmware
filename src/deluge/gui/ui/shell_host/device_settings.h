#pragma once

/// @file
/// @brief The host's DeviceSettings, built in `shell_host/device_settings.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class DeviceSettings;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's DeviceSettings: the device's own settings where it keeps them (the flash settings, the pad
///        controller's play cursor), each stored with the side effects its menu item has. Nothing is saved on a write.
[[nodiscard]] deluge::ui::scenes::bind::DeviceSettings& device_settings();

} // namespace deluge::gui::shell_host
