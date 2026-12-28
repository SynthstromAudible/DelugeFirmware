#pragma once

/// @file
/// @brief Input to the instrument clip root as the board delivers it: each pad, button and turn goes in as a board
/// event
///        through the app's ui pass, and the tick it asks for runs before the step returns, so a gesture's effect is
///        there to read.

#include "gui/ui/root_ui.h"
#include "gui/ui/shell_runtime.h"
#include "libdeluge/control_surface.h"
#include "support/shell_drive.h"
#include "ui/scenes/root_kinds.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include <cstdint>

namespace deluge::ui::test::root_input {

/// @brief A tick asked for, then a few milliseconds of the ui tick: the scene takes what came in, draws, and a press's
///        view or UI change opens over it.
inline void tick() {
	deluge::gui::ui::ShellRuntime::armTickSoon(); // a tick due whether or not the shell asked for one
	deluge::test::ShellDrive drive;
	drive.run(deluge::test::ShellDrive::kSettleMs);
}

/// @brief Open the instrument clip root on the current clip and tick it, so the scene holds the clip.
inline void open() {
	change_root(deluge::ui::scenes::root_kind::kInstrumentClip);
	tick();
}

/// @brief A pad strike at @p velocity, or its release at 0.
inline void pad(int32_t x, int32_t y, int32_t velocity) {
	deluge::test::ShellDrive drive;
	drive.pad(static_cast<uint8_t>(x), static_cast<uint8_t>(y), static_cast<uint8_t>(velocity));
}

/// @brief A button press or release.
inline void button(deluge::ui::shell::ButtonId b, bool on) {
	deluge::test::ShellDrive drive;
	drive.button(b, on);
}

/// @brief A vertical turn of @p offset detents.
inline void vertical(int32_t offset) {
	deluge::test::ShellDrive drive;
	drive.turn(deluge::ui::widgets::core::EncoderRole::Vertical, offset);
}

/// @brief Every hand off the board: the board's "no presses" report, which releases whatever the shell still holds, as
///        the device's safety net does. For an example's end, so a press it left held does not reach the next.
inline void let_go() {
	deluge::test::ShellDrive drive;
	host_script_push_event(DELUGE_EVENT_NO_PRESSES, 0, 0, 0);
	drive.step();
}

/// @brief A turn of gold knob @p which (0 the lower, 1 the upper) by @p offset.
inline void gold(int32_t which, int32_t offset) {
	deluge::test::ShellDrive drive;
	drive.turn(which == 0 ? deluge::ui::widgets::core::EncoderRole::GoldLower
	                      : deluge::ui::widgets::core::EncoderRole::GoldUpper,
	           offset);
}

/// @brief A select turn of @p offset detents.
inline void select(int32_t offset) {
	deluge::test::ShellDrive drive;
	drive.turn(deluge::ui::widgets::core::EncoderRole::Select, offset);
}

/// @brief A horizontal turn of @p offset detents.
inline void horizontal(int32_t offset) {
	deluge::test::ShellDrive drive;
	drive.turn(deluge::ui::widgets::core::EncoderRole::Horizontal, offset);
}

} // namespace deluge::ui::test::root_input
