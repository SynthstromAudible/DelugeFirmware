#pragma once

/// @file
/// @brief The host's ViewLeds: the root view's answers for the AFFECT ENTIRE, CLIP and SESSION LEDs, read off the
///        legacy views as main's `View::setModLedStates` (`origin/main:src/deluge/gui/views/view.cpp`) reads them.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class ViewLeds;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The root view's answers for the AFFECT ENTIRE, CLIP and SESSION LEDs.
[[nodiscard]] deluge::ui::scenes::bind::ViewLeds& view_leds();

} // namespace deluge::gui::shell_host
