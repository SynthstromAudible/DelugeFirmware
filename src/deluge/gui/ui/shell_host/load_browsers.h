#pragma once

/// @file
/// @brief The menu context the MIDI device definition browser reads the current clip's track through.

#include "ui/scenes/menu/context.h"
#include <cstdint>

namespace deluge::gui::shell_host {

/// @return The menu context the MIDI device definition browser reads the current clip's track through: the one the
///         track's menu would open with.
[[nodiscard]] deluge::ui::scenes::menu::MenuContext midi_device_load_context();

} // namespace deluge::gui::shell_host
