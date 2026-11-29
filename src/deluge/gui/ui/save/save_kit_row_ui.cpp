/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "gui/ui/save/save_kit_row_ui.h"
#include "definitions_cxx.hpp"
#include "gui/context_menu/overwrite_file.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include "util/lookuptables/lookuptables.h"
#include <cstring>

using namespace deluge;

PLACE_SDRAM_BSS SaveKitRowUI saveKitRowUI{};

SaveKitRowUI::SaveKitRowUI() {
	outputTypeToLoad = OutputType::SYNTH;
}

bool SaveKitRowUI::opened() {
	// safe since we can't open this without being on a kit
	// Must set this before calling SaveUI::opened(), which uses this to work out folder name

	bool success = SaveUI::opened();
	if (!success) {                      // In this case, an error will have already displayed.
		renderingNeededRegardlessOfUI(); // Because unlike many UIs we've already gone and drawn the QWERTY interface on
		                                 // the pads.
		return false;
	}

	enteredText = soundDrumToSave->name();
	enteredTextEditPos = enteredText.size();
	currentFolderIsEmpty = false;

	char const* defaultDir = getInstrumentFolder(outputTypeToLoad);

	currentDir = soundDrumToSave->path;
	if (currentDir.empty()) { // Would this even be able to happen?
		currentDir = defaultDir;
	}

	fileIcon = deluge::hid::display::OLED::synthIcon;
	title = "Save synth preset";

	filePrefix = "SYNT";

	// The listing dispatches asynchronously; return optimistically here. onBrowserOpened() runs
	// the blinkLed+focusRegained tail once the listing succeeds. Failure goes through the base
	// Browser::onListingFailed() (displayError + close()).
	beginListingOrRetryLater(
	    {.action = ListingAction::Open, .direction = 0, .filenameToStartAt = enteredText, .defaultDir = defaultDir});

	return true;
}

void SaveKitRowUI::onBrowserOpened() {
	indicator_leds::blinkLed(IndicatorLED::SYNTH);
	focusRegained();
}
