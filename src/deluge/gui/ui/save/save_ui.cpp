/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "gui/ui/save/save_ui.h"
#include "definitions_cxx.hpp"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "storage/file_item.h"

using namespace deluge;

bool SaveUI::currentFolderIsEmpty;

SaveUI::SaveUI() {
	mayDefaultToBrandNewNameOnEntry = true;
}

bool SaveUI::opened() {
	Error error = beginSlotSession(true, true);
	if (error != Error::NONE) {
		display->displayError(error);
		return false;
	}

	PadLEDs::clearSideBar();
	return true;
}

void SaveUI::focusRegained() {
	indicator_leds::blinkLed(IndicatorLED::SAVE);
	return SlotBrowser::focusRegained();
}

void SaveUI::enterKeyPress() {
	// A folder is entered; a file is the save browsers' to write, and none derives from this one.
	FileItem* currentFileItem = getCurrentFileItem();
	if (currentFileItem && currentFileItem->isFolder) {
		goIntoFolder(currentFileItem->filename.c_str());
	}
}

std::string SaveUI::getSaveFilePath() {
	return currentDir + "/" + enteredText + ".XML";
}

ActionResult SaveUI::buttonAction(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;
	// SAVE without SHIFT is the main button, as Select is.
	if (b == SAVE && !Buttons::isShiftButtonPressed()) {
		return mainButtonAction(on);
	}
	return SlotBrowser::buttonAction(b, on);
}
