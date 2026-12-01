/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "io/midi/midi_device.h"
#include "modulation/params/param_descriptor.h"

namespace deluge::gui {

class MenuItemWithCCLearning {
public:
	MenuItemWithCCLearning() = default;

	virtual ParamDescriptor getLearningThing() = 0;
	void unlearnAction();
	[[nodiscard]] bool allowsLearnMode() const { return true; }
	void learnKnob(MIDICable* cable, int32_t whichKnob, int32_t modKnobMode, int32_t midiChannel);
};

} // namespace deluge::gui

using deluge::gui::MenuItemWithCCLearning;
