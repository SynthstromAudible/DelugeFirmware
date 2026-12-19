#include "gui/ui/legacy_ui_modes.h"

#include "gui/ui/ui.h"
#include "hid/led/indicator_leds.h"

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

void end_save_load_hold() {
	const bool save = currentUIMode == UI_MODE_HOLDING_SAVE_BUTTON;
	currentUIMode = UI_MODE_NONE;
	indicator_leds::setLedState(save ? IndicatorLED::SAVE : IndicatorLED::LOAD, false);
}

void end_save_hold() {
	currentUIMode = UI_MODE_NONE;
	indicator_leds::setLedState(IndicatorLED::SAVE, false);
}

bool clip_minder_current() {
	return getCurrentUI()->toClipMinder() != nullptr;
}

} // namespace deluge::gui::ui
