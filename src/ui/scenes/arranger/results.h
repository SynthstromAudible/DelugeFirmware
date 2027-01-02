#pragma once

/// @file
/// @brief The arranger scene's own: the results its handlers answer with. Not for other scenes.

import deluge.ui.shell.scene;

namespace deluge::ui::scenes::arranger::detail {

/// @brief The event taken, nothing to draw again.
[[nodiscard]] inline shell::Result handled() {
	shell::Result r;
	r.handled = true;
	return r;
}

/// @brief The event taken, every surface drawn again.
[[nodiscard]] inline shell::Result repaint() {
	shell::Result r = handled();
	(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	return r;
}

} // namespace deluge::ui::scenes::arranger::detail
