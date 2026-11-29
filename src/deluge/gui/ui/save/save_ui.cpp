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
#include "gui/context_menu/overwrite_file.h"
#include "gui/context_menu/save_song_or_instrument.h"
#include "gui/ui/save/document_saver.h"
#include "gui/ui/save/song_saver.h"
#include "gui/ui/ui.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "storage/file_item.h"
#include "storage/storage_manager.h"
#include "util/boot.h"
#include <algorithm>
#include <optional>
#include <span>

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

/*
// TODO: in the future, there may be a case to be made for moving this to LoadOrSaveUI.
// Check the very similar variations in LoadSongUI and LoadInstrumentPresetUI
void SaveUI::displayText(bool blinkImmediately) {

    if (enteredText.isEmpty() && !currentFolderIsEmpty) {
        display->setTextAsSlot(currentSlot, currentSubSlot, currentFileExists, true, numberEditPos);
        indicator_leds::ledBlinkTimeout(0, true, !blinkImmediately);
    }

    else {
        QwertyUI::displayText(blinkImmediately);
    }
}
*/

void SaveUI::enterKeyPress() {

	FileItem* currentFileItem = getCurrentFileItem();

	// If it's a directory...
	if (currentFileItem && currentFileItem->isFolder) {
		// goIntoFolder() begins a listing that graphicsRoutine() runs over later ticks; failure is handled by
		// the base Browser::onListingFailed() (displayError + close()) once the listing completes.
		goIntoFolder(currentFileItem->filename.c_str());
	}

	else if (enteredText.empty()) {} // Previously had &&currentFolderIsEmpty ... why?

	else {
		// Nothing followed this call: the save closes the UI itself on success and displays its own error otherwise, so
		// runSaveCompletion()'s EnterKey arm has no tail to run.
		(void)dispatchSave({
		    .consumer = deluge::storage::SaveConsumer::EnterKey,
		    .mayOverwrite = false,
		    .filePath = getSaveFilePath(),
		    .enteredText = enteredText,
		    .dirPath = currentDir,
		});
	}
}

std::string SaveUI::getSaveFilePath() {
	return currentDir + "/" + enteredText + ".XML";
}

bool SaveUI::anySaveInFlight() {
	return documentSaver.inFlight() || songSaver.inFlight();
}

ActionResult SaveUI::buttonAction(deluge::hid::Button b, bool on) {
	if (anySaveInFlight()) {
		// The save screen ignores the press, but it is NOT dealt with: the global handlers behind this still
		// run. None of them can close this screen, and swallowing them would lose a SHIFT release -- leaving
		// shift held after the save -- and take PLAY and RECORD away for as long as a save runs.
		return ActionResult::NOT_DEALT_WITH;
	}
	return saveScreenButtonAction(b, on);
}

ActionResult SaveUI::saveScreenButtonAction(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;

	// Save button
	if (b == SAVE && !Buttons::isShiftButtonPressed()) {
		return mainButtonAction(on);
	}

	// Pressing on select encoder button will go through here
	return SlotBrowser::buttonAction(b, on);
}

ActionResult SaveUI::exitUI() {
	// The long-press BACK timer reaches the screen through here, not through buttonAction().
	if (anySaveInFlight()) {
		return ActionResult::DEALT_WITH;
	}
	return SlotBrowser::exitUI();
}

ActionResult SaveUI::padAction(int32_t x, int32_t y, int32_t velocity) {
	if (anySaveInFlight()) {
		return ActionResult::DEALT_WITH;
	}
	return SlotBrowser::padAction(x, y, velocity);
}

ActionResult SaveUI::verticalEncoderAction(int32_t offset) {
	if (anySaveInFlight()) {
		return ActionResult::DEALT_WITH;
	}
	return SlotBrowser::verticalEncoderAction(offset);
}

ActionResult SaveUI::horizontalEncoderAction(int32_t offset) {
	if (anySaveInFlight()) {
		return ActionResult::DEALT_WITH;
	}
	return SlotBrowser::horizontalEncoderAction(offset);
}

void SaveUI::selectEncoderAction(int8_t offset) {
	if (anySaveInFlight()) {
		return;
	}
	SlotBrowser::selectEncoderAction(offset);
}

ActionResult SaveUI::timerCallback() {
	if (currentUIMode == UI_MODE_HOLDING_BUTTON_POTENTIAL_LONG_PRESS) {

		bool available = gui::context_menu::saveSongOrInstrument.setupAndCheckAvailability();

		if (available) {
			currentUIMode = UI_MODE_NONE;
			openUI(&gui::context_menu::saveSongOrInstrument);
		}
		else {
			exitUIMode(UI_MODE_HOLDING_BUTTON_POTENTIAL_LONG_PRESS);
		}

		return ActionResult::DEALT_WITH;
	}
	else {
		return SlotBrowser::timerCallback();
	}
}

bool SaveUI::dispatchSave(const deluge::storage::SaveRequest& request) {
	savingUI_ = this;
	savingJob_ = documentJob();
	return documentSaver.beginSave(request, savingJob_, &SaveUI::onDocumentSaveEvent);
}

void SaveUI::onDocumentSaveEvent(DocumentSaveEvent event, const deluge::storage::SaveRequest& request) {
	SaveUI* const ui = savingUI_;
	switch (event) {
	case DocumentSaveEvent::Exists:
		// The name is taken and the save may not replace it: ask. The question is the save dealt with.
		deluge::gui::context_menu::overwriteFile.currentSaveUI = ui;
		if (!deluge::gui::context_menu::overwriteFile.setupAndCheckAvailability()) {
			ui->runSaveCompletion(request, false);
			return;
		}
		display->removeWorkingAnimation();
		openUI(&deluge::gui::context_menu::overwriteFile);
		ui->runSaveCompletion(request, true);
		return;
	case DocumentSaveEvent::Saved:
		// A screen's own document closed the screen in its after-write; a job's after-write leaves that to the screen.
		if (savingJob_.kind != deluge::gui::save::DocumentKind::Legacy) {
			ui->close();
		}
		ui->runSaveCompletion(request, true);
		return;
	case DocumentSaveEvent::Refused:
	case DocumentSaveEvent::Failed:
		ui->runSaveCompletion(request, false);
		return;
	}
}

void SaveUI::waitUntil(uint64_t deadlineUs) {
	waitedThisRun_ = true;
	// A wait here is for an answer, which raises its own wake, or after a refused request, which raises none once
	// the answer that refused it ages out of the channel. The re-check bounds the second, so a refused save asks
	// again after the protected span rather than at the stall deadline.
	deluge::runtime::appLoop.requestAt(
	    saveJob, std::min(deadlineUs, deluge::runtime::nowUs() + deluge::storage::bytes::kRefusedRecheckUs));
}

void SaveUI::saveRoutine() {
	// A machine still in flight after its step either waits (see waitUntil) or has more to do at once.
	bool moreNow = false;
	// The song save's sample collection runs on its own machine, for the reason its enum is separate:
	// its flow is not a staged document write and sharing one would make both harder to follow.
	if (songSaver.collectInFlight()) {
		waitedThisRun_ = false;
		songSaver.collectRoutine();
		moreNow |= songSaver.collectInFlight() && !waitedThisRun_;
	}
	// The song's document write runs on a machine of its own, entered when the collection finishes.
	if (songSaver.docInFlight()) {
		waitedThisRun_ = false;
		songSaver.docRoutine();
		moreNow |= songSaver.docInFlight() && !waitedThisRun_;
	}
	if (documentSaver.inFlight()) {
		waitedThisRun_ = false;
		documentSaver.routine();
		moreNow |= documentSaver.inFlight() && !waitedThisRun_;
	}
	if (moreNow) {
		deluge::runtime::appLoop.request(saveJob);
	}
}

// Runs the follow-up for whichever caller dispatched this save. Every arm runs on the interaction
// tier, from dispatchSave() or saveRoutine(), where closing a context menu is legal.
void SaveUI::runSaveCompletion(const deluge::storage::SaveRequest& request, bool succeeded) {
	using deluge::storage::SaveConsumer;
	switch (request.consumer) {
	case SaveConsumer::EnterKey:
		// Nothing followed the call at enterKeyPress(): a finished save closes the UI itself, and a
		// failed one displays its own error.
		break;
	case SaveConsumer::OverwriteAccept:
	case SaveConsumer::OverwritePad:
		// The synchronous path returned false on failure, which made context_menu.cpp's SELECT_ENC
		// handler take `goto getOut` -- that label is just close(). The bool now means "accepted"
		// and cannot carry the outcome, so the dismissal happens here instead.
		if (!succeeded) {
			deluge::gui::context_menu::overwriteFile.close();
		}
		break;
	case SaveConsumer::SaveSongOrInstrumentAccept:
		if (!succeeded) {
			deluge::gui::context_menu::saveSongOrInstrument.close();
		}
		break;
	}
}
