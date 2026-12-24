/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"
#include "fatfs.hpp"
#include "hid/button.h"
#include "model/global_effectable/output_stage_gain.h"
#include "model/sample/sample.h"
#include "modulation/patch/patch_cable_set.h"
#include "storage/wave_table/wave_table.h"
#include "util/try.h"
#include "util/volume_param_gain.h"
#include <ranges>
#undef __GNU_VISIBLE
#define __GNU_VISIBLE 1 // Makes strcasestr visible. Might already be the reason for the define above
#include "extern.h"
#include "gui/context_menu/sample_browser/kit.h"
#include "gui/context_menu/sample_browser/synth.h"
#include "gui/l10n/l10n.h"
#include "gui/menu_item/horizontal_menu.h"
#include "gui/menu_item/multi_range.h"
#include "gui/menu_item/sample/round_robin.h"
#include "gui/ui/audio_recorder.h"
#include "gui/ui/browser/sample_browser.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/slicer.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/audio_clip_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "gui/waveform/waveform_basic_navigator.h"
#include "gui/waveform/waveform_renderer.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "io/debug/log.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/unipolar_cable.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/synth_mode_traits.h"
#include "processing/source.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "storage/file_item.h"
#include "storage/flash_storage.h"
#include "storage/multi_range/multisample_range.h"
#include "storage/storage_manager.h"
#include "util/d_string.h"
#include "util/functions.h"
#include "util/sample_velocity_parse.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace params = deluge::modulation::params;
using namespace deluge;
using namespace gui;

namespace deluge::gui {

SampleBrowser sampleBrowser{};

char const* allowedFileExtensionsAudio[] = {"WAV", "AIFF", "AIF", NULL};

SampleBrowser::SampleBrowser() {
	fileIcon = deluge::hid::display::OLED::waveIcon;
	title = "Audio files";
	shouldWrapFolderContents = false;
	qwertyAlwaysVisible = false;
	shouldInterpretNoteNamesForThisBrowser = true;
	qwertyCurrentlyDrawnOnscreen = false;
}

bool SampleBrowser::opened() {

	bool success = Browser::opened();
	if (!success) {
		return false;
	}

	qwertyAlwaysVisible = false;

	favouritesManager.setCategory("SAMPLES");
	actionLogger.deleteAllLogs();

	allowedFileExtensions = allowedFileExtensionsAudio;
	allowFoldersSharingNameWithFile = true;
	outputTypeToLoad = OutputType::NONE;
	qwertyVisible = false;
	qwertyCurrentlyDrawnOnscreen = false;

	currentlyShowingSamplePreview = false;

	// Clear the previous overlay before drawing browser content, with browser visibility already reset.
	getRootUI()->renderMainPads(0xFFFFFFFF, PadLEDs::image, PadLEDs::occupancyMask);
	PadLEDs::reassessGreyout(true);
	PadLEDs::sendOutMainPadColours();
	favouritesChanged();

	autoLoadEnabled = false;

	if (display->haveOLED()) {
		fileIndexSelected = 0;
	}

	if (currentUIMode == UI_MODE_AUDITIONING) {
		instrumentClipView.cancelAllAuditioning();
	}

	Error error = StorageManager::initSD();
	if (error != Error::NONE) {
sdError:
		display->displayError(error);
		display->setNextTransitionDirection(0); // Cancel the transition that we'll now not be doing
		return false;
	}

	String currentPath;
	if (getCurrentClip()->type == ClipType::AUDIO) {
		currentPath.set(&soundEditor.getCurrentAudioFileHolder()->filePath);
	}
	else {
		AudioFileHolder* targetHolder = getCurrentInstrumentTargetHolder(false);
		if (targetHolder != nullptr) {
			currentPath.set(&targetHolder->filePath);
		}
	}

	char const* searchFilename;

	// If currentPath is blank, or is somewhere outside of the SAMPLES folder, then default to previously manually
	// loaded sample
	if (currentPath.isEmpty() || memcasecmp(currentPath.get(), "SAMPLES/", 8)) {
		currentPath.set(&lastFilePathLoaded);

		// If that's blank too, then default to SAMPLES folder.
		if (currentPath.isEmpty()) {
			currentDir.set("SAMPLES");
			searchFilename = NULL;
			goto dissectionDone;
		}
	}

	{
		// Must dissect
		char const* currentPathChars = currentPath.get();
		char const* slashAddress = strrchr(currentPathChars, '/');
		if (!slashAddress) {
			searchFilename = currentPathChars;
			currentDir.clear();
		}
		else {
			int32_t slashPos = (uintptr_t)slashAddress - (uintptr_t)currentPathChars;
			searchFilename = &currentPathChars[slashPos + 1];

			currentDir.set(currentPathChars);
			currentDir.shorten(slashPos);
		}
	}

dissectionDone:

	error = arrivedInNewFolder(1, searchFilename, "SAMPLES");
	if (error != Error::NONE) {
		goto sdError;
	}

	indicator_leds::setLedState(IndicatorLED::SYNTH, getCurrentOutputType() == OutputType::SYNTH);
	indicator_leds::setLedState(IndicatorLED::KIT, soundEditor.editingKit());

	indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, false);
	indicator_leds::setLedState(IndicatorLED::SESSION_VIEW, false);
	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);

	// soundEditor.setupShortcutBlink(soundEditor.currentSourceIndex, 5, 0);

	if (currentUIMode == UI_MODE_AUDITIONING) {
		instrumentClipView.cancelAllAuditioning();
	}

	possiblySetUpBlinking();

	return true;
}

void SampleBrowser::possiblySetUpBlinking() {

	if (!qwertyVisible && !currentlyShowingSamplePreview) {
		int32_t x = 0;
		if (getCurrentClip()->type == ClipType::INSTRUMENT) {
			x = soundEditor.currentSourceIndex;
		}
		soundEditor.setupExclusiveShortcutBlink(x, 5);
	}
}

void SampleBrowser::focusRegained() {
	// displayCurrentFilename();
	indicator_leds::setLedState(IndicatorLED::SAVE, false); // In case returning from delete-file context menu
	if (display->have7SEG()) {
		displayText(); // In case returning from delete-file context menu
	}
}

void SampleBrowser::folderContentsReady(int32_t entryDirection) {

	// If just one file, there's no prefix.
	if (fileItems.getNumElements() <= 1) {
		numCharsInPrefix = 0;
	}

	else {
		numCharsInPrefix = 65535;
		FileItem* currentFileItem = getCurrentFileItem();

		char const* currentFilenameChars = currentFileItem->filename.get();

		for (int32_t f = 0; numCharsInPrefix && f < fileItems.getNumElements(); f++) {
			FileItem* fileItem = (FileItem*)fileItems.getElementAddress(f);

			for (int32_t i = 0; i < numCharsInPrefix; i++) {
				char const* thisFileName = fileItem->filename.get();
				if (!thisFileName[i] || thisFileName[i] != currentFilenameChars[i]) {
					numCharsInPrefix = i;
					break;
				}
			}
		}
	}

	previewIfPossible(entryDirection);
}

void SampleBrowser::currentFileChanged(int32_t movementDirection) {

	// Can start scrolling right now, while next preview loads
	if (movementDirection && (currentlyShowingSamplePreview || qwertyVisible) && !qwertyAlwaysVisible) {
		qwertyVisible = false;

		uiTimerManager.unsetTimer(TimerName::SHORTCUT_BLINK);

		memset(PadLEDs::transitionTakingPlaceOnRow, 1, sizeof(PadLEDs::transitionTakingPlaceOnRow));
		PadLEDs::horizontal::setupScroll(movementDirection, kDisplayWidth, true);
		currentUIMode = UI_MODE_HORIZONTAL_SCROLL;
	}

	AudioEngine::stopAnyPreviewing();

	previewIfPossible(movementDirection);
}

void SampleBrowser::exitAndNeverDeleteDrum() {
	clearMenuHeadingTo();
	display->setNextTransitionDirection(-1);
	close();
}

void SampleBrowser::exitToMenuHeadingTo() {
	menu_item::HorizontalMenu* parentMenu = parentMenuHeadingTo;
	MenuItem* menuItem = menuItemHeadingTo;
	exitAndNeverDeleteDrum();
	openMenuHeadingTo(parentMenu, menuItem);
}

void SampleBrowser::openMenuHeadingTo(menu_item::HorizontalMenu* parentMenu, MenuItem* menuItem) {
	// A HorizontalMenuGroup can't be drawn as a vertical menu, so only go there if it'll render horizontally
	if (menuItem != nullptr && parentMenu != nullptr
	    && parentMenu->renderingStyle() == menu_item::Submenu::HORIZONTAL) {
		if (isUIOpen(&soundEditor)) {
			closeUI(&soundEditor);
		}

		parentMenu->focusChild(menuItem);
		// The browser only opens from a sound's file selector, so this goes back to a drum's menu - or a synth's,
		// for which this changes nothing. The sound editor was closed just above, so AFFECT ENTIRE would otherwise
		// decide again, and might pick the kit's.
		soundEditor.setup(getCurrentClip(), parentMenu, 0, SoundEditor::KitTarget::DRUM);
		soundEditor.enterOrUpdateSoundEditor(true);
	}
}

// Will "delete drum if possible".
void SampleBrowser::exitAction() {
	UI* redrawUI = nullptr;

	// No file was chosen, so don't jump to the horizontal menu next time a file is chosen from some other route
	clearMenuHeadingTo();

	display->setNextTransitionDirection(-1);
	if (!isUIOpen(&soundEditor)) {
		// If no file was selected, the user wanted to get out of creating this Drum.
		// Only if some unassigned Drums
		if (soundEditor.editingKit() && getCurrentKit()->getFirstUnassignedDrum(getCurrentInstrumentClip())
		    && soundEditor.getCurrentAudioFileHolder()->filePath.isEmpty()) {
			instrumentClipView.deleteDrum((SoundDrum*)soundEditor.currentSound);
			redrawUI = &instrumentClipView;
		}
	}

	Browser::exitAction();

	if (redrawUI) {
		uiNeedsRendering(redrawUI);
	}
}

void SampleBrowser::graphicsRoutine() {
	// During the horizontal slide-in transition, PadLEDs::image is owned by the scroll animation. Don't overwrite it
	// with the swept wavetable frame — let the scroll complete first, then we resume animating from the next tick.
	// Nor over the qwerty keyboard while it's showing.
	if (currentUIMode == UI_MODE_HORIZONTAL_SCROLL || qwertyVisible) {
		Browser::graphicsRoutine();
		return;
	}
	// While a wavetable preview is running, draw the slice it's at each graphics tick (~15 ms), from the position the
	// audio engine publishes. Only send the pads to the PIC when the picture has actually changed.
	float pos = 0.0f;
	WaveTable* wt = AudioEngine::getPreviewWavetableState(&pos);
	if (wt == nullptr) {
		Browser::graphicsRoutine();
		return;
	}
	RGB frame[kDisplayHeight][kDisplayWidth + kSideBarWidth];
	if (!waveformRenderer.renderWaveTableSlice(wt, pos, wavetableRange, frame)) {
		return;
	}
	bool changed = false;
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		if (memcmp(frame[y], PadLEDs::image[y], kDisplayWidth * sizeof(RGB)) != 0) {
			memcpy(PadLEDs::image[y], frame[y], kDisplayWidth * sizeof(RGB));
			changed = true;
		}
	}
	if (changed) {
		PadLEDs::sendOutMainPadColours();
	}
}

ActionResult SampleBrowser::timerCallback() {

	if (currentUIMode == UI_MODE_HOLDING_BUTTON_POTENTIAL_LONG_PRESS) {
		currentUIMode = UI_MODE_NONE;
		if (fileIndexSelected >= 0) {

			char const* errorMessage;
			gui::ContextMenu* contextMenu;

			// AudioClip
			if (getCurrentClip()->type == ClipType::AUDIO) {
				display->displayPopup(
				    deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_IMPORT_WHOLE_FOLDER_INTO_AUDIO_CLIP));
			}

			// Kit
			else if (soundEditor.editingKit()) {

				if (canImportWholeKit()) {
					contextMenu = &gui::context_menu::sample_browser::kit;
					goto considerContextMenu;
				}
				else {
					display->displayPopup(deluge::l10n::get(
					    deluge::l10n::String::STRING_FOR_CAN_ONLY_IMPORT_WHOLE_FOLDER_INTO_BRAND_NEW_KIT));
				}
			}

			// Synth
			else {
				contextMenu = &context_menu::sample_browser::synth;

considerContextMenu:
				bool available = contextMenu->setupAndCheckAvailability();

				if (available) { // Not sure if this can currently fail.
					display->setNextTransitionDirection(1);
					openUI(contextMenu);
				}
				else {
					exitUIMode(UI_MODE_HOLDING_BUTTON_POTENTIAL_LONG_PRESS);
				}
			}
		}
		return ActionResult::DEALT_WITH;
	}
	else {
		return Browser::timerCallback();
	}
}

void SampleBrowser::enterKeyPress() {

	FileItem* currentFileItem = getCurrentFileItem();

	if (!currentFileItem) {
		if (display->haveOLED()) {
			display->displayError(Error::FILE_NOT_FOUND);
		}
		else {
			// Make it say "NONE" on numeric Deluge, for consistency with old times.
			display->displayError(Error::NO_FURTHER_FILES_THIS_DIRECTION);
		}
		return;
	}

	AudioEngine::stopAnyPreviewing();

	// If it's a directory...
	if (currentFileItem->isFolder) {

		// Don't allow user to go into TEMP clips folder
		if (currentFileItem->filename.equalsCaseIrrespective("TEMP")
		    && currentDir.equalsCaseIrrespective("SAMPLES/CLIPS")) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_TEMP_FOLDER_CANT_BE_BROWSED));
			return;
		}

		// Extremely weirdly, if we try to just put this inside the parentheses in the next line,
		// it returns an empty string (&nothing). Surely this is a compiler error??
		char const* filenameChars = currentFileItem->filename.get();

		Error error = goIntoFolder(filenameChars);

		if (error != Error::NONE) {
			display->displayError(error);
			clearMenuHeadingTo();
			close(); // Don't use goBackToSoundEditor() because that would do a left-scroll
		}
	}

	// Or if it's an audio file...
	else {

		// If we're here, we know that the file has fully loaded

		// If user wants to slice...
		if (soundEditor.editingKit() && Buttons::isShiftButtonPressed()) {

			// Can only do this for Kit Clips, and for source 0, not 1, AND there has to be only one drum present, which
			// is assigned to the first NoteRow
			if (canImportWholeKit()) {
				display->displayPopup("SLICER");
				openUI(&slicer);
			}
			else {
				display->displayPopup(
				    deluge::l10n::get(deluge::l10n::String::STRING_FOR_CAN_ONLY_USE_SLICER_FOR_BRAND_NEW_KIT));
			}
		}

		// Otherwise, load it normally
		else {
			claimCurrentFile();
		}
	}
}

ActionResult SampleBrowser::backButtonAction() {
	// Stopping the preview frees the preview sample's holder, which a preview cluster load may be using while we're in
	// the card routine, so defer first
	if (sdRoutineLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}
	AudioEngine::stopAnyPreviewing();

	return Browser::backButtonAction();
}

ActionResult SampleBrowser::buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	using namespace deluge::hid::button;

	// Save button, to delete audio file
	if (b == SAVE && Buttons::isShiftButtonPressed()) {
		if (!currentUIMode && on) {
			FileItem* currentFileItem = getCurrentFileItem();
			if (currentFileItem) {
				if (!currentFileItem->isFolder) { // This is an additional requirement only present in this class

					if (inCardRoutine) { // Before stopping the preview - see backButtonAction()
						return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
					}

					AudioEngine::stopAnyPreviewing();

					// Ensure sample isn't used in current song
					String filePath;
					Error error = getCurrentFilePath(&filePath);
					if (error != Error::NONE) {
						display->displayError(error);
						return ActionResult::DEALT_WITH;
					}

					bool allFine = audioFileManager.tryToDeleteAudioFileFromMemoryIfItExists(filePath.get());

					if (!allFine) {
						display->displayPopup(
						    deluge::l10n::get(deluge::l10n::String::STRING_FOR_AUDIO_FILE_IS_USED_IN_CURRENT_SONG));
					}
					else {
						goIntoDeleteFileContextMenu();
					}
				}
			}
		}
	}

	// Horizontal encoder button
	else if (b == X_ENC) {
		if (on) {
			if (isNoUIModeActive()) {
				enterUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON);
			}
		}

		else {
			if (isUIModeActive(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)) {
				exitUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON);
			}
		}
	}

	// Record button
	else if (b == RECORD && audioRecorder.recordingSource == AudioInputChannel::NONE
	         && getCurrentClip()->type != ClipType::AUDIO) {
		if (!on || currentUIMode != UI_MODE_NONE) {
			return ActionResult::DEALT_WITH;
		}
		if (inCardRoutine) { // Before stopping the preview - see backButtonAction()
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}

		AudioEngine::stopAnyPreviewing();

		bool success = changeUISideways(&audioRecorder); // If this fails, we will become the current UI again
		if (success) {
			renderingNeededRegardlessOfUI();
			audioRecorder.process();
		}
	}

	// Load button: toggle auto-load (only for non-audio clips)
	else if (b == LOAD && getCurrentClip()->type != ClipType::AUDIO) {
		if (!on) {
			autoLoadEnabled = !autoLoadEnabled;
			indicator_leds::setLedState(IndicatorLED::LOAD, autoLoadEnabled);
		}
	}
	else if (b == KEYBOARD && on) {
		qwertyAlwaysVisible = !qwertyAlwaysVisible;
		indicator_leds::setLedState(IndicatorLED::KEYBOARD, qwertyAlwaysVisible);
		qwertyVisible = qwertyAlwaysVisible;
		if (qwertyVisible) {
			qwertyCurrentlyDrawnOnscreen = true;
			drawKeys();
		}
	}
	else {
		return Browser::buttonAction(b, on, inCardRoutine);
	}

	return ActionResult::DEALT_WITH;
}

bool SampleBrowser::mustLoadAsSample() {
	if (targetRoundRobinSlot > 0) {
		return true;
	}
	return getCurrentClip()->type != ClipType::AUDIO && soundEditor.currentSource != nullptr
	       && deluge::gui::menu_item::sample::sourceUsesVariants(*soundEditor.currentSource);
}

bool SampleBrowser::canImportWholeKit() {
	// Folder-to-kit and slicing rebuild drums, so never from a variant slot's browser.
	return (soundEditor.editingKit() && soundEditor.currentSourceIndex == 0 && targetRoundRobinSlot == 0
	        && (SoundDrum*)getCurrentInstrumentClip()->noteRows.getElement(0)->drum == soundEditor.currentSound
	        && (!getCurrentKit()->firstDrum->next));
}

Error SampleBrowser::getCurrentFilePath(String* path) {
	Error error;

	path->set(&currentDir);
	int32_t oldLength = path->getLength();
	if (oldLength) {
		error = path->concatenateAtPos("/", oldLength);
		if (error != Error::NONE) {
gotError:
			path->clear();
			return error;
		}
	}

	FileItem* currentFileItem = getCurrentFileItem();

	error = path->concatenate(&currentFileItem->filename);
	if (error != Error::NONE) {
		goto gotError;
	}

	return Error::NONE;
}

bool SampleBrowser::getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) {

	if (currentlyShowingSamplePreview || qwertyVisible || getRootUI() == &keyboardScreen) {
		*cols = 0b10;
	}
	else {
		*cols = 0xFFFFFFFE;
	}

	return true;
}

namespace {
/// The target Sound's VELOCITY -> LOCAL_VOLUME patch cable, or nullptr if it has none.
PatchCable* targetVelocityToVolumeCable(ParamManagerForTimeline* paramManager) {
	PatchCableSet* cables = paramManager->getPatchCableSet();
	for (int32_t c = 0; c < cables->numPatchCables; c++) {
		PatchCable& cable = cables->patchCables[c];
		if (cable.from == PatchSource::VELOCITY && cable.destinationParamDescriptor.isJustAParam()
		    && cable.destinationParamDescriptor.getJustTheParam() == params::LOCAL_VOLUME) {
			return &cable;
		}
	}
	return nullptr;
}
} // namespace

void SampleBrowser::previewIfPossible(int32_t movementDirection) {

	/*
	// Was this in case they've already turned the knob further?
	if (movementDirection && movementDirection * Encoders::encoders[ENCODER_THIS_CPU_SELECT].pos > 0 &&
	numFilesFoundInRightDirection > 1) { D_PRINTLN("returned 1"); return;
	}
	*/

	bool didDraw = false;

	FileItem* currentFileItem = getCurrentFileItem();

	// Preview the WAV file, if we're allowed
	if (currentFileItem && !currentFileItem->isFolder) {

		String filePath;
		Error error = getCurrentFilePath(&filePath);
		if (error != Error::NONE) {
			display->displayError(error);
			return;
		}

		// This more formally does the thing that actually was happening accidentally for ages, as found by Michael B.
		lastFilePathLoaded.set(&filePath);

		bool shouldActuallySound = false;

		// Decide if we're actually going to sound it.
		if (!instrumentClipView.fileBrowserShouldNotPreview) {
			switch (FlashStorage::sampleBrowserPreviewMode) {
			case PREVIEW_ONLY_WHILE_NOT_PLAYING:
				if (playbackHandler.playbackState) {
					break;
				}
				// No break

			case PREVIEW_ON:
				shouldActuallySound = true;
				break;
			}
		}

		// Work out the volume the sample will play at once it's loaded into the current instrument / kit-row, so the
		// preview can match it (issue #1591). That's the target Sound's own volume, plus the output stages the preview
		// skips by rendering outside the song: the song's volume stage in Song::renderAudio() and, for a kit, the kit's
		// output volume and the fixed gain of its output stage. Master FX in renderSongFX() apply to both.
		//
		// Not modelled: the kit's filter resonance, which setupFilterSetConfig() folds into its post-FX volume in
		// GlobalEffectableForClip::renderOutput(). A resonant kit will still preview slightly off.
		AudioEngine::PreviewVolume previewVolume = AudioEngine::PreviewVolume::neutral();

		// Only a target Sound - a synth or kit row - is modelled. With none, e.g. when browsing for an audio clip, the
		// preview keeps its neutral volume: an AudioOutput's own volume stage isn't modelled, so applying the song's
		// alone wouldn't bring it any closer.
		if (shouldActuallySound && soundEditor.currentSound != nullptr && soundEditor.currentParamManager != nullptr
		    && soundEditor.currentParamManager->containsAnyMainParamCollections()) {
			// The output stages' combined gain, in the pos domain of util/volume_param_gain.h. The song's volume stage
			// halves its volume - about -6 dB at neutral song volume.
			int32_t outputGainPos = kVolumeParamUnityPos;
			if (currentSong != nullptr) {
				int32_t songVolumeParam =
				    currentSong->paramManager.getUnpatchedValueForRender(params::UNPATCHED_VOLUME);
				outputGainPos = multiplyGainPos(volumeParamToGainPos(songVolumeParam), songOutputStageGainPos());
			}

			previewVolume.volumePostFX =
			    soundEditor.currentParamManager->getPatchedValueForRender(params::GLOBAL_VOLUME_POST_FX);
			previewVolume.localVolume = soundEditor.currentParamManager->getPatchedValueForRender(params::LOCAL_VOLUME);

			// The preview drum always notes on at velocity 64, so matching both the depth and the polarity of this
			// cable makes the preview's final per-voice volume match the target's. The polarity matters as much as
			// the depth: at velocity 64 a bipolar cable contributes nothing, while a unipolar one contributes about
			// half its depth.
			PatchCable* velocityCable = targetVelocityToVolumeCable(soundEditor.currentParamManager);
			if (velocityCable != nullptr && velocityCable->polarity == Polarity::UNIPOLAR) {
				// A unipolar cable adds to the level rather than scaling it, so it wouldn't survive the output gain
				// being folded into LOCAL_VOLUME below. Fold its contribution at velocity 64 (half the source) into
				// LOCAL_VOLUME first instead.
				int32_t range = paramRanges[params::LOCAL_VOLUME];
				int32_t offset = deluge::modulation::unipolar::offset(1 << 30, velocityCable->param.getCurrentValue(),
				                                                      deluge::modulation::unipolar::kOne, range);
				int64_t preset = previewVolume.localVolume + (static_cast<int64_t>(offset) << 32) / range;
				previewVolume.localVolume = static_cast<int32_t>(std::clamp<int64_t>(
				    preset, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max()));
				previewVolume.velocityCableDepth = 0;
			}
			else if (velocityCable != nullptr) {
				previewVolume.velocityCableDepth = velocityCable->param.getCurrentValue();
				previewVolume.velocityCablePolarity = velocityCable->polarity;
			}
			else {
				previewVolume.velocityCableDepth = 0;
			}

			if (getCurrentOutputType() == OutputType::KIT) {
				ParamManagerForTimeline& kitParamManager = getCurrentInstrumentClip()->paramManager;
				if (kitParamManager.containsAnyParamCollectionsIncludingExpression()) {
					int32_t kit_volume_param = kitParamManager.getUnpatchedValueForRender(params::UNPATCHED_VOLUME);
					// The kit's output stage halves its volume, adds a baseline and passes through the filter set's
					// gain adjustment - about -6 dB at neutral kit volume.
					outputGainPos =
					    multiplyGainPos(outputGainPos, multiplyGainPos(volumeParamToGainPos(kit_volume_param),
					                                                   kitOutputStageGainPos()));
				}
			}

			// Fold the output gain into LOCAL_VOLUME first: it sits at neutral by default, so it has more than the
			// headroom the maximum output gain demands. Anything that doesn't fit - only possible when the Sound's own
			// local volume is already boosted - spills into GLOBAL_VOLUME_POST_FX.
			VolumeParamGain local = applyGainToVolumeParam(previewVolume.localVolume, outputGainPos);
			previewVolume.localVolume = local.param;
			previewVolume.volumePostFX =
			    applyGainToVolumeParam(previewVolume.volumePostFX, local.remainingGainPos).param;
		}

		// soundEditor.currentSource is stale when browsing for an audio clip.
		bool asWavetable = getCurrentClip()->type != ClipType::AUDIO && soundEditor.currentSource != nullptr
		                   && soundEditor.currentSource->oscType == OscType::WAVETABLE;
		AudioEngine::previewSample(&filePath, &currentFileItem->filePointer, shouldActuallySound, previewVolume,
		                           asWavetable);
		// previewSample may silently fall back to sample mode if the file isn't loadable as a wavetable;
		// re-read the actual mode rather than trusting our asWavetable hint.
		bool previewingAsWavetable = AudioEngine::getPreviewWavetableState(nullptr) != nullptr;

		if (autoLoadEnabled && getCurrentClip()->type != ClipType::AUDIO) {
			// Feature: if Load has been toggled on, then the file will be auto-loaded into the current instrument
			// as if you had confirmed with the Select encoder, but keeping the browser open.
			claimCurrentFile(1, 1, 1, true);
		}

		/*
		if (movementDirection && movementDirection * Encoders::encoders[ENCODER_THIS_CPU_SELECT].pos > 0 &&
		numFilesFoundInRightDirection > 1) { D_PRINTLN("returned 2"); return;
		}
		*/

		// In wavetable-preview mode we animate the LED grid in graphicsRoutine() from the audio-engine's swept slice
		// position, so the still-frame Sample waveform render below is skipped entirely.
		if (previewingAsWavetable) {
			uiTimerManager.unsetTimer(TimerName::SHORTCUT_BLINK);
			wavetableRange = WaveformRenderer::getWaveTableRange(*AudioEngine::getPreviewWavetableState(nullptr));
			currentlyShowingSamplePreview = true; // for cleanup-on-leave logic
			// Mirror the sample-preview path's greyout reassessment; without it the underlying view's pads can be left
			// in a stale greyout state when the preview ends.
			PadLEDs::reassessGreyout(true);

			// Horizontal slide-in matching the sample-preview path: render slice 0 of the new wavetable into
			// imageStore, then hand off to PadLEDs::horizontal::setupScroll. graphicsRoutine() suppresses its
			// per-tick wavetable repaint while UI_MODE_HORIZONTAL_SCROLL is active so it doesn't fight the scroll.
			if (movementDirection && !qwertyAlwaysVisible) {
				WaveTable* wt = AudioEngine::getPreviewWavetableState(nullptr);
				if (wt != nullptr
				    && waveformRenderer.renderWaveTableSlice(wt, 0.0f, wavetableRange, PadLEDs::imageStore)) {
					memset(PadLEDs::transitionTakingPlaceOnRow, 1, sizeof(PadLEDs::transitionTakingPlaceOnRow));
					PadLEDs::horizontal::setupScroll(movementDirection, kDisplayWidth);
					currentUIMode = UI_MODE_HORIZONTAL_SCROLL;
				}
			}

			PadLEDs::sendOutSidebarColours();
			didDraw = true;
		}
		// If the Sample at least loaded, even if we didn't sound it, then try to render its waveform.
		else if (AudioEngine::sampleForPreview->sources[0].ranges.getNumElements() >= 1
		         && AudioEngine::sampleForPreview->sources[0].oscType == OscType::SAMPLE) {
			AudioFile* sample = ((MultisampleRange*)AudioEngine::sampleForPreview->sources[0].ranges.getElement(0))
			                        ->sampleHolder.audioFile;

			if (sample) {
				uiTimerManager.unsetTimer(TimerName::SHORTCUT_BLINK);

				currentlyShowingSamplePreview = true;
				PadLEDs::reassessGreyout(true);

				waveformBasicNavigator.sample = (Sample*)sample;
				waveformBasicNavigator.opened();

				// If want scrolling animation
				if (movementDirection && !qwertyAlwaysVisible) {
					waveformRenderer.renderFullScreen(waveformBasicNavigator.sample, waveformBasicNavigator.xScroll,
					                                  waveformBasicNavigator.xZoom, PadLEDs::imageStore,
					                                  &waveformBasicNavigator.renderData);
					memset(PadLEDs::transitionTakingPlaceOnRow, 1, sizeof(PadLEDs::transitionTakingPlaceOnRow));
					PadLEDs::horizontal::setupScroll(movementDirection, kDisplayWidth);

					currentUIMode = UI_MODE_HORIZONTAL_SCROLL;
				}

				// Or if want instant snap render
				else {
					if ((qwertyVisible && !qwertyCurrentlyDrawnOnscreen) || qwertyAlwaysVisible) {
						drawKeys();
					}
					else if (!qwertyVisible) {
						waveformRenderer.renderFullScreen(waveformBasicNavigator.sample, waveformBasicNavigator.xScroll,
						                                  waveformBasicNavigator.xZoom, PadLEDs::image,
						                                  &waveformBasicNavigator.renderData);
						PadLEDs::sendOutMainPadColours();
					}
					qwertyCurrentlyDrawnOnscreen = qwertyVisible;
				}
				PadLEDs::sendOutSidebarColours(); // For greyout (wait what?)

				didDraw = true;
			}
		}
	}

	// If did not just preview a sample...
	if (!didDraw) {

		// But if we need to get rid of whatever was onscreen...
		if ((currentlyShowingSamplePreview || (qwertyCurrentlyDrawnOnscreen && !qwertyVisible))
		    && !qwertyAlwaysVisible) {

			currentlyShowingSamplePreview = false;
			qwertyCurrentlyDrawnOnscreen = qwertyVisible;

			if (movementDirection) {
				getRootUI()->renderMainPads(0xFFFFFFFF, PadLEDs::imageStore, PadLEDs::occupancyMaskStore);
				//((ViewScreen*)getRootUI())->renderToStore(0, true, false);
				if (getRootUI() != &keyboardScreen) {
					PadLEDs::reassessGreyout(true);
				}
				memset(PadLEDs::transitionTakingPlaceOnRow, 1, sizeof(PadLEDs::transitionTakingPlaceOnRow));
				PadLEDs::horizontal::setupScroll(movementDirection, kDisplayWidth);
				currentUIMode = UI_MODE_HORIZONTAL_SCROLL;
			}

			possiblySetUpBlinking();
		}
	}
}

void SampleBrowser::scrollFinished() {
	exitUIMode(UI_MODE_HORIZONTAL_SCROLL);
}

void SampleBrowser::displayCurrentFilename() {
	if (fileIndexSelected == -1) {
		display->setText("----");
	}

	else {}
}

ActionResult SampleBrowser::padAction(int32_t x, int32_t y, int32_t on) {

	// Allow auditioning
	if (x == kDisplayWidth + 1) {
		if (getRootUI() == &instrumentClipView) {
			return instrumentClipView.padAction(x, y, on);
		}
	}

	// Mute pads - exit UI
	else if (x == kDisplayWidth) { // !currentlyShowingSamplePreview ||
possiblyExit:
		if (on && !currentUIMode) {
			if (sdRoutineLock) { // Before stopping the preview - see backButtonAction()
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			AudioEngine::stopAnyPreviewing();
			exitAction();
		}
	}

	else {
		// If qwerty not visible yet, make it visible
		if (!qwertyVisible) {
			if (on && !currentUIMode) {
				if (sdRoutineLock) {
					return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
				}

				qwertyVisible = true;

				uiTimerManager.unsetTimer(TimerName::SHORTCUT_BLINK);
				PadLEDs::reassessGreyout(true);

				drawKeys();

				qwertyCurrentlyDrawnOnscreen = true;

				enteredTextEditPos = 0;
				displayText(false);

				// Process first press only if its not a favourite row press to prevent blind keypresses
				if (y < favouriteRow) {
					return Browser::padAction(x, y, on);
				}
			}
		}
		// Only process the QWERTY keypress if Keyboard is visible to prevent blind keypresses
		else if (qwertyVisible) {
			return Browser::padAction(x, y, on);
		}
		else {
			return ActionResult::DEALT_WITH;
		}
	}

	return ActionResult::DEALT_WITH;
}

AudioFileHolder* SampleBrowser::getCurrentInstrumentTargetHolder(bool createIfNeeded) {
	if (getCurrentClip()->type == ClipType::AUDIO) {
		return soundEditor.getCurrentAudioFileHolder();
	}

	MultisampleRange* range = static_cast<MultisampleRange*>(soundEditor.currentMultiRange);
	if (range == nullptr) {
		return nullptr;
	}

	if (targetRoundRobinSlot == 0) {
		return range->getAudioFileHolder();
	}

	SampleHolderForVoice* holder = range->getVariantHolder(targetRoundRobinSlot);
	if (holder == nullptr && createIfNeeded && range->canPopulateAlternateSlot(targetRoundRobinSlot - 1)) {
		holder = range->ensureAlternateHolder(targetRoundRobinSlot - 1);
		if (holder != nullptr && targetRoundRobinSlot > range->rrCount) {
			range->rrCount = targetRoundRobinSlot;
		}
	}

	return static_cast<AudioFileHolder*>(holder);
}

Error SampleBrowser::claimAudioFileForInstrument(bool makeWaveTableWorkAtAllCosts) {
	soundEditor.cutSound();

	// Remember whether this claim is about to create a brand-new alternate slot, so a failed load
	// can remove it again - an empty slot would otherwise silently mute every Nth trigger.
	MultisampleRange* rangeForCleanup = nullptr;
	if (targetRoundRobinSlot > 0 && getCurrentClip()->type != ClipType::AUDIO) {
		auto* range = static_cast<MultisampleRange*>(soundEditor.currentMultiRange);
		if (range != nullptr && !range->hasAlternateLoaded(targetRoundRobinSlot - 1)) {
			rangeForCleanup = range;
		}
	}

	AudioFileHolder* holder = getCurrentInstrumentTargetHolder();
	if (holder == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	holder->setAudioFile(nullptr);
	Error error = getCurrentFilePath(&holder->filePath);
	if (error == Error::NONE) {
		error = holder->loadFile(soundEditor.currentSource->sampleControls.isCurrentlyReversed(), true, true,
		                         CLUSTER_ENQUEUE, nullptr, makeWaveTableWorkAtAllCosts);
	}

	if (error != Error::NONE && rangeForCleanup != nullptr
	    && rangeForCleanup->hasAlternateLoaded(targetRoundRobinSlot - 1)) {
		rangeForCleanup->clearAlternateSlot(targetRoundRobinSlot - 1);
	}

	return error;
}

Error SampleBrowser::claimAudioFileForAudioClip() {
	soundEditor.cutSound();

	AudioFileHolder* holder = soundEditor.getCurrentAudioFileHolder();
	holder->setAudioFile(nullptr);
	Error error = getCurrentFilePath(&holder->filePath);
	if (error != Error::NONE) {
		return error;
	}

	bool reversed = getCurrentAudioClip()->sampleControls.isCurrentlyReversed();
	error = holder->loadFile(reversed, true, true);

	// If there's a pre-margin, we want to set an attack-time
	if (error == Error::NONE && ((SampleHolder*)holder)->startPos) {
		getCurrentAudioClip()->attack = kAudioClipDefaultAttackIfPreMargin;
	}

	return error;
}

// This display-> any (rare) specific errors generated, then spits out just a boolean success.
// For the "may" arguments, 0 means no; 1 means auto; 2 means do definitely as the user has specifically requested it.
bool SampleBrowser::claimCurrentFile(int32_t mayDoPitchDetection, int32_t mayDoSingleCycle, int32_t mayDoWaveTable,
                                     bool loadWithoutExiting) {

	if (getCurrentClip()->type == ClipType::AUDIO) {
		if (getCurrentClip()->getCurrentlyRecordingLinearly()) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CLIP_IS_RECORDING));
			return false;
		}
	}

	display->displayLoadingAnimationText("Working");

	Error error;

	// If for AudioClip...
	if (getCurrentClip()->type == ClipType::AUDIO) {

		error = claimAudioFileForAudioClip();
		if (error != Error::NONE) {
removeLoadingAnimationAndGetOut:
			display->removeLoadingAnimation();
			display->displayError(error);
			return false;
		}

		AudioClip* clip = getCurrentAudioClip();

		// load sample with time stretching
		uint64_t lengthInSamplesAt44 = (uint64_t)clip->sampleHolder.getDurationInSamples(true) * kSampleRate
		                               / ((Sample*)clip->sampleHolder.audioFile)->sampleRate;
		uint32_t sampleLengthInTicks = (lengthInSamplesAt44 << 32) / currentSong->timePerTimerTickBig;

		int32_t newLength = 3;
		while (newLength * 1.41 < sampleLengthInTicks) {
			newLength <<= 1;
		}

		int32_t oldLength = clip->loopLength;

		clip->loopLength = newLength;
		clip->originalLength = newLength;
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		clip->lengthChanged(modelStack, oldLength);

		// load sample without time stretching
		// audioClipView.adjustLoopLength(clip->sampleHolder.getLoopLengthAtSystemSampleRate(true));

		clip->sampleHolder.transpose = 0;
		clip->sampleHolder.cents = 0;
		clip->sampleControls.reversed = false;
		clip->sampleControls.invertReversed = false;
	}

	// Otherwise, we're something to do with an Instrument...
	else {

		soundEditor.currentSound->killAllVoices(); // We used to only do this if osc type wasn't already SAMPLE...

		bool makeWaveTableWorkAtAllCosts =
		    (mayDoWaveTable == 2) || (mayDoSingleCycle == 2)
		    || synth_mode::limitsToRingmoddableOscTypes(soundEditor.currentSound->synthMode);

		// An oscillator with variants can only hold samples: forcing WAVETABLE would convert the whole
		// oscillator and destroy them. The load menu hides those options; this catches any other route.
		if (makeWaveTableWorkAtAllCosts && mustLoadAsSample()) {
			display->removeLoadingAnimation();
			display->displayPopup(l10n::get(l10n::String::STRING_FOR_PARAMETER_NOT_APPLICABLE));
			return false;
		}

		int32_t numTypesTried = 0;

		// If we already know we want to try doing WaveTable...
		if (makeWaveTableWorkAtAllCosts
		    || (mayDoWaveTable == 1 && soundEditor.currentSource->oscType == OscType::WAVETABLE)) {
doLoadAsWaveTable:
			numTypesTried++;

			/*
			// If multiple Ranges, then forbid the changing from Sample to WaveTable.
			if (soundEditor.currentSource->ranges.getNumElements() > 1
			        && soundEditor.currentSource->oscType == OscType::SAMPLE) {
#if ALPHA_OR_BETA_VERSION
			    if (mayDoWaveTable == 2) FREEZE_WITH_ERROR("E425");
#endif
			    goto doLoadAsSample;
			}
			*/
			OscType current_osc_type = soundEditor.currentSource->getOscType();

			soundEditor.currentSource->setOscType(OscType::WAVETABLE);

			error = claimAudioFileForInstrument(makeWaveTableWorkAtAllCosts);
			if (error != Error::NONE) {
				// If word has come back that this file isn't wanting to load as a WaveTable...
				if (error == Error::FILE_NOT_LOADABLE_AS_WAVETABLE
				    || error == Error::FILE_NOT_LOADABLE_AS_WAVETABLE_BECAUSE_STEREO) {

					// If that was what the user really specified they wanted, and we couldn't do it, then we have to
					// tell them no.
					if (mayDoWaveTable == 2 || numTypesTried > 1
					    || synth_mode::limitsToRingmoddableOscTypes(soundEditor.currentSound->synthMode)) {
						goto removeLoadingAnimationAndGetOut;
					}

					// Or if they don't really mind, just load it as a Sample.
					else {
						goto doLoadAsSample;
					}
				}

				// Or any other error...
				else {
					goto removeLoadingAnimationAndGetOut;
				}
			}

			// Alright, if we're still here, it was successfully loaded as a WaveTable!

			// if oscillator wasn't already a wavetable, update custom knob assignments, otherwise leave as is
			if (current_osc_type != OscType::WAVETABLE) {
				if (soundEditor.currentSourceIndex == 0) { // Osc 1
					soundEditor.currentSound->modKnobs[7][1].paramDescriptor.setToHaveParamOnly(
					    params::LOCAL_OSC_A_WAVE_INDEX);

					if (!soundEditor.currentSound->modKnobs[7][0].paramDescriptor.isSetToParamWithNoSource(
					        params::LOCAL_OSC_B_WAVE_INDEX)) {
						soundEditor.currentSound->modKnobs[7][0].paramDescriptor.setToHaveParamAndSource(
						    params::LOCAL_OSC_A_WAVE_INDEX, PatchSource::LFO_LOCAL_1);
					}
				}
				else { // Osc 2
					soundEditor.currentSound->modKnobs[7][0].paramDescriptor.setToHaveParamOnly(
					    params::LOCAL_OSC_B_WAVE_INDEX);
				}
				getCurrentOutput()->modKnobMode = 7;
			}
			view.setKnobIndicatorLevels(); // Visually update.
			view.setModLedStates();
		}

		// Or if we want to first try doing it as a Sample (not a WaveTable)...
		else {
			numTypesTried++;
doLoadAsSample:
			/*
			// If multiple Ranges, then forbid the changing from WaveTable to Sample.
			if (soundEditor.currentSource->ranges.getNumElements() > 1
			        && soundEditor.currentSource->oscType == OscType::WAVETABLE) {
#if ALPHA_OR_BETA_VERSION
			    if (!mayDoWaveTable) FREEZE_WITH_ERROR("E426");
#endif
			    goto doLoadAsWaveTable;
			}
			*/

			soundEditor.currentSource->setOscType(OscType::SAMPLE);

			error = claimAudioFileForInstrument();
			if (error != Error::NONE) {
				goto removeLoadingAnimationAndGetOut;
			}

			// Fetch the holder only after setOscType() and the claim - converting from WAVETABLE reallocates
			// the ranges array, so any holder pointer taken earlier would dangle.
			AudioFileHolder* targetHolder = getCurrentInstrumentTargetHolder();
			if (targetHolder == nullptr) {
				error = Error::INSUFFICIENT_RAM;
				goto removeLoadingAnimationAndGetOut;
			}
			SampleHolderForVoice* targetSampleHolder = static_cast<SampleHolderForVoice*>(targetHolder);

			Sample* sample = (Sample*)targetHolder->audioFile;

			// If the file was actually clearly a wavetable file, and we're allowed to load one, then go do that
			// instead. Never do this on an oscillator with variants though - converting the source to
			// WAVETABLE would destroy them all.
			if (mayDoWaveTable && numTypesTried <= 1 && !mustLoadAsSample()
			    && sample->fileExplicitlySpecifiesSelfAsWaveTable) {
				goto doLoadAsWaveTable;
			}

			bool doingSingleCycleNow = false;

			int32_t mSec = sample->getLengthInMSec();

			// Skip repeat-mode inference for alternate round-robin slots — the mode was already set
			// for the primary slot and should not be overwritten by loading an additional layer.
			if (targetRoundRobinSlot == 0) {
				// If 20ms or less, and we're not a kit, then we'd like to be a single-cycle waveform.
				if (!soundEditor.editingKit() && (mayDoSingleCycle == 2 || (mayDoSingleCycle == 1 && mSec <= 20))) {

					// Ideally, we'd like to use the wavetable engine for this single-cycle-ness - unless that
					// would cost the oscillator its variants.
					if (mayDoWaveTable && numTypesTried <= 1 && !mustLoadAsSample() && sample->numChannels == 1
					    && sample->lengthInSamples >= kWavetableMinCycleSize
					    && sample->lengthInSamples <= kWavetableMaxCycleSize) {

						makeWaveTableWorkAtAllCosts = true; // So that the loading functions don't just chicken out when
						                                    // it doesn't look all that wavetabley.
						goto doLoadAsWaveTable;
					}

					// Otherwise, set play mode to LOOP, and we'll just do single-cycle as a sample. (This is now pretty
					// rare.)
					soundEditor.currentSource->repeatMode = SampleRepeatMode::LOOP;
					doingSingleCycleNow = true;
				}

				// If time stretching or looping on (or we just decided to do single-cycle, above), leave that the case
				if (soundEditor.currentSource->repeatMode == SampleRepeatMode::STRETCH
				    || isLoopingRepeatMode(soundEditor.currentSource->repeatMode)) {}

				// Otherwise...
				else {

					// If source file had loop points set...
					if (sample->fileLoopEndSamples) {

						// If this led to an actual loop end pos, with more waveform after it, and the sample's not too
						// long, we can do a ONCE.
						if (targetSampleHolder->loopEndPos && mSec < 2002) {
							soundEditor.currentSource->repeatMode = SampleRepeatMode::ONCE;
						}
						else {
							soundEditor.currentSource->repeatMode = SampleRepeatMode::LOOP;
						}
					}

					else {

						// If 2 seconds or less, set play mode to ONCE. Otherwise, CUT.
						soundEditor.currentSource->repeatMode =
						    (mSec < 2002) ? SampleRepeatMode::ONCE : SampleRepeatMode::CUT;
					}
				}
			}

			// If Kit...
			if (soundEditor.editingKit()) {

				SoundDrum* drum = (SoundDrum*)soundEditor.currentSound;

				// Only rename the drum when loading the primary sample, not an alternate slot.
				if (targetRoundRobinSlot == 0) {
					autoDetectSideChainSending(drum, soundEditor.currentSource, enteredText.get());

					// Give Drum no name, momentarily. We don't want it to show up when we're searching for duplicates
					drum->drumName.clear();

					String newName;
					if (!numCharsInPrefix || display->haveOLED()) {
						newName.set(&enteredText);
					}
					else {
						error = newName.set(&enteredText.get()[numCharsInPrefix]);
						if (error != Error::NONE) {
							goto removeLoadingAnimationAndGetOut;
						}
					}

					Kit* kit = getCurrentKit();

					// Ensure Drum name isn't a duplicate, and if need be, make a new name from the fileNamePostPrefix.
					if (kit->getDrumFromName(newName.get())) {

						error = kit->makeDrumNameUnique(&newName, 2);
						if (error != Error::NONE) {
							goto removeLoadingAnimationAndGetOut;
						}
					}

					drum->drumName = newName.get();
				}
			}

			// If a synth...
			else {

				// Detect pitch
				if (mayDoPitchDetection) {
					bool shouldMinimizeOctaves = (soundEditor.currentSource->ranges.getNumElements() == 1);

					targetSampleHolder->setTransposeAccordingToSamplePitch(shouldMinimizeOctaves, doingSingleCycleNow);
				}

				else {
					// Otherwise, reset pitch. Popular request, late 2022.
					// https://forums.synthstrom.com/discussion/4814/v4-0-1-after-loading-a-non-c-sample-into-synth-reloading-the-sample-as-basic-doesnt-reset-pitch
					targetSampleHolder->transpose = 0;
					targetSampleHolder->setCents(0);
				}
			}

			// Anyway, by now we know we've loaded as a Sample, not a Wavetable.
			// So remove WaveTable gold knob assignments.
			bool anyChange = false;
			int32_t p = params::LOCAL_OSC_A_WAVE_INDEX + soundEditor.currentSourceIndex;
			if (soundEditor.currentSound->modKnobs[7][0].paramDescriptor.getJustTheParam() == p) {
				soundEditor.currentSound->modKnobs[7][0].paramDescriptor.setToHaveParamOnly(
				    params::UNPATCHED_BITCRUSHING + params::UNPATCHED_START);
				anyChange = true;
			}
			if (soundEditor.currentSound->modKnobs[7][1].paramDescriptor.getJustTheParam() == p) {
				soundEditor.currentSound->modKnobs[7][1].paramDescriptor.setToHaveParamOnly(
				    params::UNPATCHED_SAMPLE_RATE_REDUCTION + params::UNPATCHED_START);
				anyChange = true;
			}

			if (anyChange) {
				getCurrentOutput()->modKnobMode = 1;
				view.setKnobIndicatorLevels(); // Visually update.
				view.setModLedStates();
			}
		}

		audioFileIsNowSet();

		getCurrentInstrument()->beenEdited();

		// If there was only one MultiRange, don't go back to the range menu (that's the BOT-TOP thing).
		if (soundEditor.currentSource->ranges.getNumElements() <= 1 && soundEditor.navigationDepth
		    && soundEditor.menuItemNavigationRecord[soundEditor.navigationDepth - 1] == &menu_item::multiRangeMenu) {
			soundEditor.navigationDepth--;
		}
	}

	if (!loadWithoutExiting) {
		exitToMenuHeadingTo();
		uiNeedsRendering(&audioClipView);
		display->removeWorkingAnimation();
	}
	else {
		// Staying in the browser (auto-load), so nothing redraws over the animation. On 7SEG only
		// removeLoadingAnimation() pops it, revealing the filename beneath - removeWorkingAnimation() is a no-op there.
		display->removeLoadingAnimation();
	}
	return true;
}

void SampleBrowser::autoDetectSideChainSending(SoundDrum* drum, Source* source, char const* fileName) {

	// If this looks like a kick, make it send to sidechain. Otherwise, no change
	if (source->repeatMode == SampleRepeatMode::ONCE && (strcasestr(fileName, "kick") || strcasestr(fileName, "bd"))) {
		drum->sideChainSendLevel = 2147483647;
	}
}

void SampleBrowser::audioFileIsNowSet() {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* modelStack = soundEditor.getCurrentModelStack(modelStackMemory);
	ParamCollectionSummary* summary = modelStack->paramManager->getPatchedParamSetSummary();
	PatchedParamSet* paramSet = (PatchedParamSet*)summary->paramCollection;
	int32_t paramId = params::LOCAL_OSC_A_VOLUME + soundEditor.currentSourceIndex;
	ModelStackWithAutoParam* modelStackWithParam =
	    modelStack->addParam(paramSet, summary, paramId, &paramSet->params[paramId]);

	// Reset osc volume, if it's not automated and was at 0. Wait but that will only do it for the current
	// ParamManager... there could be other ones...
	if (!modelStackWithParam->autoParam->containsSomething(-2147483648)) {
		modelStackWithParam->autoParam->setCurrentValueWithNoReversionOrRecording(modelStackWithParam, 2147483647);

		// Hmm crap, we probably still do need to notify...
		//((ParamManagerBase*)soundEditor.currentParamManager)->setPatchedParamValue(params::LOCAL_OSC_A_VOLUME +
		// soundEditor.currentSourceIndex, 2147483647, 0xFFFFFFFF, 0, soundEditor.currentSound, currentSong,
		// getCurrentClip(), false);
	}
}

bool pitchGreaterOrEqual(Sample* a, Sample* b) {
	return (a->midiNote >= b->midiNote);
}

bool filenameGreaterOrEqual(Sample* a, Sample* b) {
	shouldInterpretNoteNames = true;
	octaveStartsFromA = false;
	return (strcmpspecial(a->filePath.get(), b->filePath.get()) >= 0);
}

bool filenameGreaterOrEqualOctaveStartingFromA(Sample* a, Sample* b) {
	shouldInterpretNoteNames = true;
	octaveStartsFromA = true;
	return (strcmpspecial(a->filePath.get(), b->filePath.get()) >= 0);
}

void sortSamples(bool (*sortFunction)(Sample*, Sample*), int32_t numSamples, Sample*** sortAreas, int32_t* readArea,
                 int32_t* writeArea) {
	int32_t numComparing = 1;

	int32_t whichComparison = 0;

	// Go through various iterations of numComparing
	while (numComparing < numSamples) {

		AudioEngine::routineWithClusterLoading();

		// And now, for this selected comparison size, do a number of comparisions
		for (int32_t whichComparison = 0; whichComparison * numComparing * 2 < numSamples; whichComparison++) {

			int32_t a = numComparing * (whichComparison * 2);
			int32_t b = numComparing * (whichComparison * 2 + 1);

			for (int32_t writeI = numComparing * whichComparison * 2;
			     writeI < numComparing * (whichComparison + 1) * 2 && writeI < numSamples; writeI++) {
				Sample* sampleA = sortAreas[*readArea][a];
				Sample* sampleB = sortAreas[*readArea][b];

				Sample** sampleWrite = &sortAreas[*writeArea][writeI];

				if (b < numComparing * (whichComparison + 1) * 2 && b < numSamples
				    && (a >= numComparing * (whichComparison * 2 + 1) || sortFunction(sampleA, sampleB))) {
					*sampleWrite = sampleB;
					b++;
				}
				else {
					*sampleWrite = sampleA;
					a++;
				}
			}
		}

		*readArea = 1 - *readArea;
		*writeArea = 1 - *writeArea;
		numComparing *= 2;
	}
}

int32_t getNumTimesIncorrectSampleOrderSeen(int32_t numSamples, Sample** samples) {

	int32_t timesIncorrectOrderSeen = 0;

	for (int32_t s = 1; s < numSamples; s++) {
		Sample* sampleA = samples[s - 1];
		Sample* sampleB = samples[s];

		if (sampleB->midiNote < sampleA->midiNote) {
			timesIncorrectOrderSeen++;
		}
	}

	D_PRINT("timesIncorrectOrderSeen: %d", timesIncorrectOrderSeen);

	return timesIncorrectOrderSeen;
}

bool SampleBrowser::loadAllSamplesInFolder(bool detectPitch, int32_t* getNumSamples, Sample*** getSortArea,
                                           bool* getDoingSingleCycle, int32_t* getPrefixAndDirLength) {

	String dirToLoad;
	Error error;

	FileItem* currentFileItem = getCurrentFileItem();

	char const* previouslyViewedFilename = "";

	if (currentFileItem->isFolder) {
		error = getCurrentFilePath(&dirToLoad);
		if (error != Error::NONE) {
			display->displayError(error);
			return false;
		}
	}
	else {
		dirToLoad.set(&currentDir);
		previouslyViewedFilename = currentFileItem->filename.get();
	}

	staticDIR = D_TRY_CATCH(FatFS::Directory::open(dirToLoad.get()), error, {
		display->displayError(Error::SD_CARD);
		return false;
	});

	int32_t numSamples = 0;

	bool doingSingleCycle = true; // Until we find a sample too long

	float commonMIDINote = -2; // -2 means no data yet. -3 means multiple different ones

	if (false) {
removeReasonsFromSamplesAndGetOut:
		// Remove reasons from any samples we loaded in just before
		for (int32_t e = 0; e < audioFileManager.audioFiles.getNumElements(); e++) {
			AudioFile* audioFile = (AudioFile*)audioFileManager.audioFiles.getElement(e);

			if (audioFile->type == AudioFileType::SAMPLE) {
				Sample* thisSample = (Sample*)audioFile;

				// If this sample is one of the ones we loaded a moment ago...
				if (thisSample->partOfFolderBeingLoaded) {
					thisSample->partOfFolderBeingLoaded = false;
#if ALPHA_OR_BETA_VERSION
					if (thisSample->numReasonsToBeLoaded <= 0) {
						FREEZE_WITH_ERROR("E213"); // I put this here to try and catch an E004 Luc got
					}
#endif
					thisSample->removeReason("E392"); // Remove that temporary reason we added
				}
			}
		}

		display->displayError(error);
		return false;
	}

	AudioEngine::routineWithClusterLoading();

	int32_t numCharsInPrefixForFolderLoad = 65535;

	String filePath;
	filePath.set(&dirToLoad);
	int32_t dirWithSlashLength = filePath.getLength();
	if (dirWithSlashLength) {
		filePath.concatenateAtPos("/", dirWithSlashLength);
		dirWithSlashLength++;
	}

	while (true) {
		audioFileManager.loadAnyEnqueuedClusters();
		FilePointer thisFilePointer;

		/* Read a directory item */
		std::tie(staticFNO, thisFilePointer) = D_TRY_CATCH(staticDIR.read_and_get_filepointer(), error, {
			break; // break on error
		});

		if (staticFNO.fname[0] == 0) {
			break; // Break on end of dir
		}
		if (staticFNO.fname[0] == '.') {
			continue; // Ignore dot entry
		}
		if (staticFNO.fattrib & AM_DIR) {
			continue; // Ignore folders
		}
		if (!isAudioFilename(staticFNO.fname)) {
			continue; // Ignore anything that's not an audio file
		}

		// This is a usable audio file

		// Keep investigating if there's a common prefix to all files in this folder.
		// currentFilename will be set to the name of the first file in the folder, or another one we looked at more
		// recently
		if (numSamples > 0) {

			for (int32_t i = 0; i < numCharsInPrefixForFolderLoad; i++) {
				if (!staticFNO.fname[i] || staticFNO.fname[i] != previouslyViewedFilename[i]) {
					numCharsInPrefixForFolderLoad = i;
					break;
				}
			}
		}

		filePath.concatenateAtPos(staticFNO.fname, dirWithSlashLength);

		// We really want to be able to pass a file pointer in here
		auto* newSample = static_cast<Sample*>(
		    audioFileManager.getAudioFileFromFilename(filePath, true, &error, &thisFilePointer, AudioFileType::SAMPLE));
		if (error != Error::NONE || newSample == nullptr) {
			// Clean up any samples we loaded in this folder load attempt
			staticDIR.close();
			goto removeReasonsFromSamplesAndGetOut;
		}

		newSample->addReason();
		newSample->partOfFolderBeingLoaded = true;
		if (newSample->getLengthInMSec() > 20) {
			doingSingleCycle = false;
		}

		if (commonMIDINote == -2) {
			commonMIDINote = newSample->midiNoteFromFile;
		}
		else if (commonMIDINote >= -1) {
			if (commonMIDINote != newSample->midiNoteFromFile) {
				commonMIDINote = -3;
			}
		}

		numSamples++;
	}
	staticDIR.close();

	if (getPrefixAndDirLength) {
		// If just one file, there's no prefix.
		if (numSamples <= 1) {
			numCharsInPrefixForFolderLoad = 0;
		}

		*getPrefixAndDirLength = dirWithSlashLength + numCharsInPrefixForFolderLoad;
	}

	// Ok, the samples are now all in memory.

	D_PRINT("loaded from folder: %d", numSamples);

	// If all samples were tagged with the same MIDI note, we get suspicious and delete them - a
	// keyboard-spanning library where every file claims the same root note means a broken exporter
	// stamped them all identically. Exception: with round-robin variants available, a folder of at
	// most kMaxRoundRobinSlots files all tagged with the same note is exactly the shape of a
	// deliberately prepared round-robin set (up to 4 takes of one sound), so trust the tags - the
	// grouping below then stacks them into one zone deterministically, without relying on DSP pitch
	// detection of e.g. drum transients to land every take on the same note.
	bool allTaggedWithSameNote = (numSamples > 1 && commonMIDINote >= 0);
	bool keepingTagsForRoundRobin = allTaggedWithSameNote && numSamples <= kMaxRoundRobinSlots;
	bool discardingMIDINoteFromFile = allTaggedWithSameNote && !keepingTagsForRoundRobin;

	Sample** sortArea = (Sample**)GeneralMemoryAllocator::get().allocMaxSpeed(numSamples * sizeof(Sample*) * 2);
	if (!sortArea) {
		error = Error::INSUFFICIENT_RAM;
		goto removeReasonsFromSamplesAndGetOut;
	}

	Sample** thisSamplePointer = sortArea;

	// Go through each sample in memory that was from the folder in question, adding them to our pointer list
	int32_t sampleI = 0;
	for (int32_t e = 0; e < audioFileManager.audioFiles.getNumElements(); e++) {
		AudioFile* audioFile = (AudioFile*)audioFileManager.audioFiles.getElement(e);

		if (audioFile->type == AudioFileType::SAMPLE) {

			Sample* thisSample = (Sample*)audioFile;
			// If this sample is one of the ones we loaded a moment ago...
			if (thisSample->partOfFolderBeingLoaded) {
				thisSample->partOfFolderBeingLoaded = false;

				if (discardingMIDINoteFromFile) {
					thisSample->midiNoteFromFile = -1;
				}

				if (detectPitch) {
					thisSample->workOutMIDINote(doingSingleCycle);
				}

				*thisSamplePointer = thisSample;
				sampleI++;
				thisSamplePointer++;

				if (sampleI == numSamples) {
					break; // Just for safety
				}
			}
		}
	}

	numSamples = sampleI; // In case it's lower now, e.g. due to some samples' pitch detection failing

	D_PRINTLN("successfully detected pitch: %d", numSamples);

	Sample** sortAreas[2];
	sortAreas[0] = sortArea;
	sortAreas[1] = &sortArea[numSamples];

	int32_t readArea = 0;
	int32_t writeArea = 1;

	// Sort by filename
	sortSamples(filenameGreaterOrEqual, numSamples, sortAreas, &readArea, &writeArea);

	// If detecting pitch, do all of that
	if (detectPitch) {

#define NOTE_CHECK_ERROR_MARGIN 0.75

		int32_t badnessRatingFromC = getNumTimesIncorrectSampleOrderSeen(numSamples, sortAreas[readArea]);
		if (!badnessRatingFromC) {
			goto allSorted; // If that's all fine, we're done
		}

		// If the Samples are in precisely the wrong order, something's happened like we've been interpretting a dash
		// (-) in the filenames as a minus sign. Just reverse the order.
		if (badnessRatingFromC == numSamples - 1) {
			for (int32_t s = 0; s < (numSamples >> 1); s++) {
				Sample* temp = sortAreas[readArea][s];
				sortAreas[readArea][s] = sortAreas[readArea][numSamples - 1 - s];
				sortAreas[readArea][numSamples - 1 - s] = temp;
			}
			goto allSorted;
		}

		/*
		// Try sorting from A instead
		sortSamples(filenameGreaterOrEqualOctaveStartingFromA, numSamples, sortAreas, &readArea, &writeArea);
		int32_t badnessRatingFromA = getNumTimesIncorrectSampleOrderSeen(numSamples, sortAreas[readArea]);
		if (!badnessRatingFromA) goto allSorted; // If that's all fine, we're done

		// If from A was actually worse than C, go back
		if (badnessRatingFromA >= badnessRatingFromC) {

		    // But if C is actually bad enough, we might conclude that the filenames are irrelevant
		    if ((badnessRatingFromC * 3) > numSamples) goto justSortByPitch;

		    D_PRINTLN("going back to ordering from C");
		    sortSamples(filenameGreaterOrEqual, numSamples, sortAreas, &readArea, &writeArea);
		}

		// Or if A is better...
		else {

		    // But if A is still actually bad enough, we might conclude that the filenames are irrelevant
		    if ((badnessRatingFromA * 3) > numSamples) goto justSortByPitch;
		}
		*/

		// Ok, we're here, the samples are optimally ordered by file, but, the pitch is out.
		D_PRINTLN("sample order by file finalized");

		float prevNote = sortAreas[readArea][0]->midiNote; // May be MIDI_NOTE_ERROR

		for (int32_t s = 1; s < numSamples; s++) {

			prevNote += 1;

			Sample* thisSample = sortAreas[readArea][s];

			float noteHere = thisSample->midiNote;
			if (noteHere == MIDI_NOTE_ERROR) {
				continue;
			}

			if (noteHere < prevNote - NOTE_CHECK_ERROR_MARGIN) {

				// Ok, this one's lower than the last. Who's wrong?

				// If we correct backwards, how many would we have to redo?
				int32_t numIncorrectBackwards = 0;

				for (int32_t t = s - 1; t >= 0; t--) {
					Sample* thatSample = sortAreas[readArea][t];
					if (thatSample->midiNote == MIDI_NOTE_ERROR) {
						continue;
					}
					if (thatSample->midiNote < noteHere + t - s + NOTE_CHECK_ERROR_MARGIN) {
						break;
					}

					numIncorrectBackwards++; // If we're here, this note would have to be marked as incorrect
				}

				// Ok, and if we corrected forwards, how many?
				int32_t numIncorrectForwards = 1;

				for (int32_t t = s + 1; t < numSamples; t++) {
					Sample* thatSample = sortAreas[readArea][t];
					if (thatSample->midiNote == MIDI_NOTE_ERROR) {
						continue;
					}
					if (thatSample->midiNote >= prevNote + t - s - NOTE_CHECK_ERROR_MARGIN) {
						break;
					}

					numIncorrectForwards++;
				}

				// If we decide to correct backwards...
				if (numIncorrectBackwards < numIncorrectForwards) {
					for (int32_t t = s - 1; t >= 0; t--) {
						Sample* thatSample = sortAreas[readArea][t];
						if (thatSample->midiNote == MIDI_NOTE_ERROR) {
							continue;
						}
						if (thatSample->midiNote < noteHere + t - s + NOTE_CHECK_ERROR_MARGIN) {
							break;
						}

						thatSample->midiNote = MIDI_NOTE_ERROR;
					}
				}

				// Or if we decide to correct forwards...
				else {
					thisSample->midiNote = MIDI_NOTE_ERROR;
					for (int32_t t = s + 1; t < numSamples; t++) {
						Sample* thatSample = sortAreas[readArea][t];
						if (thatSample->midiNote == MIDI_NOTE_ERROR) {
							continue;
						}
						if (thatSample->midiNote >= prevNote + t - s - NOTE_CHECK_ERROR_MARGIN) {
							break;
						}

						thatSample->midiNote = MIDI_NOTE_ERROR;
					}
					continue; // Keep the old prevNote
				}
			}

			prevNote = noteHere;
		}

		prevNote = MIDI_NOTE_ERROR;

		// Ok, we've now marked a bunch of samples as having the incorrect pitch, which we know because it doesn't match
		// the filename order. So go through and correct them, now that we've got a better idea of the range they should
		// fit in.
		for (int32_t s = 0; s < numSamples; s++) {
			Sample* thisSample = sortAreas[readArea][s];

			if (thisSample->midiNote != MIDI_NOTE_ERROR) {
				prevNote = thisSample->midiNote;
				continue;
			}

			float nextNote = 999;
			for (int32_t t = s + 1; t < numSamples; t++) {
				Sample* thatSample = sortAreas[readArea][t];
				if (thatSample->midiNote != MIDI_NOTE_ERROR) {
					nextNote = thatSample->midiNote - t + s;
					break;
				}
			}

			prevNote += 1;

			// Ok, we got a range to search within
			float minFreqHz;
			if (prevNote < 0) {
				minFreqHz = 20;
			}
			else {
				minFreqHz = powf(2, ((prevNote - NOTE_CHECK_ERROR_MARGIN) - 69) / 12) * 440;
			}

			float maxFreqHz;
			if (nextNote == 999) {
				maxFreqHz = 10000;
			}
			else {
				maxFreqHz = powf(2, ((nextNote + NOTE_CHECK_ERROR_MARGIN) - 69) / 12) * 440;
			}

			// If maxFreqHz is too low, it's likely no use to us, and the whole mission's probably messed up, so just
			// call this one an error. Hopefully I can improve this one day. See Michael B's Mellotron samples
			if (maxFreqHz < minFreqHz) {
				thisSample->midiNote = MIDI_NOTE_ERROR;
				continue;
			}

			D_PRINT("redoing, limited to %d to %d", minFreqHz, maxFreqHz);

			thisSample->workOutMIDINote(doingSingleCycle, minFreqHz, maxFreqHz, false);

			// If didn't work, see if we can pretend we're looking for 1 octave higher, where there'd probably be a
			// harmonic too. This can help if the fundamental isn't visible - it worked on Leo's piano samples before I
			// realised that those harmonics had just been deleted by my aggressive use of a threshold
			if (thisSample->midiNote == MIDI_NOTE_ERROR) {
				minFreqHz *= 2;
				maxFreqHz *= 2;

				D_PRINTLN("pretending an octave up...");

				thisSample->workOutMIDINote(doingSingleCycle, minFreqHz, maxFreqHz, false);

				if (thisSample->midiNote != MIDI_NOTE_ERROR) {
					thisSample->midiNote -= 12;
					goto gotNote;
				}
			}

			// If success
			else {
gotNote:
				prevNote = thisSample->midiNote;
			}
		}

justSortByPitch:
		// We've done all the correcting we can. Now re-sort by pitch
		sortSamples(pitchGreaterOrEqual, numSamples, sortAreas, &readArea, &writeArea);
	}

allSorted:
	// All sorted! If the sorted values have ended up in the secondary area, move them back to the first
	if (readArea == 1) {
		memcpy(sortArea, &sortArea[numSamples], numSamples * sizeof(Sample*));
	}

	if (getSortArea) {
		*getSortArea = sortArea;
	}
	if (getNumSamples) {
		*getNumSamples = numSamples;
	}
	if (getDoingSingleCycle) {
		*getDoingSingleCycle = doingSingleCycle;
	}

	return true;
}

namespace {
/// Folder import: the samples of one note, waiting to become one zone - the first as its sample, the rest as its
/// round-robin variants - once the next note shows where the zone ends.
struct SampleGroup {
	static constexpr int32_t kMaxMembers = kMaxSampleTable + 1;
	Sample* members[kMaxMembers];
	uint8_t velocities[kMaxMembers];
	bool hasVelocity[kMaxMembers];
	int32_t count = 0;
};

/// Folder import: what the primary samples add up to, for choosing the repeat mode afterwards.
struct FolderImportTotals {
	int32_t totalMSec = 0;
	int32_t numWithFileLoopPoints = 0;
	int32_t numWithResultingLoopEndPoints = 0;
};

/// If every member of a multi-sample group carries an explicit "velNNN"-style velocity tag,
/// split the full 1-127 range between them - boundaries at the midpoints between consecutive
/// parsed values, mirroring how topNote boundaries are derived from adjacent MIDI notes
/// - and switch this zone to Velocity mode. A group with any untagged member is left at the
/// Cycle default with every slot's velocity range at its own 1-127 default: a missing tag
/// means "assume full velocity" for that one slot, which would match every velocity and make
/// any split meaningless anyway, so there's no useful partial case to handle here.
void applyVelocityTags(MultisampleRange* range, const SampleGroup& group) {
	if (group.count <= 1) {
		return;
	}
	for (int32_t m = 0; m < group.count; m++) {
		if (!group.hasVelocity[m]) {
			return;
		}
	}

	uint8_t rangeMin[SampleGroup::kMaxMembers];
	uint8_t rangeMax[SampleGroup::kMaxMembers];
	// Files sharing a tag are takes of one layer and share its band. If they all share one, there
	// is only the one layer and nothing for velocity to choose between: leave the zone cycling.
	if (computeVelocityLayerBoundaries(group.velocities, group.count, rangeMin, rangeMax) > 1) {
		for (int32_t m = 0; m < group.count; m++) {
			range->setVelocityRange(m, rangeMin[m], rangeMax[m]);
		}
		range->rrMode = MultisampleRange::RRMode::Velocity;
	}
}

/// Folder import: what the import keeps about a sample beside it, moved along with it whenever the samples are
/// reordered.
struct FolderSample {
	uint32_t takeKey;     // getSampleTakeKey() of its file name
	uint8_t numTakes = 0; // On the first take of a sound, how many takes it has (1 for a file on its own). 0 on the
	                      // sound's other takes.
	bool hadNote = false; // Synth import: whether it had a note of its own before its sound's takes were put on one
	float noteShift = 0;  // Synth import: how far its own note was from the one its takes were put on
};

/// Folder import: a FolderSample for each of `samples`, in the same order, with its take key worked out. nullptr if
/// there's no memory for it. Free it with delugeDealloc().
FolderSample* aboutFolderSamples(Sample** samples, int32_t numSamples) {
	auto* about =
	    static_cast<FolderSample*>(GeneralMemoryAllocator::get().allocMaxSpeed(numSamples * sizeof(FolderSample)));
	if (about == nullptr) {
		return nullptr;
	}
	for (int32_t s = 0; s < numSamples; s++) {
		if (!(s & 31)) {
			AudioEngine::routineWithClusterLoading();
		}
		new (&about[s]) FolderSample{.takeKey = getSampleTakeKey(getFileNameFromEndOfPath(samples[s]->filePath.get()))};
	}
	return about;
}

/// Folder import: gives up on the samples it read in, when there's no memory to go on.
void dropFolderSamples(Sample** samples, int32_t numSamples) {
	for (int32_t s = 0; s < numSamples; s++) {
		samples[s]->removeReason("E393"); // Remove that temporary reason added as the folder was read in
	}
	delugeDealloc(samples);
	display->displayError(Error::INSUFFICIENT_RAM);
}

/// Folder import: moves the samples after `first` that are takes of the same sound as it (see
/// areTakesOfSameSample()) up to sit right behind it, keeping the order of everything, and returns how many
/// takes that makes - at most one zone's worth, which it notes in about[first].numTakes. Any further takes stay
/// where they are and are gathered on their own. `about` is reordered with `samples`.
int32_t gatherTakes(Sample** samples, FolderSample* about, int32_t first, int32_t numSamples) {
	char takeName[kMaxSampleTakeNameLength + 1];
	getSampleTakeName(getFileNameFromEndOfPath(samples[first]->filePath.get()), takeName, sizeof(takeName));
	int32_t numTakes = 1;
	for (int32_t s = first + 1; s < numSamples && numTakes < SampleGroup::kMaxMembers; s++) {
		// Most files are told apart by their keys alone, without working out their names
		if (about[s].takeKey != about[first].takeKey
		    || !isTakeOfSample(takeName, getFileNameFromEndOfPath(samples[s]->filePath.get()))) {
			continue;
		}
		int32_t next = first + numTakes;
		Sample* take = samples[s];
		FolderSample aboutTake = about[s];
		memmove(&samples[next + 1], &samples[next], (s - next) * sizeof(Sample*));
		memmove(&about[next + 1], &about[next], (s - next) * sizeof(FolderSample));
		samples[next] = take;
		about[next] = aboutTake;
		numTakes++;
	}
	about[first].numTakes = numTakes;
	return numTakes;
}

/// Synth folder import: puts each sound's takes on one note, so they share a zone - its first take whose note was
/// found, from its file or by pitch detection - and puts the samples back in order of note. A drum's takes, or a sound
/// played softly and loudly, are often detected on different notes, or not at all. Takes of one sound stay together
/// in the order of their names. A folder without takes is left exactly as it was. Each take's own note is kept in
/// `about`, which is reordered with `samples`, for giveTakesTheirOwnNotes() to put back once the zones are built.
void putTakesOnOneNote(Sample** samples, FolderSample* about, int32_t numSamples) {
	bool anyTakes = false;
	int32_t numSounds = 0;
	int32_t numTakes;
	for (int32_t s = 0; s < numSamples; s += numTakes) {
		if (!(numSounds++ & 15)) {
			AudioEngine::routineWithClusterLoading();
		}
		numTakes = gatherTakes(samples, about, s, numSamples);
		anyTakes = anyTakes || numTakes > 1;
		float note = MIDI_NOTE_ERROR;
		for (int32_t m = 0; m < numTakes && note == MIDI_NOTE_ERROR; m++) {
			note = samples[s + m]->midiNote;
		}
		for (int32_t m = 0; m < numTakes; m++) {
			Sample* take = samples[s + m];
			about[s + m].hadNote = (take->midiNote != MIDI_NOTE_ERROR);
			about[s + m].noteShift = about[s + m].hadNote ? take->midiNote - note : 0;
			take->midiNote = note;
		}
	}

	if (!anyTakes) {
		return;
	}

	// An insertion sort, which keeps samples on the same note in the order they're in - so a sound's takes stay
	// together
	for (int32_t s = 1; s < numSamples; s++) {
		Sample* sample = samples[s];
		FolderSample aboutSample = about[s];
		int32_t t = s;
		for (; t > 0 && samples[t - 1]->midiNote > sample->midiNote; t--) {
			samples[t] = samples[t - 1];
			about[t] = about[t - 1];
		}
		samples[t] = sample;
		about[t] = aboutSample;
	}
}

/// Synth folder import: once the zones are built and tuned, gives each sample back the note it had before
/// putTakesOnOneNote() - moved by any octave the import corrected since - as a sample keeps its note for as long as
/// it's in memory, and a later load of the file on its own starts from it.
void giveTakesTheirOwnNotes(Sample** samples, FolderSample const* about, int32_t numSamples) {
	for (int32_t s = 0; s < numSamples; s++) {
		if (!about[s].hadNote) {
			samples[s]->midiNote = MIDI_NOTE_ERROR;
		}
		else if (samples[s]->midiNote != MIDI_NOTE_ERROR) {
			samples[s]->midiNote += about[s].noteShift;
		}
	}
}

/// Kit folder import: loads a drum's other takes (`takes.members[1]` onwards) into its zone's variant slots and,
/// if they're tagged with velocities, sets them up as velocity layers. Each take's temporary loading reason is
/// removed, whether or not there was room for it.
void loadTakesIntoVariants(MultisampleRange* range, SampleGroup& takes, bool reversed) {
	for (int32_t m = 1; m < takes.count; m++) {
		SampleHolderForVoice* holder = range->ensureAlternateHolder(range->rrCount);
		if (holder == nullptr) {
			// Out of memory: drop this take and the rest, keeping the slots that did load in step with their tags.
			for (int32_t d = m; d < takes.count; d++) {
				takes.members[d]->removeReason("E395");
			}
			takes.count = m;
			break;
		}
		range->rrCount++;

		Sample* take = takes.members[m];
		holder->filePath.set(&take->filePath);
		holder->setAudioFile(take, reversed, true);
		take->removeReason("E395"); // Remove that temporary reason we added above
	}

	applyVelocityTags(range, takes);
}

/// Finalizes the currently-buffered group into one MultisampleRange (+ alternates for any extra
/// members), now that `finalTopNote` - the true boundary against the *next* distinct group,
/// exactly like the single-sample-per-note topNote this replaces - is known. No-op if no group is
/// pending (e.g. immediately before the very first sample is seen).
void flushSampleGroup(SampleGroup& group, int32_t finalTopNote, bool doingSingleCycle, int32_t& rangeIndex,
                      int32_t& previousGroupTopNote, FolderImportTotals& totals) {
	if (group.count == 0) {
		return;
	}

	MultisampleRange* range;
	if (rangeIndex == 0) {
		range = (MultisampleRange*)soundEditor.currentMultiRange;
	}
	else {
		if (soundEditor.currentSource->ranges.elementSize != sizeof(MultisampleRange)) {
			FREEZE_WITH_ERROR("E431");
		}
		range = (MultisampleRange*)soundEditor.currentSource->ranges.insertMultiRange(
		    rangeIndex); // We know it's gonna succeed
	}

	// Sounds whose zones are kept apart can be on one note: each zone still gets at least one key of its own
	finalTopNote = std::max(finalTopNote, previousGroupTopNote + 1);

	D_PRINT("top note:  %d", finalTopNote);

	range->topNote = finalTopNote;
	bool rangeCoversJustOneNote = (finalTopNote == previousGroupTopNote + 1);

	for (int32_t m = 0; m < group.count; m++) {
		Sample* memberSample = group.members[m];

		SampleHolderForVoice* holder = (m == 0) ? &range->sampleHolder : range->ensureAlternateHolder(range->rrCount);
		if (holder == nullptr) {
			// Out of memory partway through a group - drop this one, same as any other dropped sample.
			memberSample->removeReason("E394");
			continue;
		}
		if (m > 0) {
			range->rrCount++;
		}

		holder->filePath.set(&memberSample->filePath);
		holder->setAudioFile(memberSample, soundEditor.currentSource->sampleControls.isCurrentlyReversed(), true);
		holder->setTransposeAccordingToSamplePitch(false, doingSingleCycle, rangeCoversJustOneNote, finalTopNote);

		// Only the primary feeds the folder-wide length/loop-point stats used below to guess a
		// sensible repeat mode - matching how only one sample per note ever fed them before.
		if (m == 0) {
			totals.totalMSec += memberSample->getLengthInMSec();
			if (memberSample->fileLoopEndSamples) {
				totals.numWithFileLoopPoints++;
			}
			if (holder->loopEndPos) {
				totals.numWithResultingLoopEndPoints++;
			}
		}

		if (ALPHA_OR_BETA_VERSION && memberSample->numReasonsToBeLoaded <= 0) {
			FREEZE_WITH_ERROR("E216"); // I put this here to try and catch an E004 Luc got
		}
		memberSample->removeReason("E394"); // Remove that temporary reason we added above
	}

	applyVelocityTags(range, group);

	rangeIndex++;
	previousGroupTopNote = finalTopNote;
}
} // namespace

bool SampleBrowser::importFolderAsMultisamples() {

	AudioEngine::stopAnyPreviewing();

	display->displayLoadingAnimationText("Working");

	int32_t numSamples;
	bool doingSingleCycle;
	Sample** sortArea;

	bool success = loadAllSamplesInFolder(true, &numSamples, &sortArea, &doingSingleCycle);
	if (!success) {
doReturnFalse:
		display->removeWorkingAnimation();
		return false;
	}

	D_PRINTLN("loaded and sorted samples");

	FolderSample* about = aboutFolderSamples(sortArea, numSamples);
	if (about == nullptr) {
		dropFolderSamples(sortArea, numSamples);
		goto doReturnFalse;
	}
	putTakesOnOneNote(sortArea, about, numSamples);

	AudioEngine::routineWithClusterLoading();

	// Delete all but first pre-existing range
	int32_t oldNumRanges = soundEditor.currentSource->ranges.getNumElements();
	for (int32_t i = oldNumRanges - 1; i >= 1; i--) {
		soundEditor.currentSound->deleteMultiRange(soundEditor.currentSourceIndex, i);
	}

	// If we now want more than one range, be efficient by getting our array of ranges to pre-allocate all the memory
	// it's going to use
	if (numSamples > 1) {
		soundEditor.currentSound->killAllVoices();
		AudioEngine::audioRoutineLocked = true;
		bool success = soundEditor.currentSource->ranges.ensureEnoughSpaceAllocated(numSamples - 1);
		AudioEngine::audioRoutineLocked = false;

		if (!success) {
			for (int32_t s = 0; s < numSamples; s++) {
				Sample* thisSample = sortArea[s];
#if ALPHA_OR_BETA_VERSION
				if (thisSample->numReasonsToBeLoaded <= 0) {
					FREEZE_WITH_ERROR("E215"); // I put this here to try and catch an E004 Luc got
				}
#endif
				thisSample->removeReason("E393"); // Remove that temporary reason we added above
			}
			delugeDealloc(about);
			delugeDealloc(sortArea);
			display->displayError(Error::INSUFFICIENT_RAM);
			goto doReturnFalse;
		}
	}

	soundEditor.setCurrentMultiRange(0);

	AudioEngine::audioRoutineLocked = false;

	// If we've ended up with some samples a whole octave higher than the others, this may be in error
	int32_t whichSampleIsAnOctaveUp = 0;

	if (numSamples) {
		float prevNote = sortArea[0]->midiNote;
		for (int32_t s = 1; s < numSamples; s++) {
			Sample* thisSample = sortArea[s];
			float noteHere = thisSample->midiNote;
			if (noteHere >= prevNote + 12.5 && noteHere <= prevNote + 13.5) {
				if (whichSampleIsAnOctaveUp) {
					goto skipOctaveCorrection;
				}
				else {
					whichSampleIsAnOctaveUp = s;
				}
			}
			else {
				// If there are other intervals of more than a semitone, we can't really take it for granted what's
				// going on, so get out
				if (noteHere >= prevNote + 1.85) {
					D_PRINTLN("aaa");
					uartPrintlnFloat(noteHere - prevNote);
					goto skipOctaveCorrection;
				}
			}

			prevNote = noteHere;
		}

		if (whichSampleIsAnOctaveUp) {
			D_PRINTLN("correcting octaves");
			// Correct earlier ones?
			if (whichSampleIsAnOctaveUp * 2 < numSamples) {
				for (int32_t s = 0; s < whichSampleIsAnOctaveUp; s++) {
					sortArea[s]->midiNote += 12;
				}
			}

			// Or correct later ones?
			else {
				for (int32_t s = whichSampleIsAnOctaveUp; s < numSamples; s++) {
					sortArea[s]->midiNote -= 12;
				}
			}
		}
	}

skipOctaveCorrection:

	int32_t rangeIndex = 0; // Keep this different to the sample index, since several samples sharing a note become
	                        // round-robin alternates of one range rather than each getting their own.

	FolderImportTotals totals;

	if (soundEditor.currentSource->oscType != OscType::SAMPLE) {
		soundEditor.currentSound->killAllVoices();
		soundEditor.currentSource->setOscType(OscType::SAMPLE);
	}

	D_PRINTLN("creating ranges");

	// The first range may already carry round-robin alternates and a mode/velocity configuration
	// from earlier manual use (only ranges[1..] got deleted above) - the loop below is about to
	// repopulate it from the folder's contents, so start from a clean slate rather than mixing stale
	// alternate data with the newly imported set.
	static_cast<MultisampleRange*>(soundEditor.currentMultiRange)->clearAllAlternates(*soundEditor.currentSound);

	// Samples that share a note become round-robin alternates of one shared range instead of each
	// getting - or, as used to happen, silently losing - their own range. A group holds at most
	// kMaxSampleTable + 1 samples (one primary + up to 3 alternates); any further same-note
	// sample is dropped, the same as every duplicate used to be before this existed.
	SampleGroup group;
	int32_t groupNote = 0;         // this group's own rounded note - valid once group.count > 0
	float groupPrimaryNote = 0.0f; // the group's primary's own raw detected note, for boundary math
	bool groupIsTakes = false;     // whether the group is a sound's takes (see putTakesOnOneNote())
	int32_t previousGroupTopNote = MIDI_NOTE_ERROR;

	for (int32_t s = 0; s < numSamples; s++) {

		if (!(s & 31)) {
			AudioEngine::routineWithClusterLoading();
		}

		Sample* thisSample = sortArea[s];

		if (thisSample->midiNote == MIDI_NOTE_ERROR) {
			D_PRINTLN("dismissing 1 sample for which pitch couldn't be detected");
			// TODO: shouldn't we remove a reason here?
			continue;
		}

		int32_t thisNoteRounded = (int32_t)roundf(thisSample->midiNote);
		// A sound's takes keep their zone to themselves: another sound detected on their note gets a zone of its own.
		// Files that are no one's takes share a zone if they're on one note, as ever.
		bool startsOtherSound = about[s].numTakes > 1 || (about[s].numTakes == 1 && groupIsTakes);
		bool startsNewGroup = (group.count == 0) || (thisNoteRounded != groupNote) || startsOtherSound;

		char const* fileNameOnly = getFileNameFromEndOfPath(thisSample->filePath.get());

		if (startsNewGroup) {
			if (group.count > 0) {
				// The previous group now knows its true extent: up to the midpoint with this sample,
				// exactly the boundary a single-sample-per-note zone would have gotten before.
				int32_t finalTopNote = (int32_t)((groupPrimaryNote + thisSample->midiNote) * 0.5f);
				flushSampleGroup(group, finalTopNote, doingSingleCycle, rangeIndex, previousGroupTopNote, totals);
			}

			groupNote = thisNoteRounded;
			groupPrimaryNote = thisSample->midiNote;
			groupIsTakes = about[s].numTakes > 1;
			group.members[0] = thisSample;
			group.hasVelocity[0] = tryParseVelocityFromFilename(fileNameOnly, &group.velocities[0]);
			group.count = 1;
		}
		else if (group.count < SampleGroup::kMaxMembers) {
			group.members[group.count] = thisSample;
			group.hasVelocity[group.count] = tryParseVelocityFromFilename(fileNameOnly, &group.velocities[group.count]);
			group.count++;
		}
		else {
			D_PRINTLN("dropping sample beyond the %d-deep round-robin slot limit for this note",
			          SampleGroup::kMaxMembers);
			thisSample->removeReason("E394");
		}
	}

	flushSampleGroup(group, 32767, doingSingleCycle, rangeIndex, previousGroupTopNote,
	                 totals); // The very last group always extends to the top, same as a lone final sample did before.

	giveTakesTheirOwnNotes(sortArea, about, numSamples);
	delugeDealloc(about);

	numSamples = rangeIndex;

	if (!numSamples) {
		display->displayPopup(
		    deluge::l10n::get(deluge::l10n::String::STRING_FOR_ERROR_CREATING_MULTISAMPLED_INSTRUMENT));
		goto doReturnFalse;
	}

	D_PRINTLN("distinct ranges: %d", numSamples);

	delugeDealloc(sortArea);

	audioFileIsNowSet();

	int32_t averageMSec = totals.totalMSec / numSamples;

	// If source files had loop points set...
	if (totals.numWithFileLoopPoints * 2 >= numSamples) {

		// If this led to an actual loop end pos, with more waveform after it, and the sample's not too long, we can do
		// a ONCE
		if (totals.numWithResultingLoopEndPoints * 2 >= numSamples && averageMSec < 2002) {
			soundEditor.currentSource->repeatMode = SampleRepeatMode::ONCE;
		}
		else {
			soundEditor.currentSource->repeatMode = SampleRepeatMode::LOOP;
		}
	}

	// Or if no loop points set...
	else {
		// If 2 seconds or less, set play mode to ONCE. Otherwise, cut
		soundEditor.currentSource->repeatMode = (averageMSec < 2002) ? SampleRepeatMode::ONCE : SampleRepeatMode::CUT;
	}

	soundEditor.setCurrentMultiRange(numSamples >> 1);

	exitAndNeverDeleteDrum();
	getCurrentInstrument()->beenEdited();

	display->removeWorkingAnimation();
	return true;
}

bool SampleBrowser::importFolderAsKit() {

	AudioEngine::stopAnyPreviewing();

	display->displayLoadingAnimationText("Working");

	int32_t numSamples;
	Sample** sortArea;

	int32_t prefixAndDirLength;
	bool success = loadAllSamplesInFolder(false, &numSamples, &sortArea, nullptr, &prefixAndDirLength);

	if (!success) {
doReturnFalse:
		display->removeWorkingAnimation();
		return false;
	}

	FolderSample* about = aboutFolderSamples(sortArea, numSamples);
	if (about == nullptr) {
		dropFolderSamples(sortArea, numSamples);
		goto doReturnFalse;
	}

	Kit* kit = getCurrentKit();
	SoundDrum* firstDrum = (SoundDrum*)soundEditor.currentSound;

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	{
		ModelStackWithThreeMainThings* modelStack = soundEditor.getCurrentModelStack(modelStackMemory);

		// One row per drum. Samples that are takes of the same drum - their names match once take tags ("rr1",
		// "var1") and velocity tags ("vel40") are taken out - go into that row's variant slots, as a synth's folder
		// import does for samples on the same note.
		int32_t numTakes;
		for (int32_t s = 0; s < numSamples; s += numTakes) {

			numTakes = gatherTakes(sortArea, about, s, numSamples);
			SampleGroup takes;
			for (int32_t m = 0; m < numTakes; m++) {
				takes.members[m] = sortArea[s + m];
				char const* takeName = getFileNameFromEndOfPath(takes.members[m]->filePath.get());
				takes.hasVelocity[m] = tryParseVelocityFromFilename(takeName, &takes.velocities[m]);
			}
			takes.count = numTakes;

			Sample* thisSample = sortArea[s];

			SoundDrum* drum;
			Source* source;
			MultiRange* range;

			// If the first sample...
			if (s == 0) {

				drum = firstDrum;
				source = &drum->sources[0];

				// Ensure osc type is "sample". For the later drums, calling setupAsSample() does this same thing.
				// Done before fetching the range: changing type rebuilds every range at a new address.
				if (soundEditor.currentSource->oscType != OscType::SAMPLE) {
					soundEditor.currentSound->killAllVoices();
					soundEditor.currentSource->setOscType(OscType::SAMPLE);
				}

				range = source->getOrCreateFirstRange();
				if (!range) {
getOut:
					delugeDealloc(about);
					staticDIR.close();
					display->displayError(Error::INSUFFICIENT_RAM);
					goto doReturnFalse;
				}

				ParamCollectionSummary* summary = modelStack->paramManager->getPatchedParamSetSummary();
				ParamSet* paramSet = (ParamSet*)summary->paramCollection;
				int32_t paramId = params::LOCAL_OSC_A_VOLUME + soundEditor.currentSourceIndex;
				ModelStackWithAutoParam* modelStackWithParam =
				    modelStack->addParam(paramSet, summary, paramId, &paramSet->params[paramId]);

				// Reset osc volume, if it's not automated
				if (!modelStackWithParam->autoParam->isAutomated()) {
					modelStackWithParam->autoParam->setCurrentValueWithNoReversionOrRecording(modelStackWithParam,
					                                                                          2147483647);
					//((ParamManagerBase*)soundEditor.currentParamManager)->setPatchedParamValue(params::LOCAL_OSC_A_VOLUME
					//+ soundEditor.currentSourceIndex, 2147483647, 0xFFFFFFFF, 0, firstDrum, currentSong,
					// getCurrentClip(), false);
				}

				drum->killAllVoices();

				// This drum is reused for the first sample of the new kit. Any round-robin variants it had
				// would otherwise stay, and it would alternate between the new sample and them.
				if (source->hasMultisampleRanges()) {
					static_cast<MultisampleRange*>(range)->clearAllAlternates(*drum);
				}
			}

			// Or, for subsequent samples...
			else {

				// Make the Drum and its ParamManager

				ParamManagerForTimeline paramManager;
				Error error = paramManager.setupWithPatching();
				if (error != Error::NONE) {
					goto getOut;
				}

				void* drumMemory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(SoundDrum));
				if (!drumMemory) {
					goto getOut;
				}

				drum = new (drumMemory) SoundDrum();
				source = &drum->sources[0];

				range = source->getOrCreateFirstRange();
				if (!range) {
					drum->~SoundDrum();
					delugeDealloc(drumMemory);
					goto getOut;
				}

				Sound::initParams(&paramManager);

				kit->addDrum(drum);
				drum->setupAsSample(&paramManager);
				drum->nameIsDiscardable = true;
				currentSong->backUpParamManager(drum, getCurrentClip(), &paramManager, true);
			}

			AudioFileHolder* holder = range->getAudioFileHolder();
			holder->setAudioFile(nullptr);
			holder->filePath.set(&thisSample->filePath);
			holder->setAudioFile(thisSample, source->sampleControls.isCurrentlyReversed(), true);

			if (numTakes > 1 && source->hasMultisampleRanges()) {
				loadTakesIntoVariants(static_cast<MultisampleRange*>(range), takes,
				                      source->sampleControls.isCurrentlyReversed());
			}
			else {
				for (int32_t m = 1; m < numTakes; m++) {
					takes.members[m]->removeReason("E395");
				}
			}

			autoDetectSideChainSending(drum, source, thisSample->filePath.get());

			String newName;
			Error error;
			char const* filePathChars = thisSample->filePath.get();
			char const* fileName = getFileNameFromEndOfPath(filePathChars);
			// The prefix every file in the folder shares, which the drum names leave out
			int32_t prefixLength = prefixAndDirLength - (int32_t)(fileName - filePathChars);
			char takeName[kMaxSampleTakeNameLength + 1];
			int32_t takeNameLength = getSampleTakeName(fileName, takeName, sizeof(takeName));
			if (numTakes > 1 && takeNameLength > 0) {
				// Named after the drum rather than its first take. Leave the shared prefix out too, unless that's
				// all the name is - as it is when the folder holds just this drum's takes.
				bool startsWithPrefix =
				    prefixLength > 0 && prefixLength < takeNameLength && strncmp(takeName, fileName, prefixLength) == 0;
				error = newName.set(startsWithPrefix ? &takeName[prefixLength] : takeName);
			}
			else {
				error = newName.set(&filePathChars[prefixAndDirLength]);
				if (error == Error::NONE) {
					char const* newNameChars = newName.get();
					char const* dotAddress = strrchr(newNameChars, '.');
					if (dotAddress) {
						int32_t dotPos = (uintptr_t)dotAddress - (uintptr_t)newNameChars;
						newName.shorten(dotPos);
					}
				}
			}
			if (error == Error::NONE) {

				if (kit->getDrumFromName(newName.get())) {
					error = kit->makeDrumNameUnique(&newName, 2);
					if (error != Error::NONE) {
						goto skipNameStuff;
					}
				}

				drum->drumName = newName.get();
			}
skipNameStuff:

			source->repeatMode =
			    (thisSample->getLengthInMSec() < 2002) ? SampleRepeatMode::ONCE : SampleRepeatMode::CUT;

#if ALPHA_OR_BETA_VERSION
			if (thisSample->numReasonsToBeLoaded <= 0) {
				FREEZE_WITH_ERROR("E217"); // I put this here to try and catch an E004 Luc got
			}
#endif
			thisSample->removeReason("E395");
		}

		delugeDealloc(about);
		delugeDealloc(sortArea);
	}

	// Make NoteRows for all these new Drums
	getCurrentKit()->resetDrumTempValues();
	firstDrum->noteRowAssignedTemp = 1;
	ModelStackWithTimelineCounter* modelStack = (ModelStackWithTimelineCounter*)modelStackMemory;
	getCurrentInstrumentClip()->assignDrumsToNoteRows(modelStack);

	getCurrentInstrument()->beenEdited();

	exitAndNeverDeleteDrum();
	uiNeedsRendering(&instrumentClipView);
	display->removeWorkingAnimation();
	return true;
}

static const uint32_t zoomUIModes[] = {UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON, UI_MODE_AUDITIONING, 0};

ActionResult SampleBrowser::horizontalEncoderAction(int32_t offset) {
	// Or, maybe we want to scroll or zoom around the waveform...
	// Skip this path for wavetable previews: currentlyShowingSamplePreview is set true there so closeUI() walks the
	// stack correctly, but waveformBasicNavigator.sample is never set up on the wavetable path, so dereferencing it
	// in renderFullScreen → findPeaksPerCol would fault. For wavetable previews horizontal scroll falls through to
	// Browser::horizontalEncoderAction (file change).
	if (currentlyShowingSamplePreview && AudioEngine::getPreviewWavetableState(nullptr) == nullptr
	    && (isUIModeActive(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON) || waveformBasicNavigator.isZoomedIn())) {

		// We're quite likely going to need to read the SD card to do either scrolling or zooming
		if (sdRoutineLock) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}

		// Zoom
		if (isUIModeActive(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)) {
			if (isUIModeWithinRange(zoomUIModes)) {
				waveformBasicNavigator.zoom(offset);
			}
		}

		// Scroll
		else if (isUIModeWithinRange(&zoomUIModes[1])) { // Allow during auditioning only
			bool success = waveformBasicNavigator.scroll(offset);

			if (success) {
				waveformRenderer.renderFullScreen(waveformBasicNavigator.sample, waveformBasicNavigator.xScroll,
				                                  waveformBasicNavigator.xZoom, PadLEDs::image,
				                                  &waveformBasicNavigator.renderData);
				PadLEDs::sendOutMainPadColours();
			}
		}
		return ActionResult::DEALT_WITH;
	}
	else {
		qwertyVisible = true;

		uiTimerManager.unsetTimer(TimerName::SHORTCUT_BLINK);
		PadLEDs::reassessGreyout(true);

		drawKeys();

		qwertyCurrentlyDrawnOnscreen = true;

		return Browser::horizontalEncoderAction(offset);
	}
}

ActionResult SampleBrowser::verticalEncoderAction(int32_t offset, bool inCardRoutine) {
	if (Buttons::isShiftButtonPressed()) {
		return Browser::verticalEncoderAction(offset, false);
	}
	// When a wavetable preview is active, "borrow" the vertical encoder to scrub the wave index manually: each
	// detent moves one cycle forward/back, and the auto ping-pong pauses until the user picks a new file
	// (horizontal scroll → stopAnyPreviewing → manual flag cleared).
	float pos;
	if (WaveTable* wt = AudioEngine::getPreviewWavetableState(&pos); wt != nullptr && wt->numCycles > 1) {
		AudioEngine::setPreviewWavetableManualSlicePos(
		    std::clamp(pos + (float)offset, 0.0f, (float)(wt->numCycles - 1)));
		return ActionResult::DEALT_WITH;
	}
	if (getRootUI() == &instrumentClipView) {
		if (Buttons::isShiftButtonPressed() || Buttons::isButtonPressed(deluge::hid::button::X_ENC)) {
			return ActionResult::DEALT_WITH;
		}
		return instrumentClipView.verticalEncoderAction(offset, inCardRoutine);
	}

	return ActionResult::DEALT_WITH;
}

bool SampleBrowser::canSeeViewUnderneath() {
	return !currentlyShowingSamplePreview && !qwertyVisible;
}

bool SampleBrowser::renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) {

	return (qwertyVisible || currentlyShowingSamplePreview);
}

} // namespace deluge::gui
