#pragma once

/// @file
/// @brief The buttons and SHIFT a spec holds in the shell's lowering, which the ports read as the board's.

#include "app/app.h"
#include "app/composition.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/profile.h"

import std.compat;

namespace deluge::ui::scenes::spec {

/// @brief Hold @p button in the shell's lowering for a spec's lifetime, with no event: what the ports read as held.
struct BoardHeld {
	deluge::ui::shell::ButtonId button;
	explicit BoardHeld(deluge::ui::shell::ButtonId b) : button(b) {
		deluge::app::legacy_app().shell().lowering().note_routed_button(button, true, 0);
	}
	~BoardHeld() { deluge::app::legacy_app().shell().lowering().note_routed_button(button, false, 0); }
	BoardHeld(const BoardHeld&) = delete;
	BoardHeld& operator=(const BoardHeld&) = delete;
};

/// @brief Hold SHIFT in the shell's lowering for a spec's lifetime, and let go of it, unstuck, however it ends.
struct BoardShift {
	BoardShift() { deluge::app::legacy_app().shell().lowering().seed_shift(true, false, 0); }
	~BoardShift() { deluge::app::legacy_app().shell().lowering().seed_shift(false, false, 0); }
	BoardShift(const BoardShift&) = delete;
	BoardShift& operator=(const BoardShift&) = delete;
};

} // namespace deluge::ui::scenes::spec
