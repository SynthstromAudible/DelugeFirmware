#pragma once

/// @file
/// @brief The host's `KeyboardColumns`: the model actions of the keyboard's sidebar columns, moved here out of the
///        legacy columns, which call them too until they go.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class KeyboardColumns;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The keyboard's sidebar columns' actions (`shell_host/keyboard_columns.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::KeyboardColumns& keyboard_columns();

} // namespace deluge::gui::shell_host
