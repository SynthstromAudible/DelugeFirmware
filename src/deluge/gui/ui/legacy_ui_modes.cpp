#include "gui/ui/legacy_ui_modes.h"

#include "gui/ui/ui.h"

import std.compat;

namespace deluge::gui::ui {

void publish_ui_mode(uint32_t mode, bool on) {
	if (on) {
		enterUIMode(mode);
	}
	else {
		exitUIMode(mode);
	}
}

void set_ui_mode(uint32_t mode) {
	currentUIMode = mode;
}

bool ui_mode_held(uint32_t mode) {
	return isUIModeActive(mode);
}

bool ui_mode_is(uint32_t mode) {
	return currentUIMode == mode;
}

} // namespace deluge::gui::ui
