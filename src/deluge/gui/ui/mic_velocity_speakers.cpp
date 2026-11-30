/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "gui/ui/mic_velocity_speakers.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/mic_velocity/mic_velocity.h"
#include "lib/printf.h" // IWYU pragma: keep (snprintf without newlib stdio)
#include "processing/engines/audio_engine.h"

using namespace deluge;
using mic_velocity::SpeakerCalibration;

namespace deluge::gui {

MicVelocitySpeakers micVelocitySpeakers{};

bool MicVelocitySpeakers::opened() {
	if (!mic_velocity::micAvailable()) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_UNPLUG_MIC_AND_LINE_IN));
		return false;
	}
	if (!AudioEngine::lineOutPluggedIn) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_SPEAKERS_ON_LINE_OUT));
		return false;
	}
	mic_velocity::startSpeakerCalibration();
	if (display->haveOLED()) {
		renderUIsForOled();
	}
	else {
		display->setText(l10n::get(l10n::String::STRING_FOR_LISTENING));
	}
	return true;
}

void MicVelocitySpeakers::leave() {
	mic_velocity::stopSpeakerCalibration();
	close();
}

void MicVelocitySpeakers::graphicsRoutine() {
	switch (mic_velocity::speakerCalibration()) {
	case SpeakerCalibration::FOUND: {
		char text[32];
		snprintf(text, sizeof(text), "%s %d ms", l10n::get(l10n::String::STRING_FOR_SPEAKERS),
		         static_cast<int>(mic_velocity::lineOutDelayMs()));
		display->displayPopup(display->haveOLED() ? text : l10n::get(l10n::String::STRING_FOR_CALIBRATED));
		leave();
		break;
	}
	case SpeakerCalibration::NOT_FOUND:
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_NO_SPEAKERS_HEARD));
		leave();
		break;
	default:
		break;
	}
}

ActionResult MicVelocitySpeakers::buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	if (on && b == deluge::hid::button::BACK) {
		leave(); // Cancelled: the delay found before stays
	}
	return ActionResult::DEALT_WITH;
}

void MicVelocitySpeakers::renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	canvas.drawScreenTitle(l10n::get(l10n::String::STRING_FOR_MIC_VELOCITY));
	canvas.drawString(l10n::get(l10n::String::STRING_FOR_LISTENING), 0, OLED_MAIN_TOPMOST_PIXEL + 14, kTextSpacingX,
	                  kTextSpacingY);
}

} // namespace deluge::gui
