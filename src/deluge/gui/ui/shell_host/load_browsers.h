#pragma once

/// @file
/// @brief The preset load browser, opened as the load browser scene through the guest. See `gui/ui/load_browsers.h`.

#include "ui/scenes/menu/context.h"
#include <cstdint>

namespace deluge::gui::shell_host {

/// @return The menu context the MIDI device definition browser reads the current clip's track through: the one the
///         track's menu would open with.
[[nodiscard]] deluge::ui::scenes::menu::MenuContext midi_device_load_context();

} // namespace deluge::gui::shell_host
