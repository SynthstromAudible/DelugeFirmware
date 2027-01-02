#pragma once

/// @file
/// @brief The buttons and SHIFT a spec holds in the shell's lowering, which the ports read as the board's.

#include "app/app.h"
#include "app/composition.h"

import std.compat;
import deluge.ui.shell.input_lowering;
import deluge.ui.shell.profile;

namespace deluge::ui::scenes::spec {

/// @brief Hold @p button in the shell's lowering (@p on), or let it go, with no event: what the ports read as held.
inline void board_hold(deluge::ui::shell::ButtonId button, bool on) {
	deluge::app::application().shell().lowering().note_routed_button(button, on, 0);
}

/// @brief Hold SHIFT in the shell's lowering (@p on), or let it go unstuck, with no event.
inline void board_shift(bool on) {
	deluge::app::application().shell().lowering().seed_shift(on, false, 0);
}

/// @return Whether the shell's lowering holds or latches SHIFT.
inline bool board_shift_held() {
	return deluge::app::application().shell().lowering().shift();
}

/// @brief Hold @p button in the shell's lowering for a spec's lifetime, with no event: what the ports read as held.
struct BoardHeld {
	deluge::ui::shell::ButtonId button;
	explicit BoardHeld(deluge::ui::shell::ButtonId b) : button(b) {
		deluge::app::application().shell().lowering().note_routed_button(button, true, 0);
	}
	~BoardHeld() { deluge::app::application().shell().lowering().note_routed_button(button, false, 0); }
	BoardHeld(const BoardHeld&) = delete;
	BoardHeld& operator=(const BoardHeld&) = delete;
};

/// @brief Hold SHIFT in the shell's lowering for a spec's lifetime, and let go of it, unstuck, however it ends.
struct BoardShift {
	BoardShift() { deluge::app::application().shell().lowering().seed_shift(true, false, 0); }
	~BoardShift() { deluge::app::application().shell().lowering().seed_shift(false, false, 0); }
	BoardShift(const BoardShift&) = delete;
	BoardShift& operator=(const BoardShift&) = delete;
};

} // namespace deluge::ui::scenes::spec
