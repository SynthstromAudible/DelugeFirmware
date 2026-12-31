#pragma once

/// @file
/// @brief The host's PlayedAutomation, built in `deluge/ports/played_automation.cpp`.

namespace deluge::ui::scenes::bind {
class PlayedAutomation;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's PlayedAutomation: the automation editor, the root's knob indicators and the sound menu.
[[nodiscard]] deluge::ui::scenes::bind::PlayedAutomation& played_automation();

} // namespace deluge::ports
