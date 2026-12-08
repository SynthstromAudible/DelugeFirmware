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

#pragma once

#include "gui/ui/ui.h"
#include "hid/button.h"

/// Settings > Pads > Mic velocity > Calibrate speakers: with speakers on the line outputs, plays a short burst of noise
/// through them and finds how far away they are, so mic velocity can take their sound out of the mic. Shows the
/// result and goes back to the menu; BACK cancels.
namespace deluge::gui {

class MicVelocitySpeakers final : public UI {
public:
	MicVelocitySpeakers() { oledShowsUIUnderneath = false; }

	bool opened() override;
	ActionResult buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) override;
	void graphicsRoutine() override;
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override;
	UIType getUIType() override { return UIType::MIC_VELOCITY; }

private:
	void leave();
};

extern MicVelocitySpeakers micVelocitySpeakers;

} // namespace deluge::gui

using deluge::gui::MicVelocitySpeakers;
using deluge::gui::micVelocitySpeakers;
