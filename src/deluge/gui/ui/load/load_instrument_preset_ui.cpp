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

#include "gui/ui/load/load_instrument_preset_ui.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/context_menu/load_instrument_preset.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/load/instrument_load.h"
#include "gui/ui/root_ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/encoders.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "io/debug/log.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/mod_controllable/delay_type.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/byte_channel.h"
#include "storage/file_item.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include "util/string.h"
#include "util/try.h"

using namespace deluge;
namespace encoders = deluge::hid::encoders;

PLACE_SDRAM_BSS LoadInstrumentPresetUI loadInstrumentPresetUI{};

bool LoadInstrumentPresetUI::getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) {
	// grey out the mute pads, not the audition pads or main pads
	if (showingAuditionPads()) {
		*cols = 0b10;
	}
	// grey out everything
	else {
		*cols = 0xFFFFFFFF;
	}
	return true;
}

bool LoadInstrumentPresetUI::opened() {

	// The QWERTY keyboard is always shown in this UI (qwertyAlwaysVisible stays true), so the favourites row should
	// be too. The static qwertyVisible flag can be left false by another browser (e.g. song load with the keyboard
	// toggled off); without resetting it here the favourites row would stay hidden until something else set it. #4674
	qwertyVisible = true;

	if (getRootUI() == &keyboardScreen) {
		PadLEDs::skipGreyoutFade();
	}
	deluge::gui::presetLoadSession.setHooks(
	    {.nameListed = &listsName, .instrumentGone = &forgetInstrument, .revertPath = &revertPath});
	deluge::gui::presetLoadSession.begin(); // backs the clip's preset slot up: no navigation stores it
	outputTypeToLoad = deluge::gui::presetLoadSession.outputType();

	Error error = beginSlotSession(); // Requires currentDir to be set. (Not anymore?)
	if (error != Error::NONE) {
		display->displayError(error);
		return false;
	}

	actionLogger.deleteAllLogs();

	std::string searchFilename = setupForOutputType(); // Sets currentDir.
	// The listing (and its post-listing tail, in onBrowserOpened()) happens async: dispatch it and
	// return optimistically. Failure goes through the base Browser::onListingFailed() (displayError
	// + close()) once the listing completes.
	beginListing({.action = ListingAction::Open,
	              .direction = 0,
	              .filenameToStartAt = searchFilename,
	              .defaultDir = getInstrumentFolder(outputTypeToLoad)});

	return true;
}

// Computes the LED/icon/title state and currentDir for outputTypeToLoad's category, and returns
// the filename to search for within it (empty if none). Does NOT perform the listing itself -
// callers combine this with getInstrumentFolder(outputTypeToLoad) (the category's default dir) to
// dispatch an async Open listing, either from opened() or from changeOutputType() (both go through
// beginListing(); see changeOutputType()'s comment for how its Open listing is told apart from
// opened()'s).
std::string LoadInstrumentPresetUI::setupForOutputType() {
	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);
	indicator_leds::setLedState(IndicatorLED::CV, false);

	const bool loadingSynthToKitRow = deluge::gui::presetLoadSession.synthToKitRow();
	if (loadingSynthToKitRow) {
		indicator_leds::blinkLed(IndicatorLED::SYNTH);
		indicator_leds::blinkLed(IndicatorLED::KIT);
	}
	else if (outputTypeToLoad == OutputType::SYNTH) {
		indicator_leds::blinkLed(IndicatorLED::SYNTH);
	}
	else if (outputTypeToLoad == OutputType::MIDI_OUT) {
		indicator_leds::blinkLed(IndicatorLED::MIDI);
	}
	else {
		indicator_leds::blinkLed(IndicatorLED::KIT);
	}

	// reset
	fileIconPt2 = nullptr;
	fileIconPt2Width = 0;

	if (loadingSynthToKitRow) {
		title = "Synth to row";
		fileIcon = deluge::hid::display::OLED::synthIcon;
	}
	else {
		switch (outputTypeToLoad) {
		case OutputType::SYNTH:
			title = "Load synth";
			fileIcon = deluge::hid::display::OLED::synthIcon;
			break;
		case OutputType::KIT:
			title = "Load kit";
			fileIcon = deluge::hid::display::OLED::kitIcon;
			break;
		case OutputType::MIDI_OUT:
			title = "Load midi preset";
			fileIcon = deluge::hid::display::OLED::midiIcon;
			fileIconPt2 = deluge::hid::display::OLED::midiIconPt2;
			fileIconPt2Width = 1;
			break;
		// explicit fallthrough cases
		case OutputType::AUDIO:
		case OutputType::CV:
		case OutputType::NONE:;
		}
	}

	// not used for midi
	filePrefix = (outputTypeToLoad == OutputType::SYNTH) ? "SYNT" : "KIT";

	// Not arrivedInNewFolder(): the browser either shows the existing preset or lands as the session says, without
	// skipping presets that are not "available" (as ConfirmPreset does for a change of type).
	deluge::gui::PresetOpening at = deluge::gui::presetLoadSession.opening(outputTypeToLoad);
	currentDir = std::move(at.dir);
	enteredText = std::move(at.entered);
	return at.search_name;
}

// Shared post-listing tail for both async Open listings this UI dispatches (onBrowserOpened(), run
// once beginListing()'s listing completes): the browser-open path from opened(), and the output-type
// switch path from changeOutputType() (see onBrowserOpened() below for how the two are told apart).
void LoadInstrumentPresetUI::finishArrivedInFolder(char const* defaultDir) {
	deluge::gui::presetLoadSession.setCurrentError((fileIndexSelected >= 0) ? Error::NONE : Error::UNSPECIFIED);

	// The redrawing of the sidebar only actually has to happen if we just changed to a different type *or* if we came
	// in from (musical) keyboard view, I think

	drawKeys();
	favouritesManager.setCategory(defaultDir);
	favouritesChanged();

	if (showingAuditionPads()) {
		instrumentClipView.recalculateColours();
		renderingNeededRegardlessOfUI(0, 0xFFFFFFFF);
	}
}

void LoadInstrumentPresetUI::onBrowserOpened() {
	finishArrivedInFolder(getInstrumentFolder(outputTypeToLoad));

	if (changingOutputType_) {
		// This Open listing was dispatched by changeOutputType(), not opened() - run its post-listing
		// follow-up now that the listing has actually completed (see changeOutputType()'s comment).
		changingOutputType_ = false;
		renderUIsForOled();
		// The new type's folder is listed: load its first file, as a scroll onto it would.
		currentFileChanged(0);
	}
	else {
		// opened()'s post-listing tail: focusRegained() runs here, after the listing actually
		// completes, matching the Save* browsers' convention.
		focusRegained();
	}
}

void LoadInstrumentPresetUI::onListingFailed(Error error) {
	if (changingOutputType_) {
		changingOutputType_ = false;
		outputTypeToLoad = outputTypeBeforeChange_;
		deluge::gui::presetLoadSession.setOutputType(outputTypeToLoad);
		if (!listingRestored_) {
			// No copy of what the change replaced, for want of memory: outputTypeToLoad is simply reverted, and the
			// browser stays open.
			return;
		}
		// The failed listing put back the previous type's folder, list and entered text. setupForOutputType() puts
		// back that type's title, icon, lights and file prefix, which the change replaced, but it also picks a folder
		// and entered text of its own: keep the restored ones. The base then shows the error and stays open.
		std::string dir = std::move(currentDir);
		std::string text = std::move(enteredText);
		(void)setupForOutputType();
		currentDir = std::move(dir);
		enteredText = std::move(text);
	}
	Browser::onListingFailed(error);
}

void LoadInstrumentPresetUI::folderContentsReady(int32_t entryDirection) {
	currentFileChanged(0);
}

deluge::gui::InstrumentLoadTarget LoadInstrumentPresetUI::snapshotTarget(int32_t movementDirection) {
	FileItem* currentFileItem = getCurrentFileItem();
	return {
	    .loadingSynthToKitRow = deluge::gui::presetLoadSession.synthToKitRow(),
	    .movementDirection = movementDirection,
	    .hasFile = currentFileItem != nullptr,
	    .isFolder = currentFileItem != nullptr && currentFileItem->isFolder,
	    .maybeExistsOnCard = currentFileItem == nullptr || currentFileItem->maybeExistsOnCard,
	    .existingInstrument = currentFileItem != nullptr ? currentFileItem->instrument : nullptr,
	    .path = currentFileItem != nullptr ? getCurrentFilePath() : std::string{},
	    .name = enteredText,
	    .dirPath = currentDir,
	};
}

bool LoadInstrumentPresetUI::scrollLoadInFlight() const {
	return deluge::gui::instrumentLoad.inFlight();
}

// Every non-reload encoder tick asks for the file the cursor lands on. The machine coalesces latest-wins, so a fast
// scroll cancels each load it leaves and only loads where the user settles.
void LoadInstrumentPresetUI::currentFileChanged(int32_t movementDirection) {
	scrollLoadTicket_ = deluge::gui::instrumentLoad.request(
	    {.target = snapshotTarget(movementDirection), .completion = &onScrollLoaded});
}

ActionResult LoadInstrumentPresetUI::backButtonAction() {
	// BACK while the preset under the cursor is still loading drops that load, and any older scroll-load it was queued
	// to replace: the clip keeps what it had, and the browser stays where it is. Once nothing of the browser's is
	// loading, BACK goes up a folder or out, as in every browser.
	if (deluge::gui::instrumentLoad.cancel(scrollLoadTicket_) == deluge::gui::CancelResult::Cancelled) {
		return ActionResult::DEALT_WITH;
	}
	return LoadUI::backButtonAction();
}

void LoadInstrumentPresetUI::onScrollLoaded(Error error) {
	deluge::gui::presetLoadSession.setCurrentError(error);
	if (error != Error::NONE) {
		display->displayError(error);
	}
}

void LoadInstrumentPresetUI::enterKeyPress() {

	FileItem* currentFileItem = getCurrentFileItem();
	if (!currentFileItem) {
		return;
	}

	// If it's a directory...
	if (currentFileItem->isFolder) {
		// goIntoFolder() begins a listing that graphicsRoutine() runs over later ticks; failure is handled by
		// the base Browser::onListingFailed() (displayError + close()) once the listing completes.
		goIntoFolder(currentFileItem->filename.c_str());
	}

	else {
		// The commit does its own authoritative load of the file, rather than trusting the session's current error: a
		// scroll-load of it may still be out, in which case the machine promotes that load to the commit.
		deluge::gui::instrumentLoad.request(
		    {.target = snapshotTarget(0), .commit = true, .completion = &onCommitLoaded});
	}
}

void LoadInstrumentPresetUI::onCommitLoaded(Error error) {
	deluge::gui::presetLoadSession.setCurrentError(error);
	if (error != Error::NONE) {
		display->displayError(error);
		return;
	}

	if (loadInstrumentPresetUI.outputTypeToLoad == OutputType::KIT && loadInstrumentPresetUI.showingAuditionPads()) {
		// New NoteRows have probably been created, whose colours haven't been grabbed yet.
		instrumentClipView.recalculateColours();
	}

	loadInstrumentPresetUI.close();
}

void LoadInstrumentPresetUI::requestClone(void (*completion)(Error error)) {
	deluge::gui::instrumentLoad.request(
	    {.target = snapshotTarget(0), .clone = true, .commit = true, .completion = completion});
}

void LoadInstrumentPresetUI::selectEncoderAction(int8_t offset) {
	// Refused while a commit is in flight: InstrumentLoad closes the browser's gate until it ends.
	if (deluge::gui::instrumentLoad.commitInFlight()) {
		return;
	}
	LoadUI::selectEncoderAction(offset);
}

void LoadInstrumentPresetUI::close() {
	deluge::gui::instrumentLoad.cancelBrowserLoads();
	LoadUI::close();
}

ActionResult LoadInstrumentPresetUI::buttonAction(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;
	// Refused while a commit is in flight: InstrumentLoad closes the browser's gate until it ends.
	if (deluge::gui::instrumentLoad.commitInFlight()) {
		return ActionResult::DEALT_WITH;
	}

	OutputType newOutputType;

	// Load button
	if (b == LOAD) {
		return mainButtonAction(on);
	}

	// Synth button
	else if (b == SYNTH) {
		newOutputType = OutputType::SYNTH;
doChangeOutputType:
		if (listingInProgress_) {
			return ActionResult::DEALT_WITH;
		}
		if (on && currentUIMode == UI_MODE_NONE) {
			changeOutputType(newOutputType);
		}
	}

	// Kit button
	else if (b == KIT) {
		newOutputType = OutputType::KIT;
		goto doChangeOutputType;
	}

	// MIDI button
	else if (b == MIDI) {
		newOutputType = OutputType::MIDI_OUT;
		goto doChangeOutputType;
	}

	// CV button
	else if (b == CV) {
		newOutputType = OutputType::CV;
		goto doChangeOutputType;
	}

	else {
		return LoadUI::buttonAction(b, on);
	}

	return ActionResult::DEALT_WITH;
}

ActionResult LoadInstrumentPresetUI::timerCallback() {
	// Refused while a commit is in flight: InstrumentLoad closes the browser's gate until it ends.
	if (deluge::gui::instrumentLoad.commitInFlight()) {
		return ActionResult::DEALT_WITH;
	}
	if (currentUIMode == UI_MODE_HOLDING_BUTTON_POTENTIAL_LONG_PRESS) {

		currentUIMode = UI_MODE_NONE;

		FileItem* currentFileItem = getCurrentFileItem();

		// Folders don't have a context menu
		if (!currentFileItem || currentFileItem->isFolder) {
			return ActionResult::DEALT_WITH;
		}

		// We want to open the context menu to choose to reload the original file for the currently selected
		// preset in some way. So first up, make sure there is a file at that path.
		//
		// The listing already answered this. `maybeExistsOnCard` is false only for an item built from an
		// unsaved in-memory instrument, which is exactly the case below -- so asking the card again would tell
		// us nothing the browser doesn't already know, and it would ask by BLOCKING: this runs from
		// uiTimerManager -> timerCallback() on the interaction tier, where a card wait is what this
		// ladder exists to stop.
		//
		// The same swap as `delete_file.cpp`'s, and as this file's own kit-row check below: `maybeExistsOnCard`
		// is a definite in-memory fact, not a "could not tell" guess.
		if (!currentFileItem->maybeExistsOnCard) {
			// An unsaved (in-memory only) synth preset cannot be loaded / cloned because
			// the XML is read from disk to create the instrument. If the preset hasn't
			// been saved yet, there is no file on the SD card to read from.
			display->displayError(Error::FILE_NOT_SAVED);
			return ActionResult::DEALT_WITH;
		}

		bool available = gui::context_menu::loadInstrumentPreset.setupAndCheckAvailability();

		if (available) {
			openUI(&gui::context_menu::loadInstrumentPreset);
		}
		else {
			exitUIMode(UI_MODE_HOLDING_BUTTON_POTENTIAL_LONG_PRESS);
		}

		return ActionResult::DEALT_WITH;
	}
	else {
		return LoadUI::timerCallback();
	}
}

void LoadInstrumentPresetUI::changeOutputType(OutputType newOutputType) {
	if (!deluge::gui::presetLoadSession.canChangeType(newOutputType)) {
		return;
	}

	// CV changes the instrument at once, and the browser closes.
	if (newOutputType == OutputType::CV) {
		if (deluge::gui::presetLoadSession.changeToCv()) {
			close();
		}
	}

	// Or, for synths, kits and MIDI
	else {
		// Copied before setupForOutputType() changes the folder and entered text, so a failed listing puts back the
		// previous type's, not a mixture of the two. beginListing() below keeps this copy.
		captureListingRestore();
		OutputType oldOutputType = outputTypeToLoad;
		outputTypeToLoad = newOutputType;
		deluge::gui::presetLoadSession.setOutputType(newOutputType);

		std::string searchFilename = setupForOutputType();
		// Run this as a listing too, the same way opened() does. changingOutputType_
		// tells the shared onBrowserOpened()/onListingFailed() hooks apart from opened()'s Open
		// listing so they can run this path's own follow-up/revert once the listing actually
		// completes (see onBrowserOpened() and onListingFailed()). buttonAction()'s
		// doChangeOutputType gate (listingInProgress_) still guards re-entry while this is in flight.
		outputTypeBeforeChange_ = oldOutputType;
		changingOutputType_ = true;
		bool dispatched = beginListing({.action = ListingAction::Open,
		                                .direction = 0,
		                                .filenameToStartAt = searchFilename,
		                                .defaultDir = getInstrumentFolder(outputTypeToLoad)});
		if (!dispatched) {
			// Refused - the listing never ran, so onBrowserOpened()/onListingFailed()
			// won't fire to reconcile the state set above. Revert it here so the UI is left
			// consistent (retryable via the same button - outputTypeToLoad no longer equals
			// newOutputType - and the next listing that does complete won't get misrouted by a
			// stuck changingOutputType_).
			outputTypeToLoad = outputTypeBeforeChange_;
			deluge::gui::presetLoadSession.setOutputType(outputTypeToLoad);
			changingOutputType_ = false;
		}
	}
}

// Previously called "exitAndResetInstrumentToInitial()". Does just that.
void LoadInstrumentPresetUI::exitAction() {
	// A load still out would swap in behind the revert.
	deluge::gui::instrumentLoad.cancelBrowserLoads();
	deluge::gui::presetLoadSession.revert();
	LoadUI::exitAction();
}

ActionResult LoadInstrumentPresetUI::padAction(int32_t x, int32_t y, int32_t on) {
	// Refused while a commit is in flight: InstrumentLoad closes the browser's gate until it ends.
	if (deluge::gui::instrumentLoad.commitInFlight()) {
		return ActionResult::DEALT_WITH;
	}

	// Audition pad
	if (x == kDisplayWidth + 1) {
		if (!showingAuditionPads()) {
			goto potentiallyExit;
		}
		if (deluge::gui::presetLoadSession.currentError() != Error::NONE) {
			if (on) {
				display->displayError(deluge::gui::presetLoadSession.currentError());
			}
		}
		else {
			return instrumentClipView.padAction(x, y, on);
		}
	}

	// Mute pad
	else if (x == kDisplayWidth) {
potentiallyExit:
		if (on && !currentUIMode) {
			exitAction();
		}
	}

	else {
		return LoadUI::padAction(x, y, on);
	}

	return ActionResult::DEALT_WITH;
}

ActionResult LoadInstrumentPresetUI::verticalEncoderAction(int32_t offset) {
	// Refused while a commit is in flight: InstrumentLoad closes the browser's gate until it ends.
	if (deluge::gui::instrumentLoad.commitInFlight()) {
		return ActionResult::DEALT_WITH;
	}
	if (Buttons::isShiftButtonPressed()) {
		LoadUI::verticalEncoderAction(offset);
	}
	if (showingAuditionPads()) {
		if (Buttons::isShiftButtonPressed() || Buttons::isButtonPressed(deluge::hid::button::X_ENC)) {
			return ActionResult::DEALT_WITH;
		}

		ActionResult result = instrumentClipView.verticalEncoderAction(offset);

		if (getRootUI() == &keyboardScreen) {
			uiNeedsRendering(this, 0, 0xFFFFFFFF);
		}

		return result;
	}

	return ActionResult::DEALT_WITH;
}

bool LoadInstrumentPresetUI::renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                           uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (getRootUI() != &keyboardScreen) {
		return false;
	}
	return instrumentClipView.renderSidebar(whichRows, image, occupancyMask);
}

bool LoadInstrumentPresetUI::showingAuditionPads() {
	return getRootUI()->toClipMinder();
}

bool LoadInstrumentPresetUI::listsName(std::string_view name) {
	shouldInterpretNoteNames = false;
	const std::string wanted{name};
	const int32_t i = loadInstrumentPresetUI.listing.search(wanted.c_str()).index;
	if (i >= loadInstrumentPresetUI.listing.size()) {
		return false;
	}
	const FileItem& item = loadInstrumentPresetUI.listing.item(i);
	const char* const listed = item.filename.c_str();
	if (memcasecmp(wanted.c_str(), listed, static_cast<int32_t>(wanted.size())) != 0) {
		return false;
	}
	return listed[wanted.size()] == 0 || (listed[wanted.size()] == '.' && item.filenameIncludesExtension);
}

void LoadInstrumentPresetUI::forgetInstrument(const Instrument* instrument) {
	for (int32_t f = loadInstrumentPresetUI.listing.size() - 1; f >= 0; f--) {
		FileItem& item = loadInstrumentPresetUI.listing.item(f);
		if (item.instrument == instrument) {
			item.instrument = nullptr;
			break;
		}
	}
}

std::string LoadInstrumentPresetUI::revertPath(OutputType type, const std::string& dir, const std::string& name) {
	// The browser is leaving, so its type, entered text and folder may name the original preset.
	outputTypeToLoad = type;
	enteredText = name;
	currentDir = dir;
	return loadInstrumentPresetUI.getCurrentFilePath();
}
