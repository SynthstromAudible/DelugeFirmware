#pragma once
/// @file
/// @brief A clip's legacy keyboard state (`InstrumentClip::keyboardState`) as `project::KeyboardState` and back, field
///        for field: what the keyboard's ports hand the scene while the legacy keyboard still keeps the clip's state.

#include "gui/ui/keyboard/state_data.h"
#include "project/keyboard_state.h"

namespace deluge::gui::ui::keyboard {

/// @brief The plain form of @p state.
project::KeyboardState to_project(const KeyboardState& state);
/// @brief Write @p plain into @p state, its columns pointed at the functions @p plain names.
void from_project(const project::KeyboardState& plain, KeyboardState& state);

/// @brief The two conversions' access to the columns' kept fields.
struct KeyboardStateBridge {
	static project::KeyboardState read(const KeyboardState& state);
	static void write(const project::KeyboardState& plain, KeyboardState& state);
};

} // namespace deluge::gui::ui::keyboard
