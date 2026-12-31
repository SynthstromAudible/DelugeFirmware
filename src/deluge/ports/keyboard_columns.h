#pragma once

/// @file
/// @brief The host's `KeyboardColumns`: the model actions of the keyboard's sidebar columns, which the legacy
///        columns call too until they go.

namespace deluge::ui::scenes::bind {
class KeyboardColumns;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The keyboard's sidebar columns' actions (`deluge/ports/keyboard_columns.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::KeyboardColumns& keyboard_columns();

} // namespace deluge::ports
