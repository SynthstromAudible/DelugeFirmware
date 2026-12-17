#pragma once

/// @file
/// @brief The host's PlayedAutomation, built in `shell_host/played_automation.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class PlayedAutomation;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's PlayedAutomation: the automation editor, the root's knob indicators and the sound menu.
[[nodiscard]] deluge::ui::scenes::bind::PlayedAutomation& played_automation();

} // namespace deluge::gui::shell_host
