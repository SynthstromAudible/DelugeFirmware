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

#include "gui/ui/load/load_song_ui.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/colour/colour.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/audio_recorder.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/encoders.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/instrument/midi_instrument.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/stem_export/stem_export.h"
#include "scheduler_api.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/file_item.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include "util/try.h"
#include <string.h>

namespace deluge::gui {

LoadSongUI loadSongUI{};

} // namespace deluge::gui

extern void songLoaded(Song* song);
extern void setUIForLoadedSong(Song* song);
extern "C" {
void routineForSD(void);
}
extern void setupBlankSong();

using namespace deluge::gui;
namespace encoders = deluge::hid::encoders;

namespace deluge::gui {

LoadSongUI::LoadSongUI() {
	qwertyAlwaysVisible = false;
	filePrefix = "SONG";
	title = "Load song";
	performingLoad = false;
	qwertyCurrentlyDrawnOnscreen = false;
}

bool LoadSongUI::opened() {

	qwertyAlwaysVisible = false;
	qwertyCurrentlyDrawnOnscreen = false;

	favouritesManager.setCategory("SONG");
	favouritesChanged();
	outputTypeToLoad = OutputType::NONE;
	currentDir.set(&currentSong->dirPath);

	Error error = beginSlotSession(false, true);
	if (error != Error::NONE) {
gotError:
		display->displayError(error);
		// Oh no, we're unable to read a file representing the first song. Get out quick!
		currentUIMode = UI_MODE_NONE;
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		renderingNeededRegardlessOfUI(); // Otherwise we may have left the scrolling-in animation partially done
		return false;                    // Exit UI instantly
	}

	currentUIMode = UI_MODE_VERTICAL_SCROLL;
	PadLEDs::vertical::setupScroll(1, true);
	scrollingIntoSlot = false;
	deletedPartsOfOldSong = false;
	timerCallback(); // Start scrolling animation out of the View

	PadLEDs::clearTickSquares();

	String searchFilename;
	searchFilename.set(&currentSong->name);

	if (!searchFilename.isEmpty() && !searchFilename.contains(".XML")) {
		error = searchFilename.concatenate(".XML");
		if (error != Error::NONE) {
			goto gotError;
		}
	}

	error = arrivedInNewFolder(0, searchFilename.get(), "SONGS");
	if (error != Error::NONE) {
		goto gotError;
	}

	focusRegained();

	PadLEDs::vertical::setupScroll(1, false);
	scrollingIntoSlot = true;

	if (currentUIMode != UI_MODE_VERTICAL_SCROLL) {
		currentUIMode = UI_MODE_VERTICAL_SCROLL; // Have to reset this again - it might have finished the first bit
		                                         // of the scroll
		timerCallback();
	}

	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);

	indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, false);
	indicator_leds::setLedState(IndicatorLED::CLIP_VIEW, false);
	indicator_leds::setLedState(IndicatorLED::SESSION_VIEW, false);
	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);

	if (ALPHA_OR_BETA_VERSION && currentUIMode == UI_MODE_WAITING_FOR_NEXT_FILE_TO_LOAD) {
		FREEZE_WITH_ERROR("E188");
	}

	return true;
}

void LoadSongUI::folderContentsReady(int32_t entryDirection) {

	drawSongPreview(currentUIMode == UI_MODE_VERTICAL_SCROLL);

	PadLEDs::sendOutMainPadColours();
	PadLEDs::sendOutSidebarColours();
}

void LoadSongUI::enterKeyPress() {

	FileItem* currentFileItem = getCurrentFileItem();

	// If it's a directory...
	if (currentFileItem && currentFileItem->isFolder) {

		Error error = goIntoFolder(currentFileItem->filename.get());

		if (error != Error::NONE) {
			display->displayError(error);
			close(); // Don't use goBackToSoundEditor() because that would do a left-scroll
			return;
		}
	}

	else {
		performLoad(); // May fail
		if (FlashStorage::defaultStartupSongMode == StartupSongMode::LASTOPENED) {
			runtimeFeatureSettings.writeSettingsToFile();
		}
	}
}

void LoadSongUI::displayArmedPopup() {
	display->removeWorkingAnimation();
	display->popupText("Song will begin...", PopupType::LOADING);
}

char loopsRemainingText[] = "Loops remaining: xxxxxxxxxxx";

void LoadSongUI::displayLoopsRemainingPopup() {
	if (currentUIMode == UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED) {
		display->removeWorkingAnimation();
		intToString(session.numRepeatsTilLaunch, &loopsRemainingText[17]);
		display->popupText(loopsRemainingText, PopupType::LOADING);
	}
}

ActionResult LoadSongUI::buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	using namespace deluge::hid::button;

	// Load button or select encoder press. Unlike most (all?) other children of Browser, we override this and don't
	// just call mainButtonAction(), because unlike all the others, we need to action the load immediately on down-press
	// rather than waiting for press-release, because of that special action where you hold the button down until you
	// want to "launch" the new song.
	if ((b == LOAD) || (b == SELECT_ENC)) {
		if (on) {
			if (!currentUIMode) {
				if (inCardRoutine) {
					return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
				}

				enterKeyPress();
			}
		}
		else {
			// If all essential samples are already loaded, we can arm right away
			if (currentUIMode == UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_UNARMED) {
				bool result = session.armForSongSwap();

				// If arming couldn't really be done, and song has already swapped...
				if (!result) {
					currentUIMode = UI_MODE_LOADING_SONG_NEW_SONG_PLAYING;
				}
				else {
					currentUIMode = UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED;
					if (display->haveOLED()) {
						displayArmedPopup();
					}
					else {
						sessionView.redrawNumericDisplay();
					}
				}
			}
		}
	}
	else if (b == KEYBOARD && on) {
		qwertyAlwaysVisible = !qwertyAlwaysVisible;
		indicator_leds::setLedState(IndicatorLED::KEYBOARD, qwertyAlwaysVisible);
		qwertyVisible = qwertyAlwaysVisible;
		if (qwertyVisible) {
			drawKeys();
			qwertyCurrentlyDrawnOnscreen = true;
		}
	}
	else {
		return LoadUI::buttonAction(b, on, inCardRoutine);
	}

	return ActionResult::DEALT_WITH;
}

bool LoadSongUI::isLoadingSong() {
	// The current open UI is this one, or there is an automatic "load next" command in progress
	return getCurrentUI() == this || performingLoad;
}

// This is the public method exposed to allow for queue loading next song while playing
void LoadSongUI::queueLoadNextSongIfAvailable(int8_t offset) {
	if (!playbackHandler.isEitherClockActive()) {
		// This method is intended just for queueing while playing
		return;
	}
	if (performingLoad) {
		// If another load is in progress, ignore this request
		return;
	}
	if (currentSong->name.isEmpty()) {
		// The song has never been saved or loaded, so there's no file to take the next one from
		return;
	}
	if (stemExport.processStarted || isUIOpen(&audioRecorder)) {
		// These wait in a yield() - which runs the MIDI task that called us - while holding pointers into the current
		// song (the clip, output or drum being exported; the sound being recorded into). Swapping in the next song
		// would free them.
		return;
	}
	if (isAnyBrowserOpen()) {
		// Finding the next song reads its folder into Browser's file list, which is shared by every browser, so it
		// would pull the list out from under the open one.
		return;
	}
	doQueueLoadNextSongIfAvailable(offset);
}

// Selects the song file next to the current song in its folder: the one after it for a positive offset, or before it
// for a negative one, wrapping around at the ends. Only the direction of the offset matters.
//
// This reads the folder afresh rather than stepping through fileItems from the last time the song browser was open.
// fileItems and fileIndexSelected are shared by every browser and emptied whenever one closes, and they only ever
// hold a small window of a large folder, so by now they may be empty, list another folder, or end before the next
// song does.
bool LoadSongUI::selectSongNextToCurrent(int8_t offset) {
	outputTypeToLoad = OutputType::NONE;
	// These are shared too, and another browser may have left its own in them
	allowedFileExtensions = allowedFileExtensionsXML;
	allowFoldersSharingNameWithFile = false;

	currentDir.set(&currentSong->dirPath);

	// Song names are stored without their extension, but file items are sorted by their full filenames
	String currentFilename;
	currentFilename.set(&currentSong->name);
	if (!currentFilename.contains(".XML") && currentFilename.concatenate(".XML") != Error::NONE) {
		return false;
	}

	// A directional search keeps only the files strictly to that side of the current song, culling from the far end
	// if there are many, so the song we want is at the near end of the list.
	int32_t searchDirection = (offset >= 0) ? CATALOG_SEARCH_RIGHT : CATALOG_SEARCH_LEFT;
	Error error = readFileItemsFromFolderAndMemory(nullptr, OutputType::NONE, filePrefix, currentFilename.get(),
	                                               nullptr, false, Availability::ANY, searchDirection);

	// Nothing on that side - wrap around to the far end of the folder. With no filename, the same search direction
	// keeps the files at that end.
	if (error == Error::NONE && !fileItems.getNumElements()) {
		error = readFileItemsFromFolderAndMemory(nullptr, OutputType::NONE, filePrefix, nullptr, nullptr, false,
		                                         Availability::ANY, searchDirection);
	}

	if (error != Error::NONE || !fileItems.getNumElements()) {
		emptyFileItems();
		return false;
	}

	fileIndexSelected = (offset >= 0) ? 0 : fileItems.getNumElements() - 1;
	return setEnteredTextFromCurrentFilename() == Error::NONE;
}

// This method actually executes the loading of next song (by offset)
void LoadSongUI::doQueueLoadNextSongIfAvailable(int8_t offset) {
	// If the folder holds no other song, this selects the current one again, which reloads it
	if (selectSongNextToCurrent(offset)) {
		AudioEngine::logAction("performLoad");
		performLoad();
		if (FlashStorage::defaultStartupSongMode == StartupSongMode::LASTOPENED) {
			runtimeFeatureSettings.writeSettingsToFile();
		}
	}

	currentUIMode = UI_MODE_NONE;
}

// Before calling this, you must set loadButtonReleased.
void LoadSongUI::performLoad() {
	performingLoad = true;
	FileItem* currentFileItem = getCurrentFileItem();

	if (!currentFileItem) {
		display->displayError(display->haveOLED()
		                          ? Error::FILE_NOT_FOUND
		                          : Error::NO_FURTHER_FILES_THIS_DIRECTION); // Make it say "NONE" on numeric Deluge,
		                                                                     // for consistency with old times.
		performingLoad = false;
		return;
	}

	actionLogger.deleteAllLogs();

	if (arrangement.hasPlaybackActive()) {
		playbackHandler.switchToSession();
	}
	Error error;

	error = StorageManager::openDelugeFile(currentFileItem, "song");

	currentUIMode = UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES;
	indicator_leds::setLedState(IndicatorLED::LOAD, false);
	indicator_leds::setLedState(IndicatorLED::BACK, false);

	display->displayLoadingAnimationText("Loading");
	nullifyUIs();

	deletedPartsOfOldSong = true;

	// If not currently playing, don't load both songs at once (this avoids any RAM overfilling, fragmentation etc.)
	if (!playbackHandler.isEitherClockActive()) {
		// Otherwise, a timer might get called and try to access Clips that we may have deleted below (really?)
		uiTimerManager.unsetTimer(TimerName::PLAY_ENABLE_FLASH);

		deleteOldSongBeforeLoadingNew();
	}
	else {
		// Note: this is dodgy, but in this case we don't reset view.activeControllableClip here - we let the user keep
		// fiddling with it. It won't get deleted.
		AudioEngine::logAction("arming for song swap");
		AudioEngine::songSwapAboutToHappen();
		AudioEngine::logAction("song swap armed");
		playbackHandler.songSwapShouldPreserveTempo = Buttons::isButtonPressed(deluge::hid::button::TEMPO_ENC);
	}

	void* songMemory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(Song));
	if (!songMemory) {
ramError:
		error = Error::INSUFFICIENT_RAM;

someError:
		display->displayError(error);
		activeDeserializer->closeWriter();
fail:
		// We couldn't load the requested song. Recover to a usable state and stop.
		//
		// The original code reconstructed a Song into `songMemory` here and loaded it (without ever swapping it in),
		// which is broken under memory pressure: songMemory is null if its initial allocation failed, or already freed
		// if we arrived via block B's error cleanup (gotErrorAfterCreatingSong) - and setupBlankSong() below can
		// reallocate that very freed block as the new currentSong, so reconstructing into (and later freeing)
		// songMemory left currentSong dangling, crashing the next load.
		if (preLoadedSong && preLoadedSong != currentSong) {
			// A half-loaded song may still occupy songMemory (e.g. we arrived from a closeWriter failure) - free it.
			void* toDealloc = dynamic_cast<void*>(preLoadedSong);
			preLoadedSong->~Song(); // Will also delete paramManager
			delugeDealloc(toDealloc);
			preLoadedSong = nullptr;
		}

		// If we already deleted the old song, make a new blank one. This will take us back to InstrumentClipView.
		if (!currentSong) {
			setupBlankSong();
			audioFileManager.deleteAnyTempRecordedSamplesFromMemory();
		}

		display->removeWorkingAnimation();
		currentUIMode = UI_MODE_NONE;
		performingLoad = false;
		return;
	}

	preLoadedSong = new (songMemory) Song();
	error = preLoadedSong->paramManager.setupUnpatched();
	if (error != Error::NONE) {
gotErrorAfterCreatingSong:
		void* toDealloc = dynamic_cast<void*>(preLoadedSong);
		preLoadedSong->~Song(); // Will also delete paramManager
		delugeDealloc(toDealloc);
		preLoadedSong = nullptr;
		goto someError;
	}

	GlobalEffectable::initParams(&preLoadedSong->paramManager);

	AudioEngine::logAction("initialized new song");

	// Will return an error if we ran out of RAM. Readers of automation which can't hold all of a curve's nodes report
	// it rather than returning it, so the song fails to load rather than losing the curve.
	static_cast<void>(activeDeserializer->takeReportedError());
	error = preLoadedSong->readFromFile(*activeDeserializer);
	if (error == Error::NONE) {
		error = activeDeserializer->takeReportedError();
	}
	if (error != Error::NONE) {
		goto gotErrorAfterCreatingSong;
	}
	AudioEngine::logAction("read new song from file");

	FRESULT success = activeDeserializer->closeWriter();
	if (success != FR_OK) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_ERROR_LOADING_SONG));
		goto fail;
	}

	preLoadedSong->dirPath.set(&currentDir);

	String currentFilenameWithoutExtension;
	error = currentFileItem->getFilenameWithoutExtension(&currentFilenameWithoutExtension);
	if (error != Error::NONE) {
		goto gotErrorAfterCreatingSong;
	}

	error = audioFileManager.setupAlternateAudioFileDir(audioFileManager.alternateAudioFileLoadPath, currentDir.get(),
	                                                    currentFilenameWithoutExtension.get());
	if (error != Error::NONE) {
		goto gotErrorAfterCreatingSong;
	}

	audioFileManager.thingBeginningLoading(ThingType::SONG);

	// Search existing RAM for all samples, to lay a claim to any which will be needed for this new Song.
	// Do this before loading any new Samples from file, in case we were in danger of discarding any from RAM that we
	// might actually want
	preLoadedSong->loadAllSamples(false);

	// Load samples from files, just for currently playing Sounds (or if not playing, then all Sounds)
	if (playbackHandler.isEitherClockActive()) {
		preLoadedSong->loadCrucialSamplesOnly();
	}
	else {
		preLoadedSong->loadAllSamples(true);
	}

	// Ensure the first Clusters of the new song's Samples are loaded, so they can start instantly
#ifdef USE_TASK_MANAGER
	yieldWithTimeout([]() { return !(audioFileManager.loadingQueueHasAnySampleStarts()); }, 5);
#else
	while (audioFileManager.loadingQueueHasAnySampleStarts() && count < 1024) {
		audioFileManager.loadAnyEnqueuedClusters();
		routineForSD();
		count++;
	}
#endif

	preLoadedSong->name.set(&enteredText);

	// The Song is complete now, so a launch event may swap it in from here on. After that preLoadedSong is null, so
	// keep our own pointer for loading the rest of its samples below.
	Song* newSong = preLoadedSong;
	preLoadedSongIsComplete = true;

	Song* toDelete = currentSong;

	if (playbackHandler.isEitherClockActive()) {

		// If load button was already released while that loading was happening, arm for song-swap now
		if (!Buttons::isButtonPressed(deluge::hid::button::LOAD)) {
			bool result = session.armForSongSwap();

			// If arming couldn't really be done, e.g. because current song had no Clips currently playing, swap has
			// already occurred
			if (!result) {
				goto swapDone;
			}

			currentUIMode = UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED;
			if (display->haveOLED()) {
				displayArmedPopup();
			}
			else {
				sessionView.redrawNumericDisplay();
			}
		}

		// Otherwise, set up so that the song-swap will be armed as soon as the user releases the load button
		else {
			display->removeWorkingAnimation();
			if (display->haveOLED()) {
				display->popupText("Loading complete", PopupType::LOADING);
			}
			else {
				display->setText("DONE", false, 255, true, NULL, false, true);
			}
			currentUIMode = UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_UNARMED;
		}

		// We're now waiting, either for the user to arm, or for the arming to launch the song-swap. Get loading all the
		// rest of the samples which weren't needed right away. (though we might run out of RAM cos we haven't discarded
		// all the old samples yet)
		AudioEngine::logAction("asking for samples");
		newSong->loadAllSamples(true);
		AudioEngine::logAction("waiting for samples");
#ifdef USE_TASK_MANAGER
		// make sure we don't get stuck
		yield([]() {
			return currentUIMode != UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED
			       && currentUIMode != UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_UNARMED;
		});
#else
		// If any more waiting required before the song swap actually happens, do that
		while (currentUIMode != UI_MODE_LOADING_SONG_NEW_SONG_PLAYING) {
			audioFileManager.loadAnyEnqueuedClusters();
			routineForSD();
		}
#endif
	}

	else {
		playbackHandler.doSongSwap();
	}

swapDone:
	if (display->haveOLED()) {
		// The new song's playing, so take down our popup saying that it will. The animation wouldn't replace it.
		if (display->hasPopupOfType(PopupType::LOADING)) {
			display->cancelPopup();
		}
		deluge::hid::display::OLED::displayWorkingAnimation("Loading");
	}
	// Ok, the swap's been done, the first tick of the new song has been done, and there are potentially loads of
	// samples wanting some data loaded. So do that immediately
	audioFileManager.loadAnyEnqueuedClusters(99999);

	// Delete the old song
	AudioEngine::logAction("deleting old song");
	if (toDelete) {
		void* toDealloc = dynamic_cast<void*>(toDelete);
		toDelete->~Song();
		delugeDealloc(toDealloc);
	}

	audioFileManager.deleteAnyTempRecordedSamplesFromMemory();

	// Try one more time to load all AudioFiles - there might be more RAM free now
	currentSong->loadAllSamples();
	AudioEngine::logAction("done loading new song");
	currentSong->markAllInstrumentsAsEdited();

	audioFileManager.thingFinishedLoading();

	PadLEDs::doGreyoutInstantly(); // This will get faded out of just below
	setUIForLoadedSong(currentSong);
	currentUIMode = UI_MODE_NONE;

	display->removeWorkingAnimation();

	// for the song we just loaded, let's check if there's any midi labels we should load
	for (Output* thisOutput = currentSong->firstOutput; thisOutput; thisOutput = thisOutput->next) {
		if (thisOutput && thisOutput->type == OutputType::MIDI_OUT) {
			MIDIInstrument* midiInstrument = (MIDIInstrument*)thisOutput;
			if (midiInstrument->loadDeviceDefinitionFile) {
				FilePointer tempfp;
				bool fileExists = StorageManager::fileExists(midiInstrument->deviceDefinitionFileName.get(), &tempfp);
				if (fileExists) {
					StorageManager::loadMidiDeviceDefinitionFile(midiInstrument, &tempfp,
					                                             &midiInstrument->deviceDefinitionFileName, false);
				}
			}
		}
	}

	performingLoad = false;
}

ActionResult LoadSongUI::timerCallback() {
	// Progress vertical scrolling
	if (currentUIMode == UI_MODE_VERTICAL_SCROLL) {
		PadLEDs::vertical::renderScroll();

		// If we've finished scrolling...
		if (PadLEDs::vertical::squaresScrolled >= kDisplayHeight) {
			// If exiting this UI...
			if (PadLEDs::vertical::scrollDirection == -1) {
				exitThisUI(); // Ideally I don't think this should be allowed to be happen while in the card
				              // routine, which we're in right now...
			}

			// Or if just coming into this UI...
			else {
				// If we've finished scrolling right into the first song preview...
				if (scrollingIntoSlot) {
					currentUIMode = UI_MODE_NONE;
				}

				// Or if we've scrolled half way in...
				else {
					currentUIMode = UI_MODE_WAITING_FOR_NEXT_FILE_TO_LOAD;
					goto getOut;
				}
			}
		}
		else {
			// *2 caused glitches occasionally
			uiTimerManager.setTimer(TimerName::UI_SPECIFIC, UI_MS_PER_REFRESH_SCROLLING * 4);
		}
getOut: {}
		return ActionResult::DEALT_WITH;
	}

	else {
		return LoadUI::timerCallback();
	}
}

void LoadSongUI::scrollFinished() {
	// If we were scrolling out of one song and we got here, we just need to sit back and wait for the next song to
	// load
	if (!scrollingIntoSlot) {
		currentUIMode = UI_MODE_WAITING_FOR_NEXT_FILE_TO_LOAD;
	}

	// Or, if we've finished scrolling into a new song
	else {
		currentUIMode = UI_MODE_NONE;
	}
}

void LoadSongUI::exitActionWithError() {
	display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_SD_CARD_ERROR));
	exitAction();
}

void LoadSongUI::exitThisUI() {
	currentUIMode = UI_MODE_NONE;
	close();
}

// Returns error
/*
int32_t LoadSongUI::findNextFile(int32_t offset) {

    //currentFileExists = true;
    int16_t slotToSearchFrom = currentSlot;
    int8_t subSlotToSearchFrom = currentSubSlot;
    char const* nameToSearchFrom = enteredText.get();

    String newName;
    bool doingSecondTry = false;

doSearch:

    int32_t result = StorageManager::findNextFile(offset,
            &currentSlot, &currentSubSlot, &newName, &currentFileIsFolder,
            slotToSearchFrom, subSlotToSearchFrom, nameToSearchFrom,
            "SONG", currentDir.get(), &currentFilePointer, true, 255, NULL, numberEditPos);


    if (result == Error::NO_FURTHER_FILES_THIS_DIRECTION) {

        if (doingSecondTry) {
            // Error - no files at all!
            currentSlot = 0;
            currentSubSlot = -1;
            enteredText.clear();
            enteredTextEditPos = 0;
            //currentFileExists = false;
            return Error::NONE;
        }

        doingSecondTry = true;

        if (offset >= 0) {
            slotToSearchFrom = -1;
            subSlotToSearchFrom = -1;
            nameToSearchFrom = NULL;
        }
        else {
            slotToSearchFrom = numInstrumentSlots;
            subSlotToSearchFrom = -1;
            nameToSearchFrom = "~";
        }
        goto doSearch;
    }
    else if (result) {
        return result;
    }


    enteredTextEditPos = getHowManyCharsAreTheSame(enteredText.get(), newName.get());
    enteredText.set(&newName);
    currentFilename.set(&newName); // This will only get used in the case of a folder, so it's ok(ish) that we're
ignoring the file extension.

    return Error::NONE;
}
*/

void LoadSongUI::currentFileChanged(int32_t movementDirection) {

	if (movementDirection && !qwertyAlwaysVisible) {
		qwertyVisible = false;
		qwertyCurrentlyDrawnOnscreen = false;

		// Start horizontal scrolling
		PadLEDs::horizontal::setupScroll(movementDirection, kDisplayWidth + kSideBarWidth, true,
		                                 kDisplayWidth + kSideBarWidth);
		for (int32_t i = 0; i < kDisplayHeight; i++) {
			PadLEDs::transitionTakingPlaceOnRow[i] = true;
		}
		currentUIMode = UI_MODE_HORIZONTAL_SCROLL;
		scrollingIntoSlot = false;
		PadLEDs::horizontal::renderScroll(); // The scrolling animation will begin while file is being found and
		                                     // loaded

		drawSongPreview(); // Scrolling continues as the file is read by this function

		currentUIMode = UI_MODE_HORIZONTAL_SCROLL;
		scrollingIntoSlot = true;

		// Set up another horizontal scroll
		PadLEDs::horizontal::setupScroll(movementDirection, kDisplayWidth + kSideBarWidth, false,
		                                 kDisplayWidth + kSideBarWidth);
		for (int32_t i = 0; i < kDisplayHeight; i++) {
			PadLEDs::transitionTakingPlaceOnRow[i] = true;
		}
		PadLEDs::horizontal::renderScroll();
	}
}

void LoadSongUI::selectEncoderAction(int8_t offset) {

	if (currentUIMode == UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED) {
		session.numRepeatsTilLaunch += offset;
		if (session.numRepeatsTilLaunch < 1) {
			session.numRepeatsTilLaunch = 1;
		}
		else if (session.numRepeatsTilLaunch > 9999) {
			session.numRepeatsTilLaunch = 9999;
		}
		if (display->haveOLED()) {
			// renderUIsForOled();
			displayLoopsRemainingPopup();
		}
		else {
			sessionView.redrawNumericDisplay();
		}
	}

	else {

		if (currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_HORIZONTAL_SCROLL) {

			LoadUI::selectEncoderAction(offset);
			/*
goAgain:
			qwertyVisible = false;

			// Start horizontal scrolling
			PadLEDs::setupScroll(offset, kDisplayWidth + kSideBarWidth, true, kDisplayWidth + kSideBarWidth);
			for (int32_t i = 0; i < kDisplayHeight; i++) PadLEDs::transitionTakingPlaceOnRow[i] = true;
			currentUIMode = UI_MODE_HORIZONTAL_SCROLL;
			scrollingIntoSlot = false;
			PadLEDs::renderScroll(); // The scrolling animation will begin while file is being found and loaded

			int32_t result = findNextFile(offset);
			if (result) {
			    exitActionWithError();
			    return;
			}

			displayText(false);

			// If user turned knob while finding file, get out so the new action can be done
			if (encoders::select.pending()) {
			    currentUIMode = UI_MODE_HORIZONTAL_SCROLL; // It might have been set to waitingForNextFileToLoad
			    offset = encoders::select.take();
			    goto goAgain;
			}

			drawSongPreview(); // Scrolling continues as the file is read by this function
			currentUIMode = UI_MODE_HORIZONTAL_SCROLL;
			scrollingIntoSlot = true;

			// Set up another horizontal scroll
			PadLEDs::setupScroll(offset, kDisplayWidth + kSideBarWidth, false, kDisplayWidth + kSideBarWidth);
			for (int32_t i = 0; i < kDisplayHeight; i++) PadLEDs::transitionTakingPlaceOnRow[i] = true;
			PadLEDs::renderScroll();
			*/
		}
	}
}

ActionResult LoadSongUI::verticalEncoderAction(int32_t offset, bool inCardRoutine) {
	if (!currentUIMode && !Buttons::isButtonPressed(deluge::hid::button::Y_ENC) && !Buttons::isShiftButtonPressed()
	    && offset < 0) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		exitAction(); // Exit if your scroll down
	}
	if (Buttons::isShiftButtonPressed()) {
		return LoadUI::verticalEncoderAction(offset, false);
	}
	return ActionResult::DEALT_WITH;
}

void LoadSongUI::exitAction() {

	// If parts of the old song have been deleted, sorry, there's no way we can exit without loading a new song
	if (deletedPartsOfOldSong) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_UNLOADED_PARTS));
		return;
	}

	currentUIMode = UI_MODE_VERTICAL_SCROLL;
	PadLEDs::vertical::setupScroll(-1, false);
	getRootUI()->renderMainPads(0xFFFFFFFF, PadLEDs::imageStore, PadLEDs::occupancyMaskStore);
	getRootUI()->renderSidebar(0xFFFFFFFF, PadLEDs::imageStore, PadLEDs::occupancyMaskStore);
	//((ViewScreen*)getRootUI())->renderToStore(0, true);
	timerCallback();
}

void LoadSongUI::drawSongPreview(bool toStore) {

	if (qwertyAlwaysVisible) {
		return;
	}

	RGB(*imageStore)[kDisplayWidth + kSideBarWidth];
	if (toStore) {
		imageStore = PadLEDs::imageStore;
	}
	else {
		imageStore = PadLEDs::image;
	}

	memset(imageStore, 0, kDisplayHeight * (kDisplayWidth + kSideBarWidth) * sizeof(RGB));

	FileItem* currentFileItem = getCurrentFileItem();

	if (!currentFileItem || currentFileItem->isFolder) {
		return;
	}

	Error error;
	Deserializer* reader;
	char const* tagName;
	error = StorageManager::openDelugeFile(currentFileItem, "song");
	if (error != Error::NONE) {
		if (error != Error::NONE) {
			display->displayError(error);
			return;
		}
	}
	reader = activeDeserializer;
	if (activeDeserializer == &smJsonDeserializer) {
		activeDeserializer->match('{');
	}

	int32_t previewNumPads = 40;
	while (*(tagName = reader->readNextTagOrAttributeName())) {

		if (!strcmp(tagName, "previewNumPads")) {
			previewNumPads = reader->readTagOrAttributeValueInt();
			reader->exitTag("previewNumPads");
		}
		else if (!strcmp(tagName, "preview")) {
			int32_t skipNumCharsAfterRow = 0;

			int32_t startX = 0;
			int32_t startY = 0;
			int32_t endX = kDisplayWidth + kSideBarWidth;
			int32_t endY = kDisplayHeight;

			int32_t width = endX - startX;
			int32_t numCharsToRead = width * 3 * 2;

			if (!reader->prepareToReadTagOrAttributeValueOneCharAtATime()) {
				goto stopLoadingPreview;
			}

			for (int32_t y = startY; y < endY; y++) {
				char const* hexChars = reader->readNextCharsOfTagOrAttributeValue(numCharsToRead);
				if (!hexChars) {
					goto stopLoadingPreview;
				}

				for (int32_t x = startX; x < endX; x++) {
					for (int32_t colour = 0; colour < 3; colour++) {
						imageStore[y][x][colour] = hexToByte(hexChars);
						hexChars += 2;
					}
					imageStore[y][x] = imageStore[y][x].greyOut(6500000);
				}
			}
			goto stopLoadingPreview;
		}
		else {
			reader->exitTag(tagName);
		}
	}
stopLoadingPreview:
	activeDeserializer->closeWriter();
}

void LoadSongUI::displayText(bool blinkImmediately) {

	LoadUI::displayText();

	if (qwertyVisible && !qwertyCurrentlyDrawnOnscreen) {
		FileItem* currentFileItem = getCurrentFileItem();

		drawKeys();
		qwertyCurrentlyDrawnOnscreen = true;
		PadLEDs::sendOutSidebarColours();
	}
}

ActionResult LoadSongUI::padAction(int32_t x, int32_t y, int32_t on) {
	// If QWERTY not visible yet, make it visible now
	if (!qwertyVisible) {
		if (on && !currentUIMode) {
			if (sdRoutineLock) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			qwertyVisible = true;
			displayText(false); // This will also draw the QWERTY keys

			// Process first press only if its not a favourite row press to prevent blind keypresses
			if (y < favouriteRow) {
				return LoadUI::padAction(x, y, on);
			}
		}
	}

	// Only process the QWERTY keypress if Keyboard is visible to prevent blind keypresses
	else if (qwertyVisible) {
		return LoadUI::padAction(x, y, on);
	}
	return ActionResult::DEALT_WITH;
}

} // namespace deluge::gui
