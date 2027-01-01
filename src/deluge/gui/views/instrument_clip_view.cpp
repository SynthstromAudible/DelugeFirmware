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

#include "gui/views/instrument_clip_view.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "fatfs.hpp"
#include "gui/colour/colour.h"
#include "gui/context_menu/select_scale.h"
#include "gui/context_menu/select_synth_type.h"
#include "gui/context_menu/stem_export/cancel_stem_export.h"
#include "gui/l10n/l10n.h"
#include "gui/menu_item/colour.h"
#include "gui/menu_item/file_selector.h"
#include "gui/menu_item/horizontal_menu.h"
#include "gui/menu_item/multi_range.h"
#include "gui/ui/audio_recorder.h"
#include "gui/ui/browser/sample_browser.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/load/load_instrument_preset_ui.h"
#include "gui/ui/menus.h"
#include "gui/ui/rename/rename_drum_ui.h"
#include "gui/ui/sample_marker_editor.h"
#include "gui/ui/save/save_kit_row_ui.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/automation_view.h"
#include "gui/views/note_clipboard.h"
#include "gui/views/note_edit_math.h"
#include "gui/views/timeline_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "io/debug/log.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_transpose.h"
#include "lib/printf.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence_instrument_clip_multiply.h"
#include "model/consequence/consequence_note_array_change.h"
#include "model/consequence/consequence_note_row_horizontal_shift.h"
#include "model/consequence/consequence_note_row_length.h"
#include "model/drum/drum.h"
#include "model/drum/midi_drum.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/model_stack.h"
#include "model/note/copied_note_row.h"
#include "model/note/note.h"
#include "model/note/note_lock_playback.h"
#include "model/note/note_row.h"
#include "model/scale/utils.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/note_spelling.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_node.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/stem_export/stem_export.h"
#include "storage/audio/audio_file_holder.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/multi_range/multi_range.h"
#include "storage/storage_manager.h"
#include "util/comparison.h"
#include "util/finally.h"
#include "util/functions.h"
#include "util/lookuptables/lookuptables.h"
#include "util/try.h"
#include <algorithm>
#include <array>
#include <limits>
#include <new>
#include <string.h>
#include <vector>

extern "C" {}

using namespace deluge::gui;

namespace deluge::gui {

InstrumentClipView instrumentClipView{};

InstrumentClipView::InstrumentClipView() : numEditPadPresses(0) {

	for (auto& edit_pad_pressed : editPadPresses) {
		edit_pad_pressed.isActive = false;
	}

	for (int32_t y_display = 0; y_display < kDisplayHeight; y_display++) {
		numEditPadPressesPerNoteRowOnScreen[y_display] = 0;
		lastAuditionedVelocityOnScreen[y_display] = 255;
		auditionPadIsPressed[y_display] = 0;
	}

	auditioningSilently = false;
	timeLastEditPadPress = 0;
	// newDrumOptionSelected = false;
	firstCopiedNoteRow = nullptr;

	noteRowBlinking = false;
	noteRowFlashOn = false;
}

bool InstrumentClipView::opened() {

	openedInBackground();

	focusRegained();

	return true;
}

void InstrumentClipView::openedInBackground() {
	bool rendering_to_store = (currentUIMode == UI_MODE_ANIMATION_FADE);

	recalculateColours();

	AudioEngine::routineWithClusterLoading();

	AudioEngine::logAction("InstrumentClipView::beginSession 2");

	if (rendering_to_store) {
		renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[kDisplayHeight], &PadLEDs::occupancyMaskStore[kDisplayHeight],
		               true);
		renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[kDisplayHeight], &PadLEDs::occupancyMaskStore[kDisplayHeight]);
	}
	else {
		uiNeedsRendering(this);
	}
	getCurrentInstrumentClip()->onKeyboardScreen = false;
	getCurrentClip()->onAutomationClipView = false;
}

// Initializes some stuff to begin a new editing session
void InstrumentClipView::focusRegained() {
	ClipView::focusRegained();

	auditioningSilently = false; // Necessary?
	// The Session button release that would normally clear this can be missed if the view changed while it was held.
	sessionMacroSidebarActive = false;

	InstrumentClipMinder::focusRegained();

	setLedStates();
}

void InstrumentClipView::displayOrLanguageChanged() {
	InstrumentClipMinder::displayOrLanguageChanged();
}

void InstrumentClipView::setLedStates() {
	indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
	InstrumentClipMinder::setLedStates();
}

ActionResult InstrumentClipView::commandLearnUserScale() {
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (!clip->inScaleMode) {
		commandEnterScaleMode();
	}
	NoteSet notes = currentSong->anchorsInScaleModeClips(currentSong->key);
	currentSong->setScaleNotes(notes);
	recalculateColours();
	uiNeedsRendering(this);
	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(SpecificMidiDevice::Hook::HOOK_ON_CHANGE_SCALE);
	display->popupTextTemporary("USER");
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandSelectScale() {
	using namespace deluge::gui::context_menu;
	if (selectScale.setupAndCheckAvailability()) {
		openUI(&selectScale);
	}
	return ActionResult::DEALT_WITH;
}

void InstrumentClipView::onScaleChanged() {
	recalculateColours();
	uiNeedsRendering(this);
	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(SpecificMidiDevice::Hook::HOOK_ON_CHANGE_SCALE);
}

ActionResult InstrumentClipView::commandFlashRootNote() {
	calculateDefaultRootNote(); // Calculate it now so we can show the user even before they've
	                            // released the button
	flashDefaultRootNoteOn = false;
	flashDefaultRootNote();
	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(SpecificMidiDevice::Hook::HOOK_ON_CHANGE_SCALE);
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandEnterScaleModeWithRoot(uint8_t root) {
	cancelAllAuditioning();
	enterScaleMode(root);
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandChangeRootNote(uint8_t yDisplay) {
	// uiTimerManager.unsetTimer(TimerName::DEFAULT_ROOT_NOTE);
	cancelAllAuditioning();

	int32_t oldYVisual = getYVisualFromYDisplay(yDisplay);
	int32_t newRootNote = getCurrentInstrumentClip()->getYNoteFromYVisual(oldYVisual, currentSong);

	setupChangingOfRootNote(newRootNote, yDisplay);
	currentSong->displayCurrentRootNoteAndScaleName();

	recalculateColours();
	uiNeedsRendering(this);

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(SpecificMidiDevice::Hook::HOOK_ON_CHANGE_ROOT_NOTE);

	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandEnterScaleMode() {
	enterScaleMode();
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandExitScaleMode() {
	exitScaleMode();
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	using namespace deluge::hid::button;

	// Intentionally not dealt with yet. Learn can lead to a copy or a midi learn and we don't know which
	// is coming yet
	if (b == LEARN && !inCardRoutine) {
		deluge::gui::noteClipboard.learnButton(on);
	}

	maybeStartShortcutOverview(b, on);

	// Scale mode button
	if (b == SCALE_MODE && currentUIMode != UI_MODE_HOLDING_LOAD_BUTTON) {
		return handleScaleButtonAction(on, inCardRoutine);
	}

	// Song view button
	else if (b == SESSION_VIEW) {
		if (on) {
			if (currentUIMode == UI_MODE_NONE) {
				currentUIMode = UI_MODE_HOLDING_SONG_BUTTON;
				timeSongButtonPressed = AudioEngine::audioSampleTimer;
				// The macro sidebar colours are only drawn once the press passes the long-press threshold, so a short
				// press can transition straight to Session without flashing them. Macro pad presses still work
				// immediately, as they always have.
				sessionMacroSidebarActive = false;
				indicator_leds::setLedState(IndicatorLED::SESSION_VIEW, true);
				uiTimerManager.setTimerSamples(TimerName::UI_SPECIFIC, kShortPressTime);
			}
		}
		else {
			if (!isUIModeActive(UI_MODE_HOLDING_SONG_BUTTON)) {
				return ActionResult::DEALT_WITH;
			}
			uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			exitUIMode(UI_MODE_HOLDING_SONG_BUTTON);

			bool sidebarNeedsClearing = sessionMacroSidebarActive;
			sessionMacroSidebarActive = false;

			if ((int32_t)(AudioEngine::audioSampleTimer - timeSongButtonPressed) >= (int32_t)kShortPressTime) {
				if (sidebarNeedsClearing) {
					uiNeedsRendering(this, 0, 0xFFFFFFFF);
				}
				indicator_leds::setLedState(IndicatorLED::SESSION_VIEW, false);
				return ActionResult::DEALT_WITH;
			}

			ClipMinder::transitionToArrangerOrSession();
		}
	}

	// Clip view button
	else if (b == CLIP_VIEW) {
		D_PRINTLN("InstrumentClipView::buttonAction(CLIP_VIEW) %d", (int)b);
		if (on && currentUIMode == UI_MODE_NONE) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			D_PRINTLN("- yes");
			changeRootUI(&automationView);
		}
		else {
			D_PRINTLN("- no");
		}
	}

	// Keyboard button
	else if (b == KEYBOARD) {
		if (on && currentUIMode == UI_MODE_NONE) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			changeRootUI(&keyboardScreen);
		}
	}

	// Wrap edit button
	else if (b == CROSS_SCREEN_EDIT) {
		if (!on && currentUIMode == UI_MODE_NONE) {
			// if another button wasn't pressed while cross screen was held
			if (Buttons::considerCrossScreenReleaseForCrossScreenMode) {
				if (inCardRoutine) {
					return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
				}

				if (getCurrentInstrumentClip()->wrapEditing) {
					getCurrentInstrumentClip()->wrapEditing = false;
				}
				else {
					getCurrentInstrumentClip()->wrapEditLevel = getCrossScreenEditLevel();
					// Ensure that there are actually multiple screens to edit across
					if (getCurrentInstrumentClip()->wrapEditLevel < getCurrentClip()->loopLength) {
						getCurrentInstrumentClip()->wrapEditing = true;
					}
				}

				setLedStates();
			}
		}
	}

	// Record button if holding audition pad
	else if (b == RECORD && (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW || currentUIMode == UI_MODE_AUDITIONING)) {
		if (on && getCurrentOutputType() == OutputType::KIT && audioRecorder.recordingSource == AudioInputChannel::NONE
		    && playbackHandler.recording == RecordingMode::OFF
		    && (!playbackHandler.isEitherClockActive() || !playbackHandler.ticksLeftInCountIn)) {

			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

			if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW) {

				currentUIMode = UI_MODE_NONE;

				// Make a new NoteRow
				int32_t noteRowIndex;
				NoteRow* newNoteRow = getOrCreateEmptyNoteRowForKit(modelStack, yDisplayOfNewNoteRow, &noteRowIndex);
				if (newNoteRow) {
					uiNeedsRendering(this, 0, 1 << yDisplayOfNewNoteRow);

					int32_t noteRowId = getCurrentInstrumentClip()->getNoteRowId(newNoteRow, noteRowIndex);
					ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, newNoteRow);

					enterDrumCreator(modelStackWithNoteRow, true);
				}
			}

			else if (currentUIMode == UI_MODE_AUDITIONING) {
				cutAuditionedNotesToOne();

				ModelStackWithNoteRow* modelStackWithNoteRow =
				    getCurrentInstrumentClip()->getNoteRowOnScreen(lastAuditionedYDisplay, modelStack);

				NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();
				if (noteRow->drum) {
					noteRow->drum->drumWontBeRenderedForAWhile();
				}
				cancelAllAuditioning();

				enterDrumCreator(modelStackWithNoteRow, true);
			}
		}
		// let parent handle record button press so that you can end recording while auditioning
		else {
			return ActionResult::NOT_DEALT_WITH;
		}
	}

	// trigger stem export when pressing record while holding save
	else if (b == RECORD && currentUIMode == UI_MODE_HOLDING_SAVE_BUTTON) {
		if (on && getCurrentOutputType() == OutputType::KIT) {
			if (playbackHandler.isEitherClockActive() || playbackHandler.recording != RecordingMode::OFF
			    || currentPlaybackMode == &arrangement) {
				display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_EXPORT_STEMS));
			}
			else {
				stemExport.startStemExportProcess(StemExportType::DRUM);
				return ActionResult::DEALT_WITH;
			}
		}
	}

	// cancel stem export process
	else if (b == BACK && stemExport.processStarted) {
		if (on) {
			bool available = context_menu::cancelStemExport.setupAndCheckAvailability();

			if (available) {
				display->setNextTransitionDirection(1);
				openUI(&context_menu::cancelStemExport);
			}
		}
	}

	// Back button if adding Drum
	else if (b == BACK && currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			currentUIMode = UI_MODE_NONE;
			if (display->have7SEG()) {
				InstrumentClipMinder::redrawNumericDisplay();
			}
			uiNeedsRendering(this, 0, 1 << yDisplayOfNewNoteRow);
		}
	}

	// Load / Kit button if creating new NoteRow for Drum
	else if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW && ((b == LOAD) || (b == KIT))) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			currentUIMode = UI_MODE_NONE;

			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

			// Make a new NoteRow
			int32_t noteRowIndex;
			NoteRow* newNoteRow = getOrCreateEmptyNoteRowForKit(modelStack, yDisplayOfNewNoteRow, &noteRowIndex);
			if (!newNoteRow) {
				display->displayError(Error::INSUFFICIENT_RAM);
				return ActionResult::DEALT_WITH;
			}

			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowIndex, newNoteRow);

			enterDrumCreator(modelStackWithNoteRow, false);

			uiNeedsRendering(this, 0, 1 << yDisplayOfNewNoteRow);
		}
	}

	// Load / kit button if auditioning
	else if (currentUIMode == UI_MODE_AUDITIONING && ((b == LOAD) || (b == KIT))
	         && (!playbackHandler.isEitherClockActive() || !playbackHandler.ticksLeftInCountIn)) {

		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			// Auditioning drum
			if (getCurrentOutputType() == OutputType::KIT) {
				cutAuditionedNotesToOne();
				int32_t noteRowIndex;
				NoteRow* noteRow =
				    getCurrentInstrumentClip()->getNoteRowOnScreen(lastAuditionedYDisplay, currentSong, &noteRowIndex);
				cancelAllAuditioning();
				if (noteRow->drum) {
					noteRow->drum->drumWontBeRenderedForAWhile();
				}

				char modelStackMemory[MODEL_STACK_MAX_SIZE];
				ModelStackWithNoteRow* modelStack =
				    currentSong->setupModelStackWithCurrentClip(modelStackMemory)->addNoteRow(noteRowIndex, noteRow);

				enterDrumCreator(modelStack, false);
			}

			// Auditioning synth
			if (getCurrentOutputType() == OutputType::SYNTH) {
				cancelAllAuditioning();

				// Can't fail because we just set the selected Drum
				bool success = soundEditor.setup(getCurrentInstrumentClip(), &menu_item::file0SelectorMenu, 0);
				if (success) {
					openUI(&soundEditor);
				}
			}
		}
	}

	// Kit button. Unlike the other instrument-type buttons, whose code is in InstrumentClipMinder, this one is only
	// allowed in the InstrumentClipView
	else if (b == KIT && currentUIMode == UI_MODE_NONE) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			handleInstrumentChange(OutputType::KIT);
		}
	}

	else if (b == SYNTH && currentUIMode != UI_MODE_HOLDING_SAVE_BUTTON
	         && currentUIMode != UI_MODE_HOLDING_LOAD_BUTTON) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			if (currentUIMode == UI_MODE_NONE) {
				handleInstrumentChange(OutputType::SYNTH);
			}
			else if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW || currentUIMode == UI_MODE_AUDITIONING) {
				if (Buttons::isShiftButtonPressed()) {
					selectSynthTypeForAuditionedNoteRow();
				}
				else {
					// hook to load synth preset
					createDrumForAuditionedNoteRow(DrumType::SOUND);
				}
			}
		}
	}

	else if (b == MIDI && currentUIMode != UI_MODE_HOLDING_SAVE_BUTTON
	         && currentUIMode != UI_MODE_HOLDING_LOAD_BUTTON) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			if (currentUIMode == UI_MODE_NONE) {
				changeOutputType(OutputType::MIDI_OUT);

				// Drop out of scale mode if the clip is now routed to MIDI transpose,
				// and the transposer is set to chromatic.
				InstrumentClip* clip = getCurrentInstrumentClip();
				if (clip->output->type == OutputType::MIDI_OUT
				    && MIDITranspose::controlMethod == MIDITransposeControlMethod::CHROMATIC
				    && ((NonAudioInstrument*)clip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
					exitScaleMode();
					clip->inScaleMode = false;
				}
			}
			else if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW || currentUIMode == UI_MODE_AUDITIONING) {
				createDrumForAuditionedNoteRow(DrumType::MIDI);
			}
		}
	}

	else if (b == CV) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			if (currentUIMode == UI_MODE_NONE) {
				changeOutputType(OutputType::CV);
			}
			else if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW || currentUIMode == UI_MODE_AUDITIONING) {
				createDrumForAuditionedNoteRow(DrumType::GATE);
			}
		}
	}
	else if (b == SAVE && currentUIMode == UI_MODE_AUDITIONING) {
		// Saving an auditioned row is for kit rows with a sound drum. In other clips there may be no NoteRow on that
		// row, and kit rows can have no Drum.
		if (!on || getCurrentOutputType() != OutputType::KIT) {
			return ActionResult::DEALT_WITH;
		}
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(lastAuditionedYDisplay, currentSong, nullptr);
		if (noteRow && noteRow->drum && noteRow->drum->type == DrumType::SOUND) {
			saveKitRowUI.setup((SoundDrum*)noteRow->drum, &noteRow->paramManager);
			AudioEngine::stopAnyPreviewing();
			cancelAllAuditioning();
			display->cancelPopup();
			openUI(&saveKitRowUI);
		}
	}
	// Save / delete button if NoteRow held down
	else if (b == SAVE && currentUIMode == UI_MODE_NOTES_PRESSED) {
		InstrumentClip* clip = getCurrentInstrumentClip();

		if (on && numEditPadPresses == 1 && getCurrentOutputType() == OutputType::KIT && clip->getNumNoteRows() >= 2) {

			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			int32_t i;
			for (i = 0; i < kEditPadPressBufferSize; i++) {
				if (editPadPresses[i].isActive) {

					int32_t yDisplay = editPadPresses[i].yDisplay;

					endEditPadPress(i);
					checkIfAllEditPadPressesEnded(false);
					reassessAuditionStatus(yDisplay);

					int32_t noteRowIndex = yDisplay + clip->yScroll;

					// Deleting a NoteRow outside the array would corrupt memory - skip this press instead
					if (noteRowIndex < 0 || noteRowIndex >= clip->noteRows.getNumElements()) {
						if (ALPHA_OR_BETA_VERSION) {
							FREEZE_WITH_ERROR("E323");
						}
						continue;
					}

					if (clip->isActiveOnOutput()) {
						NoteRow* noteRow = clip->noteRows.getElement(noteRowIndex);
						if (noteRow->drum) {
							noteRow->drum->drumWontBeRenderedForAWhile();
						}
					}

					char modelStackMemory[MODEL_STACK_MAX_SIZE];
					ModelStackWithTimelineCounter* modelStack =
					    currentSong->setupModelStackWithCurrentClip(modelStackMemory);
					clip->deleteNoteRow(modelStack, noteRowIndex);

					// Note: I should fix this - if deleting a NoteRow of a MIDI drum that we're auditioning via MIDI,
					// this will leave a stuck note...

					// If NoteRow was bottom half of screen...
					if (yDisplay < (kDisplayHeight >> 1)) {
						if (!noteRowIndex || clip->noteRows.getNumElements() >= (kDisplayHeight >> 1)) {
							clip->yScroll--;
						}
					}

					// Or top half of screen...
					else {
						if (!noteRowIndex && clip->noteRows.getNumElements() < (kDisplayHeight >> 1)) {
							clip->yScroll--;
						}
					}

					actionLogger.deleteAllLogs(); // Can't undo past this

					setSelectedDrum(nullptr, true);

					recalculateColours();
					uiNeedsRendering(this);

					// Can't remember why repopulateNoteRowsOnScreen() doesn't do the sidebar automatically?

					currentUIMode = UI_MODE_NONE;

					AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;

					break;
				}
			}
		}
	}

	// Kit + Shift + Save/Delete: shorcut that will delete all Kit rows that does not contain notes
	// (instead of pressing Note + Delete to do it one by one)
	else if (b == SAVE && currentUIMode != UI_MODE_NOTES_PRESSED && Buttons::isShiftButtonPressed()
	         && Buttons::isButtonPressed(KIT) && getCurrentOutputType() == OutputType::KIT
	         && (runtimeFeatureSettings.get(RuntimeFeatureSettingType::DeleteUnusedKitRows)
	             == RuntimeFeatureStateToggle::On)) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}

		if (on) {
			InstrumentClip* clip = getCurrentInstrumentClip();

			if (!clip->containsAnyNotes()) {
				display->displayPopup(
				    deluge::l10n::get(deluge::l10n::String::STRING_FOR_AT_LEAST_ONE_ROW_NEEDS_TO_HAVE_NOTES));
			}
			else {
				char modelStackMemory[MODEL_STACK_MAX_SIZE];
				ModelStackWithTimelineCounter* modelStack =
				    currentSong->setupModelStackWithCurrentClip(modelStackMemory);

				int32_t i;
				for (i = clip->noteRows.getNumElements() - 1; i >= 0; i--) {
					NoteRow* noteRow = clip->noteRows.getElement(i);
					if (noteRow->hasNoNotes() && clip->noteRows.getNumElements() > 1) {
						// If the row has not notes and is not the last one
						clip->deleteNoteRow(modelStack, i);
					}
				}

				clip->yScroll = 0; // Reset scroll position

				actionLogger.deleteAllLogs(); // Can't undo past this

				setSelectedDrum(nullptr, true);

				recalculateColours();
				uiNeedsRendering(this);

				// Show popup to make it clear what just happened
				display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_DELETED_UNUSED_ROWS));
			}
		}
	}

	// Horizontal encoder button if learn button pressed. Make sure you let the "off" action slide past to the Editor
	else if (b == X_ENC && on && Buttons::isButtonPressed(deluge::hid::button::LEARN)) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}

		if (Buttons::isShiftButtonPressed()) {
			pasteNotes();
		}
		else {
			copyNotes(nullptr, false);
		}
	}
	else if (b == TEMPO_ENC && isUIModeActive(UI_MODE_AUDITIONING)
	         && runtimeFeatureSettings.get(RuntimeFeatureSettingType::Quantize) == RuntimeFeatureStateToggle::On) {
		// Prevent Tempo pop-up when auditioning: audition + tempo press is how quantize/humanize all starts.
		// Intentionally not using PopupType::QUANITZE, so we display the info for the direction on first detent.
		display->popupTextTemporary(deluge::l10n::get(deluge::l10n::String::STRING_FOR_HUMANIZE_OR_QUANTIZE_ALL));
	}
	// Horizontal encoder button
	else if (b == X_ENC) {

		// If user wants to "multiple" Clip contents
		if (on && Buttons::isShiftButtonPressed() && !isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)) {
			if (isNoUIModeActive()) {
				if (inCardRoutine) {
					return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
				}
				if (Buttons::isButtonPressed(deluge::hid::button::CROSS_SCREEN_EDIT)) {
					pasteNotes(false);
				}
				else {
					// Zoom to max if we weren't already there...

					if (!zoomToMax()) {
						// Or if we didn't need to do that, double Clip length
						doubleClipLengthAction();
					}
					else {
						displayZoomLevel();
					}
				}
			}
			// Whether or not we did the "multiply" action above, we need to be in this UI mode, e.g. for rotating
			// individual NoteRow
			enterUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON);
		}

		// Otherwise...
		else {
			if (isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)) {
				if (on) {
					nudgeNotes(0);
				}
				else {
doCancelPopup:
					display->cancelPopup();
				}
			}
			else if (isUIModeActive(UI_MODE_AUDITIONING)) {
				if (!on) {
					timeHorizontalKnobLastReleased = AudioEngine::audioSampleTimer;
					goto doCancelPopup;
				}
			}
			goto passToOthers; // For exiting the UI mode, I think
		}
	}

	// Vertical encoder button
	else if (b == Y_ENC) {

		// If holding notes down...
		if (isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)) {
			if (on) {
				// Just pop up number - don't do anything
				// Wait, why?
				editNoteRepeat(0);
				goto passToOthers;
			}
			else {
				goto doCancelPopup;
			}
		}

		// Or if auditioning...
		if (isUIModeActiveExclusively(UI_MODE_AUDITIONING)) {
			if (on) {

				// If in a Kit and multiple Drums auditioned, re-order them
				if (getCurrentOutputType() == OutputType::KIT) {
					for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
						if (yDisplay != lastAuditionedYDisplay && auditionPadIsPressed[yDisplay]) {
							if (inCardRoutine) {
								return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
							}

							actionLogger.deleteAllLogs();
							cancelAllAuditioning();
							InstrumentClip* clip = getCurrentInstrumentClip();
							clip->noteRows.repositionElement(yDisplay + clip->yScroll,
							                                 lastAuditionedYDisplay + clip->yScroll);
							recalculateColours();
							uiNeedsRendering(this);
							goto passToOthers;
						}
					}
				}

				char modelStackMemory[MODEL_STACK_MAX_SIZE];
				ModelStackWithTimelineCounter* modelStack =
				    currentSong->setupModelStackWithCurrentClip(modelStackMemory);
				ModelStackWithNoteRow* modelStackWithNoteRow =
				    ((InstrumentClip*)modelStack->getTimelineCounter())
				        ->getNoteRowOnScreen(lastAuditionedYDisplay, modelStack);

				// Just pop up number - don't do anything
				// Wait, why?
				editNumEuclideanEvents(modelStackWithNoteRow, 0, lastAuditionedYDisplay);
				goto passToOthers;
			}
			else {
				goto doCancelPopup;
			}
		}
	}

	else if (b == SELECT_ENC) {
		if (on) {
			if (currentUIMode == UI_MODE_NOTES_PRESSED) {
				if (enterNoteEditor()) {
					return ActionResult::DEALT_WITH;
				}
			}
			else if (currentUIMode == UI_MODE_AUDITIONING) {
				if (enterNoteRowEditor()) {
					return ActionResult::DEALT_WITH;
				}
			}
			goto passToOthers;
		}
	}
	else {
passToOthers:
		ActionResult result = InstrumentClipMinder::buttonAction(b, on, inCardRoutine);
		if (result != ActionResult::NOT_DEALT_WITH) {
			return result;
		}

		return ClipView::buttonAction(b, on, inCardRoutine);
	}

	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::timerCallback() {
	using namespace deluge::hid::button;

	// Reveal the macro sidebar only once the Session button has been held past the long-press threshold.
	if (isUIModeActive(UI_MODE_HOLDING_SONG_BUTTON) && !sessionMacroSidebarActive
	    && Buttons::isButtonPressed(SESSION_VIEW)) {
		sessionMacroSidebarActive = true;
		uiNeedsRendering(this, 0, 0xFFFFFFFF);
	}

	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::handleScaleButtonAction(bool on, bool inCardRoutine) {
	if (inCardRoutine) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}

	// Kits can't do scales!
	if (getCurrentOutputType() == OutputType::KIT) {
		if (on) {
			indicator_leds::indicateAlertOnLed(IndicatorLED::KIT);
		}
		return ActionResult::DEALT_WITH;
	}

	// Held grid pads are tied to their notes by screen row and changing the scale moves notes to other rows
	// just end the presses for sanity
	if (on && numEditPadPresses > 0) {
		endAllEditPadPresses();
	}

	actionLogger.deleteAllLogs(); // Can't undo past this!

	bool inScaleMode = getCurrentInstrumentClip()->inScaleMode;

	if (on && Buttons::isButtonPressed(deluge::hid::button::LEARN)) {
		if (!inScaleMode) {
			commandEnterScaleMode();
		}
		return commandLearnUserScale();
	}
	else if (on && inScaleMode && Buttons::isShiftButtonPressed()) {
		// If we're note in scale mode, we defer to commands that
		// will instead enter the scale mode.
		return commandSelectScale();
	}
	else if (on && oneNoteAuditioning()) {
		if (inScaleMode) {
			return commandChangeRootNote(lastAuditionedYDisplay);
		}
		else {
			return commandEnterScaleModeWithRoot(lastAuditionedYDisplay);
		}
	}
	else if (on) {
		currentUIMode = UI_MODE_SCALE_MODE_BUTTON_PRESSED;
		toggleScaleModeOnButtonRelease = true;
		scaleButtonPressTime = AudioEngine::audioSampleTimer;
		// if you're already in scale mode, display the current scale
		if (getCurrentInstrumentClip()->inScaleMode) {
			currentSong->displayCurrentRootNoteAndScaleName();
		}
		return commandFlashRootNote();
	}
	else {
		// Button release
		exitUIMode(UI_MODE_SCALE_MODE_BUTTON_PRESSED);
		if (toggleScaleModeOnButtonRelease && isShortPress(scaleButtonPressTime)) {
			toggleScaleModeOnButtonRelease = false;
			if (inScaleMode) {
				display->cancelPopup();
				return commandExitScaleMode();
			}
			else {
				return commandEnterScaleMode();
			}
		}
		else if (inScaleMode && display->have7SEG()) {
			displayCurrentScaleName();
		}
	}
	return ActionResult::DEALT_WITH;
}

bool InstrumentClipView::handleInstrumentChange(OutputType outputType) {
	bool is_fm = false;
	bool isMIDIorCV = util::one_of(outputType, {OutputType::MIDI_OUT, OutputType::CV});

	if (outputType == OutputType::SYNTH) {
		is_fm = Buttons::isButtonPressed(deluge::hid::button::MOD7)
		        && (runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnableDX7Engine)
		            == RuntimeFeatureStateToggle::On);
	}

	if (is_fm) {
		return createNewInstrument(outputType, {.is_dx = true});
	}
	if (outputType == OutputType::SYNTH && Buttons::isShiftButtonPressed()) {
		using deluge::gui::context_menu::selectSynthType;
		if (mayChangeOutputTypeTo(outputType) && selectSynthType.setupAndCheckAvailability()) {
			selectSynthType.kit_row_y = kNoSelection;
			openUI(&selectSynthType);
		}
		return false; // Nothing has changed yet
	}
	if (!isMIDIorCV && Buttons::isShiftButtonPressed()) {
		return createNewInstrument(outputType);
	}
	else {
		return changeOutputType(outputType);
	}
}

void InstrumentClipView::selectSynthTypeForAuditionedNoteRow() {
	if (getCurrentOutputType() != OutputType::KIT
	    || (playbackHandler.isEitherClockActive() && playbackHandler.ticksLeftInCountIn)) {
		return;
	}
	using deluge::gui::context_menu::selectSynthType;
	if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW) {
		currentUIMode = UI_MODE_NONE;
		selectSynthType.kit_row_y = yDisplayOfNewNoteRow;
		uiNeedsRendering(this, 0, 1 << yDisplayOfNewNoteRow);
	}
	else {
		cutAuditionedNotesToOne();
		selectSynthType.kit_row_y = lastAuditionedYDisplay;
		cancelAllAuditioning();
	}
	if (selectSynthType.setupAndCheckAvailability()) {
		display->cancelPopup(); // The auditioned drum's name
		openUI(&selectSynthType);
	}
}

void InstrumentClipView::createSynthForKitRow(int32_t yDisplay, deluge::SynthType synthType) {
	actionLogger.deleteAllLogs(); // Can't undo past this!

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	int32_t noteRowIndex;
	NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong, &noteRowIndex);
	if (noteRow == nullptr) {
		noteRow = getOrCreateEmptyNoteRowForKit(modelStack, yDisplay, &noteRowIndex);
		if (noteRow == nullptr) {
			display->displayError(Error::INSUFFICIENT_RAM);
			return;
		}
	}
	else if (noteRow->drum != nullptr) {
		noteRow->drum->drumWontBeRenderedForAWhile();
	}

	SoundDrum* drum = createSoundDrum(modelStack->addNoteRow(noteRowIndex, noteRow), "SYN", synthType);
	uiNeedsRendering(this, 0, 1 << yDisplay);
	if (drum == nullptr) {
		return;
	}
	display->displayPopup(drum->getDrumName().c_str());
	if (synthType.is_dx && soundEditor.setup(getCurrentInstrumentClip(), &dxMenu, 0, SoundEditor::KitTarget::DRUM)) {
		openUI(&soundEditor); // pick a patch, as a new DX7 synth clip does
	}
}

void InstrumentClipView::createDrumForAuditionedNoteRow(DrumType drumType) {
	if (getCurrentOutputType() != OutputType::KIT) {
		return;
	}

	if (playbackHandler.isEitherClockActive() && playbackHandler.ticksLeftInCountIn) {
		return;
	}

	Error error;
	NoteRow* noteRow;
	int32_t noteRowIndex;

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	actionLogger.deleteAllLogs();

	if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW) {
		currentUIMode = UI_MODE_AUDITIONING;

		// Make a new NoteRow
		noteRow = getOrCreateEmptyNoteRowForKit(modelStack, yDisplayOfNewNoteRow, &noteRowIndex);
		if (!noteRow) {
ramError:
			error = Error::INSUFFICIENT_RAM;
			display->displayError(Error::INSUFFICIENT_RAM);
			return;
		}

		uiNeedsRendering(this, 0, 1 << yDisplayOfNewNoteRow);

		lastAuditionedYDisplay = yDisplayOfNewNoteRow;
	}

	else {
		cutAuditionedNotesToOne();
		noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(lastAuditionedYDisplay, currentSong, &noteRowIndex);
		if (noteRow->drum) {
			if (drumType != DrumType::SOUND && noteRow->drum->type == drumType) {
				// If it's already that kind of Drum, well, no need to do it again
				return;
			}
			noteRow->drum->drumWontBeRenderedForAWhile();
		}

		auditionPadIsPressed[lastAuditionedYDisplay] = false;
		reassessAuditionStatus(lastAuditionedYDisplay);
	}

	Kit* kit = getCurrentKit();
	if (drumType == DrumType::SOUND) {
		Browser::outputTypeToLoad = OutputType::SYNTH;

		SoundDrum* drum;
		if (noteRow->drum && noteRow->drum->type == DrumType::SOUND) {
			drum = (SoundDrum*)noteRow->drum;
		}
		else {
			drum = nullptr;
		}

		loadInstrumentPresetUI.setupLoadSynthToKit(kit, getCurrentInstrumentClip(), drum, noteRow, noteRowIndex);
		openUI(&loadInstrumentPresetUI);
	}

	else {

		Drum* newDrum = StorageManager::createNewDrum(drumType);

		if (!newDrum) {
			goto ramError;
		}

		ParamManager paramManager;
		// add sound loading code here

		kit->addDrum(newDrum);

		ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowIndex, noteRow);

		noteRow->setDrum(newDrum, kit, modelStackWithNoteRow, nullptr, &paramManager);

		kit->beenEdited();
		drawDrumName(newDrum);
		setSelectedDrum(newDrum, true);
	}

	auditionPadIsPressed[lastAuditionedYDisplay] = true;
	reassessAuditionStatus(lastAuditionedYDisplay);

	// uiNeedsRendering(this, 0, 1 << lastAuditionedNoteOnScreen);
}

void InstrumentClipView::modEncoderButtonAction(uint8_t whichModEncoder, bool on) {

	// Copy / paste uses presses; releases must still reach the sound to stop stutter.
	if (on && Buttons::isButtonPressed(deluge::hid::button::LEARN)) {
		if (Buttons::isShiftButtonPressed()) {
			pasteAutomation(whichModEncoder);
		}
		else {
			copyAutomation(whichModEncoder);
		}
	}
	else {
		view.modEncoderButtonAction(whichModEncoder, on);
	}
}

void InstrumentClipView::copyAutomation(int32_t whichModEncoder, int32_t navSysId) {
	int32_t xScroll = currentSong->xScroll[navSysId];
	int32_t xZoom = currentSong->xZoom[navSysId];

	if (copiedParamAutomation.nodes) {
		delugeDealloc(copiedParamAutomation.nodes);
		copiedParamAutomation.nodes = nullptr;
		copiedParamAutomation.numNodes = 0;
	}

	int32_t startPos = getPosFromSquare(0, xScroll, xZoom);
	int32_t endPos = getPosFromSquare(kDisplayWidth, xScroll, xZoom);
	if (startPos == endPos) {
		return;
	}

	if (!view.activeModControllableModelStack.modControllable) {
		return;
	}

	ModelStackWithAutoParam* modelStack = view.activeModControllableModelStack.modControllable->getParamFromModEncoder(
	    whichModEncoder, &view.activeModControllableModelStack, false);
	if (modelStack && modelStack->autoParam) {

		// Ok this is cursed, but will work fine so long as
		// the possibly invalid memory here doesn't accidentally
		// equal modelStack->paramCollection.
		bool isPatchCable = (modelStack->paramCollection == modelStack->paramManager->getPatchCableSetAllowJibberish());
		modelStack->autoParam->copy(startPos, endPos, &copiedParamAutomation, isPatchCable, modelStack);

		if (copiedParamAutomation.nodes) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_AUTOMATION_COPIED));
			return;
		}
	}

	display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_AUTOMATION_TO_COPY));
}

void InstrumentClipView::copyNotes(Serializer* writer, bool selectedDrumOnly) {

	bool copyToFile = false;
	if (writer) {
		copyToFile = true;
		writer->reset();
	}

	// Clear out previously copied stuff
	deleteCopiedNoteRows();

	int32_t startPos = getPosFromSquare(0);
	int32_t endPos = getPosFromSquare(kDisplayWidth);

	copiedScreenWidth = endPos - startPos;
	if (copiedScreenWidth == 0) {
		return;
	}

	copiedScaleType = getCurrentInstrumentClip()->getScaleType();
	// getCurrentClip()->yScroll;
	copiedYNoteOfBottomRow = getCurrentInstrumentClip()->getYNoteFromYDisplay(0, currentSong);

	if (copyToFile) {
		writer->writeOpeningTag("pattern");
		writer->writeOpeningTagBeginning("attributes");

		writer->writeAttribute("patternVersion", PATTERN_FILE_VERSION);
		writer->writeAttribute("screenWidth", copiedScreenWidth);
		writer->writeAttribute("scaleType", static_cast<int32_t>(copiedScaleType));
		writer->writeAttribute("yNoteOfBottomRow", getCurrentInstrumentClip()->getYNoteFromYDisplay(0, currentSong));

		writer->closeTag();

		writer->writeArrayStart("noteRows");
	}

	CopiedNoteRow** prevPointer = &firstCopiedNoteRow;
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	uint8_t isFilteredCopy = getNumNoteRowsAuditioning() > 0; // any note rows pesseed

	for (int32_t i = 0; i < getCurrentInstrumentClip()->noteRows.getNumElements(); i++) {
		NoteRow* thisNoteRow = getCurrentInstrumentClip()->noteRows.getElement(i);
		/* this is a little hacky, ideally we could get the yDisplay
		   of thisNoteRow efficiently, but the one we calculate will have to do now

		   considered isNoteRowAuditioning but that required a modelstack and this was leaner
		*/
		int32_t noteRowYDisplay;
		int32_t accidentalOffset = 0;
		if (getCurrentOutputType() == OutputType::KIT) { // yDisplay for Kits
			noteRowYDisplay = i - getCurrentInstrumentClip()->yScroll;
		}
		else { // Or for non-Kits
			// An accidental is copied along with the in-scale row it is displayed on
			accidentalOffset =
			    thisNoteRow->y - getCurrentInstrumentClip()->getDisplayAnchorYNote(thisNoteRow->y, currentSong);
			int32_t yVisual = currentSong->getYVisualFromYNote(thisNoteRow->y - accidentalOffset,
			                                                   getCurrentInstrumentClip()->inScaleMode);
			noteRowYDisplay = yVisual - getCurrentInstrumentClip()->yScroll;
		}
		if (isFilteredCopy) {
			if (noteRowYDisplay < 0 || noteRowYDisplay >= kDisplayHeight || !auditionPadIsPressed[noteRowYDisplay])
				continue;
		}
		if (getCurrentOutputType() == OutputType::KIT && thisNoteRow->drum != getCurrentKit()->selectedDrum
		    && selectedDrumOnly) {
			continue;
		}
		if (getCurrentOutputType() == OutputType::KIT && selectedDrumOnly) {
			noteRowYDisplay = 0;
		}

		// If this NoteRow has any notes...
		if (!thisNoteRow->hasNoNotes()) {

			// And if any of them are in the right zone...
			int32_t startI = thisNoteRow->notes.search(startPos, GREATER_OR_EQUAL);
			int32_t endI = thisNoteRow->notes.search(endPos, GREATER_OR_EQUAL);

			int32_t numNotes = endI - startI;

			if (numNotes > 0) {
				// Paul: Might make sense to put these into Internal?
				void* copiedNoteRowMemory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(CopiedNoteRow));
				if (!copiedNoteRowMemory) {
ramError:
					deleteCopiedNoteRows();
					display->displayError(Error::INSUFFICIENT_RAM);
					return;
				}

				// Make the new CopiedNoteRow object
				CopiedNoteRow* newCopiedNoteRow = new (copiedNoteRowMemory) CopiedNoteRow();

				// Put that on the list
				*prevPointer = newCopiedNoteRow;
				prevPointer = &newCopiedNoteRow->next;

				// Allocate some memory for the notes
				// Paul: Might make sense to put these into Internal?
				newCopiedNoteRow->notes = (Note*)GeneralMemoryAllocator::get().allocLowSpeed(sizeof(Note) * numNotes);

				if (!newCopiedNoteRow->notes) {
					goto ramError;
				}

				// Fill in some details for the row
				newCopiedNoteRow->numNotes = numNotes;
				newCopiedNoteRow->yNote = thisNoteRow->y;
				newCopiedNoteRow->yDisplay = noteRowYDisplay;
				newCopiedNoteRow->accidentalOffset = accidentalOffset;

				if (copyToFile) {
					writer->writeOpeningTagBeginning("noteRow");

					writer->writeAttribute("numNotes", numNotes);
					writer->writeAttribute("yNote", thisNoteRow->y);
					writer->writeAttribute("yDisplay", noteRowYDisplay);
					writer->insertCommaIfNeeded();
					writer->write("\n");
					writer->printIndents();
					writer->writeTagNameAndSeperator("noteDataWithSplitProb");
					writer->write("\"0x");
				}

				// Fill in all the Notes' details
				for (int32_t n = 0; n < numNotes; n++) {
					Note* noteToCopy = thisNoteRow->notes.getElement(n + startI);
					Note* newNote = &newCopiedNoteRow->notes[n];
					newNote->pos = noteToCopy->pos - startPos;
					newNote->length = std::min(noteToCopy->length,
					                           endPos - noteToCopy->pos); // Ensure we don't copy the portion of the
					                                                      // tail that extends beyond the screen
					newNote->velocity = noteToCopy->velocity;
					newNote->probability = noteToCopy->probability;
					newNote->lift = noteToCopy->lift;
					newNote->iterance = noteToCopy->iterance;
					newNote->fill = noteToCopy->fill;
					// Out of memory: the note is copied without its locks
					newNote->lockSet =
					    newCopiedNoteRow->locks.intern(currentSong->noteLocks.get(noteToCopy->lockSet)).value_or(0);

					if (copyToFile) {

						char buffer[9];

						intToHex(newNote->pos, buffer);
						writer->write(buffer);

						intToHex(newNote->getLength(), buffer);
						writer->write(buffer);

						intToHex(newNote->getVelocity(), buffer, 2);
						writer->write(buffer);

						intToHex(newNote->getLift(), buffer, 2);
						writer->write(buffer);

						intToHex(newNote->getProbability(), buffer, 2);
						writer->write(buffer);

						intToHex(newNote->getIterance().toInt(), buffer, 4);
						writer->write(buffer);

						intToHex(newNote->getFill(), buffer, 2);
						writer->write(buffer);
					}
				}

				if (copyToFile) {
					writer->write("\"");
					writer->closeTag();
				}
			}
		}
	}

	if (copyToFile) {
		writer->writeArrayEnding("noteRows");
		writer->writeClosingTag("pattern");
	}

	if (copyToFile) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_PATTERN_SAVED));
	}
	else {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NOTES_COPIED));
	}
}

void InstrumentClipView::copyNotesToFile(Serializer& writer, bool selectedDrumOnly) {
	copyNotes(&writer, selectedDrumOnly);
}

void InstrumentClipView::deleteCopiedNoteRows() {
	while (firstCopiedNoteRow) {
		CopiedNoteRow* toDelete = firstCopiedNoteRow;
		firstCopiedNoteRow = firstCopiedNoteRow->next;
		toDelete->~CopiedNoteRow();
		delugeDealloc(toDelete);
	}
}

void InstrumentClipView::pasteAutomation(int32_t whichModEncoder, int32_t navSysId) {
	int32_t xScroll = currentSong->xScroll[navSysId];
	int32_t xZoom = currentSong->xZoom[navSysId];

	if (!copiedParamAutomation.nodes) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_AUTOMATION_TO_PASTE));
		return;
	}

	int32_t startPos = getPosFromSquare(0, xScroll, xZoom);
	int32_t endPos = getPosFromSquare(kDisplayWidth, xScroll, xZoom);

	int32_t pastedAutomationWidth = endPos - startPos;
	if (pastedAutomationWidth == 0) {
		return;
	}

	float scaleFactor = (float)pastedAutomationWidth / copiedParamAutomation.width;

	if (!view.activeModControllableModelStack.modControllable) {
		return;
	}

	// A page past the clip's end, or the drum's row's, which a longer row lets the grid scroll to, has nothing of the
	// automation to paste onto.
	if (startPos >= view.activeModControllableModelStack.getLoopLength()) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_PASTE_AUTOMATION));
		return;
	}

	ModelStackWithAutoParam* modelStackWithAutoParam =
	    view.activeModControllableModelStack.modControllable->getParamFromModEncoder(
	        whichModEncoder, &view.activeModControllableModelStack, true);
	if (!modelStackWithAutoParam || !modelStackWithAutoParam->autoParam) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_PASTE_AUTOMATION));
		return;
	}

	Action* action = actionLogger.getNewAction(ActionType::AUTOMATION_PASTE, ActionAddition::NOT_ALLOWED);

	if (action) {
		action->recordParamChangeIfNotAlreadySnapshotted(modelStackWithAutoParam, false);
	}

	bool isPatchCable = (modelStackWithAutoParam->paramCollection
	                     == modelStackWithAutoParam->paramManager->getPatchCableSetAllowJibberish());
	// Ok this is cursed, but will work fine so long as
	// the possibly invalid memory here doesn't accidentally
	// equal modelStack->paramCollection.

	modelStackWithAutoParam->autoParam->paste(startPos, endPos, scaleFactor, modelStackWithAutoParam,
	                                          &copiedParamAutomation, isPatchCable);

	display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_AUTOMATION_PASTED));
	if (playbackHandler.isEitherClockActive()) {
		currentPlaybackMode->reversionDone(); // Re-gets automation and stuff
	}
}

void InstrumentClipView::patternPreview() {
	if (!playbackHandler.playbackState) {
		playbackHandler.setupPlaybackUsingInternalClock(0, false, true, false);
	}
	else {
		playbackHandler.endPlayback();
	}
}

void InstrumentClipView::patternClear() {
	// Clear the Clip bevore starting
	Action* action = actionLogger.getNewAction(ActionType::PATTERN_PASTE, ActionAddition::ALLOWED);

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	getCurrentInstrumentClip()->clear(action, modelStack, false, false);
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstack-usage="
void InstrumentClipView::pasteNotes(bool overwriteExisting, bool pasteFromFile, bool noScaling, bool previewOnly,
                                    bool selectedDrumOnly) {

	if (!firstCopiedNoteRow) {
		return;
	}

	if (false) {
ramError:
		display->displayError(Error::INSUFFICIENT_RAM);
		return;
	}

	int32_t startPos = getPosFromSquare(0);
	int32_t endPos = getPosFromSquare(kDisplayWidth);

	int32_t pastedScreenWidth = endPos - startPos;
	if (pastedScreenWidth == 0) {
		return;
	}

	ScaleType pastedScaleType = getCurrentInstrumentClip()->getScaleType();

	float scaleFactor = (float)pastedScreenWidth / (uint32_t)copiedScreenWidth;

	if (noScaling) {
		scaleFactor = 1;
		if (pastedScreenWidth > copiedScreenWidth) {
			if (copiedScreenWidth <= (uint32_t)kMaxSequenceLength) {
				lengthenClip(copiedScreenWidth);
			}
		}
		else if (pastedScreenWidth < copiedScreenWidth) {
			if (copiedScreenWidth > 0) {
				shortenClip(copiedScreenWidth);
			}
		}
		// Zoom to Windowsize for pasting
		zoomToMax();
		endPos = getPosFromSquare(kDisplayWidth);
		pastedScreenWidth = endPos - startPos;
	}
	// Where the notes go from: the page shown, which may have moved as it zoomed
	int32_t pasteStartPos = getShownScroll();

	Action* action;

	// If pasting from File, preview changes should be grouped to one Action
	if (pasteFromFile) {
		action = actionLogger.getNewAction(ActionType::PATTERN_PASTE, ActionAddition::ALLOWED);
	}
	else {
		action = actionLogger.getNewAction(ActionType::NOTES_PASTE, ActionAddition::NOT_ALLOWED);
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	if (overwriteExisting && !selectedDrumOnly) {
		getCurrentInstrumentClip()->clearArea(modelStack, startPos, endPos, action);
	}

	// Kit
	if (getCurrentOutputType() == OutputType::KIT) {
		for (CopiedNoteRow* thisCopiedNoteRow = firstCopiedNoteRow; thisCopiedNoteRow;
		     thisCopiedNoteRow = thisCopiedNoteRow->next) {
			// the vertical offset of the copied y note added to the current yscr
			int32_t noteRowId = thisCopiedNoteRow->yDisplay + getCurrentInstrumentClip()->yScroll;

			if (noteRowId < 0) {
				continue;
			}
			if (noteRowId >= getCurrentInstrumentClip()->noteRows.getNumElements()) {
				break;
			}
			if (selectedDrumOnly) {
				// Paste into the selected drum's NoteRow. Its index in the Kit's drum list is not a NoteRow index
				// (the two orders differ, and it's -1 with no drum selected).
				Drum* selectedDrum = getCurrentKit()->selectedDrum;
				if (!selectedDrum || !getCurrentInstrumentClip()->getNoteRowForDrum(selectedDrum, &noteRowId)) {
					break;
				}
			}

			NoteRow* thisNoteRow = getCurrentInstrumentClip()->noteRows.getElement(noteRowId);

			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, thisNoteRow);

			if (overwriteExisting && selectedDrumOnly) {
				thisNoteRow->clearArea(startPos, endPos - startPos, modelStackWithNoteRow, action,
				                       getCurrentInstrumentClip()->loopLength); // No cross-screen
			}

			bool success = thisNoteRow->paste(modelStackWithNoteRow, thisCopiedNoteRow, scaleFactor, pasteStartPos,
			                                  endPos, action);
			if (!success) {
				goto ramError;
			}
		}
	}

	// Non-kit
	else {

		// If neither the source nor the destination was a kit Clip, and one had a scale and the other didn't, we want
		// to preserve some scale information which we otherwise wouldn't
		bool shouldPreserveScale = (copiedScaleType != ScaleType::KIT && copiedScaleType != pastedScaleType);

		for (CopiedNoteRow* thisCopiedNoteRow = firstCopiedNoteRow; thisCopiedNoteRow;
		     thisCopiedNoteRow = thisCopiedNoteRow->next) {
			int32_t yNote;

			if (shouldPreserveScale) {
				yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(0, currentSong) + thisCopiedNoteRow->yNote
				        - copiedYNoteOfBottomRow;
			}
			else {
				yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(thisCopiedNoteRow->yDisplay, currentSong)
				        + thisCopiedNoteRow->accidentalOffset;
			}

			ModelStackWithNoteRow* modelStackWithNoteRow =
			    getCurrentInstrumentClip()->getOrCreateNoteRowForYNote(yNote, modelStack);
			NoteRow* thisNoteRow = modelStackWithNoteRow->getNoteRowAllowNull();
			if (!thisNoteRow) {
				goto ramError;
			}

			bool success = thisNoteRow->paste(modelStackWithNoteRow, thisCopiedNoteRow, scaleFactor, pasteStartPos,
			                                  endPos, action);
			if (!success) {
				goto ramError;
			}
		}
	}

getOut:
	recalculateColours();
	uiNeedsRendering(this);
	if (previewOnly) {
		if (copiedScreenWidth / 16 != currentSong->xZoom[getNavSysId()]) {
			char buffer[(display->haveOLED()) ? 29 : 5];
			DEF_STACK_STRING_BUF(from, 30);
			DEF_STACK_STRING_BUF(to, 30);
			currentSong->getNoteLengthName(from, copiedScreenWidth / 16, "-notes", true);
			currentSong->getNoteLengthName(to, currentSong->xZoom[getNavSysId()], "-notes", true);
			if (display->haveOLED()) {
				snprintf(buffer, sizeof(buffer), "%s -> %s", from.data(), to.data());
			}
			else {
				snprintf(buffer, sizeof(buffer), "%.2f", scaleFactor);
			}
			display->displayPopup(buffer, 5);
		}
	}
	else {
		// final Paste of Pattern
		actionLogger.closeAction(ActionType::PATTERN_PASTE);
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NOTES_PASTED));
	}
}
#pragma GCC diagnostic pop

Error InstrumentClipView::pasteNotesFromFile(Deserializer& reader, bool overwriteExisting, bool noScaling,
                                             bool previewOnly, bool selectedDrumOnly) {
	Error error = Error::NONE;

	if (false) {
ramError:
		display->displayError(Error::INSUFFICIENT_RAM);
		return Error::INSUFFICIENT_RAM;
	}

	reader.match('{');

	char const* tagName;

	deleteCopiedNoteRows();

	CopiedNoteRow** prevPointer = &firstCopiedNoteRow;
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	int32_t readAutomationUpToPos = kMaxSequenceLength;

	int32_t startPos = instrumentClipView.getPosFromSquare(0);
	int32_t endPos = instrumentClipView.getPosFromSquare(kDisplayWidth);

	int32_t pastedScreenWidth = endPos - startPos;
	float scaleFactor = 0;
	String patternVersion;

	if (pastedScreenWidth == 0) {
		return Error::NONE;
	}

	while (*(tagName = reader.readNextTagOrAttributeName())) {
		uint16_t noteHexLength;
		if (!strcmp(tagName, "attributes")) {
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "patternVersion")) {
					reader.readTagOrAttributeValueString(&patternVersion);
					if (!patternVersion.equals(PATTERN_FILE_VERSION)) {
						display->displayError(Error::INVALID_PATTERN_VERSION);
						return Error::INVALID_PATTERN_VERSION;
					}
				}
				else if (!strcmp(tagName, "scaleType")) {
					copiedScaleType = static_cast<ScaleType>(reader.readTagOrAttributeValueInt());
				}
				else if (!strcmp(tagName, "yNoteOfBottomRow")) {
					copiedYNoteOfBottomRow = reader.readTagOrAttributeValueInt();
				}
				else if (!strcmp(tagName, "screenWidth")) {
					copiedScreenWidth = reader.readTagOrAttributeValueInt();
				}
			}
		}
		else if (!strcmp(tagName, "noteRows")) {
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "noteRow")) {

					void* copiedNoteRowMemory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(CopiedNoteRow));
					if (!copiedNoteRowMemory) {
						deleteCopiedNoteRows();
						display->displayError(Error::INSUFFICIENT_RAM);
						return Error::INSUFFICIENT_RAM;
					}

					// Make the new CopiedNoteRow object
					CopiedNoteRow* newCopiedNoteRow = new (copiedNoteRowMemory) CopiedNoteRow();

					// Put that on the list
					*prevPointer = newCopiedNoteRow;
					prevPointer = &newCopiedNoteRow->next;

					int32_t currentNote = 0;

					while (*(tagName = reader.readNextTagOrAttributeName())) {
						if (!strcmp(tagName, "numNotes")) {

							int32_t numNotes = reader.readTagOrAttributeValueInt();

							// The file is untrusted: a repeated tag mustn't leak, and the size mustn't wrap (0 would
							// ask the allocator for its biggest block)
							if (newCopiedNoteRow->notes) {
								delugeDealloc(newCopiedNoteRow->notes);
								newCopiedNoteRow->notes = nullptr;
							}
							newCopiedNoteRow->numNotes = 0;
							currentNote = 0;

							if (numNotes > 0 && numNotes <= INT32_MAX / (int32_t)sizeof(Note)) {
								newCopiedNoteRow->notes =
								    (Note*)GeneralMemoryAllocator::get().allocLowSpeed(sizeof(Note) * numNotes);
								if (!newCopiedNoteRow->notes) {
									deleteCopiedNoteRows();
									display->displayError(Error::INSUFFICIENT_RAM);
									return Error::INSUFFICIENT_RAM;
								}
								newCopiedNoteRow->numNotes = numNotes;
							}
						}
						else if (!strcmp(tagName, "yNote")) {
							int16_t yNote = reader.readTagOrAttributeValueInt();
							newCopiedNoteRow->yNote = yNote;
						}
						else if (!strcmp(tagName, "yDisplay")) {
							int16_t yDisplay = reader.readTagOrAttributeValueInt();
							newCopiedNoteRow->yDisplay = yDisplay;
						}
						else if (!strcmp(tagName, "noteDataWithSplitProb")) {

							noteHexLength = 28;
							int32_t minPos = 0;
							int32_t numElementsToAllocateFor = 0;

							if (!reader.prepareToReadTagOrAttributeValueOneCharAtATime()) {
								goto getOut;
							}

							{
								char const* firstChars = reader.readNextCharsOfTagOrAttributeValue(2);
								if (firstChars == nullptr || !startsHex(firstChars)) {
									goto getOut;
								}
							}

							while (true) {

								char const* hexChars = reader.readNextCharsOfTagOrAttributeValue(noteHexLength);
								if (!hexChars) {

									goto getOut;
								}

								// Never write past what numNotes allocated (or at all, if it hasn't been read). Keep
								// reading so the rest of the value is consumed.
								if (currentNote >= newCopiedNoteRow->numNotes) {
									continue;
								}

								Note* newNote = &newCopiedNoteRow->notes[currentNote];

								int32_t pos = hexToIntFixedLength(hexChars, 8);
								int32_t length = hexToIntFixedLength(&hexChars[8], 8);
								uint8_t velocity = hexToIntFixedLength(&hexChars[16], 2);
								uint8_t lift, probability, fill;
								Iterance iterance;
								fill = hexToIntFixedLength(&hexChars[26], 2);
								iterance = Iterance::fromInt(hexToIntFixedLength(&hexChars[22], 4));
								probability = hexToIntFixedLength(&hexChars[20], 2);
								lift = hexToIntFixedLength(&hexChars[18], 2);
								if (lift == 0 || lift > 127) {
									lift = kDefaultLiftValue;
								}

								newNote->pos = pos;
								newNote->length = length;
								newNote->velocity = velocity;
								newNote->probability = probability;
								newNote->lift = lift;
								newNote->iterance = iterance;
								newNote->fill = fill;
								newNote->lockSet = 0; // Locks aren't in the clipboard file format

								currentNote++;
							}
getOut: {}
						}
					}

					// Only paste notes that were actually read - the rest of the allocation is uninitialised
					newCopiedNoteRow->numNotes = std::min(newCopiedNoteRow->numNotes, currentNote);
				}
			}
		}
	}

	// Pasting notes to the View
	pasteNotes(overwriteExisting, true, noScaling, previewOnly, selectedDrumOnly);

	return Error::NONE;
}

void InstrumentClipView::doubleClipLengthAction() {

	// In an odd time signature, a clip that isn't whole bars long is first lengthened to the next whole bar, so that
	// doubling it then repeats whole bars. 4/4 doubles as it always has.
	if (lengthenToWholeBars()) {
		return;
	}

	// If too big...
	if (getCurrentClip()->loopLength > (kMaxSequenceLength >> 1)) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_MAXIMUM_LENGTH_REACHED));
		return;
	}

	Action* action = actionLogger.getNewAction(ActionType::CLIP_MULTIPLY, ActionAddition::NOT_ALLOWED);

	// Add the ConsequenceClipMultiply to the Action. This must happen before calling doubleClipLength(), which may add
	// note changes and deletions, because when redoing, those have to happen after (and they'll have no effect at all,
	// but who cares)
	if (action) {
		void* consMemory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceInstrumentClipMultiply));

		if (consMemory) {
			ConsequenceInstrumentClipMultiply* newConsequence = new (consMemory) ConsequenceInstrumentClipMultiply();
			action->addConsequence(newConsequence);
		}
	}

	// Double the length, and duplicate the Clip content too
	currentSong->doubleClipLength(getCurrentInstrumentClip(), action);

	zoomToMax(false);

	if (action) {
		action->xZoomClip[AFTER] = currentSong->xZoom[NAVIGATION_CLIP];
		action->xScrollClip[AFTER] = currentSong->xScroll[NAVIGATION_CLIP];
	}

	displayZoomLevel();

	if (display->haveOLED()) {
		display->consoleText("Clip multiplied");
	}
}

bool InstrumentClipView::lengthenToWholeBars() {
	Clip* clip = getCurrentClip();
	const TimeSignature& signature = clip->getEffectiveTimeSignature(*currentSong);
	if (signature.isDefault()) {
		return false;
	}
	const auto bar = static_cast<int32_t>(signature.barLength(currentSong->getBarLength()));
	const int32_t remainder = clip->loopLength % bar;
	if (remainder == 0) {
		return false;
	}

	const int32_t newLength = clip->loopLength - remainder + bar;
	if (newLength > kMaxSequenceLength) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_MAXIMUM_LENGTH_REACHED));
		return true;
	}

	Action* action = lengthenClip(newLength);

	if (!zoomToMax(false)) {
		uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0);
	}

	if (action) {
		action->xZoomClip[AFTER] = currentSong->xZoom[NAVIGATION_CLIP];
		action->xScrollClip[AFTER] = currentSong->xScroll[NAVIGATION_CLIP];
	}

	displayZoomLevel();

	if (display->haveOLED()) {
		display->consoleText("Clip lengthened to whole bars");
	}
	return true;
}

bool InstrumentClipView::createNewInstrument(OutputType newOutputType, deluge::SynthType synthType) {
	if (InstrumentClipMinder::createNewInstrument(newOutputType, synthType)) {
		recalculateColours();
		uiNeedsRendering(getRootUI());

		if (newOutputType == OutputType::KIT) {
			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

			NoteRow* noteRow = getCurrentInstrumentClip()->noteRows.getElement(0);

			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(0, noteRow);

			enterDrumCreator(modelStackWithNoteRow);
		}

		return true;
	}

	return false;
}

bool InstrumentClipView::changeOutputType(OutputType newOutputType) {

	if (getCurrentOutputType() == newOutputType) {
		return false;
	}

	if (InstrumentClipMinder::changeOutputType(newOutputType)) {
		recalculateColours();
		uiNeedsRendering(getRootUI());
		return true;
	}

	return false;
}

void InstrumentClipView::selectEncoderAction(int8_t offset) {

	exitedShortcutOverview = true;
	uiNeedsRendering(this);
	// User may be trying to edit noteCode...
	if (currentUIMode == UI_MODE_AUDITIONING) {
		if (Buttons::isButtonPressed(deluge::hid::button::SELECT_ENC)) {

			if (playbackHandler.isEitherClockActive() && playbackHandler.ticksLeftInCountIn) {
				return;
			}

			cutAuditionedNotesToOne();
			offsetNoteCodeAction(offset);
		}
		else {
			handleProbabilityOrIteranceEditing(offset, true);
		}
	}

	// Or set / create a new Drum
	else if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW) {
		if (Buttons::isButtonPressed(deluge::hid::button::SELECT_ENC)) {
			drumForNewNoteRow = flipThroughAvailableDrums(offset, drumForNewNoteRow, true);
			// setSelectedDrum(drumForNewNoteRow); // Can't - it doesn't have a NoteRow, and so we don't really know
			// where its ParamManager is!
			drawDrumName(drumForNewNoteRow);
		}
	}

	// Or, if user holding a note(s) down, we'll adjust probability / iterance instead
	else if (currentUIMode == UI_MODE_NOTES_PRESSED) {
		handleProbabilityOrIteranceEditing(offset, false);
	}
	// Or, normal option - trying to change Instrument presets
	else {
		InstrumentClipMinder::selectEncoderAction(offset);

		InstrumentClip* clip = getCurrentInstrumentClip();
		if (clip->output->type == OutputType::MIDI_OUT
		    && MIDITranspose::controlMethod == MIDITransposeControlMethod::CHROMATIC
		    && ((NonAudioInstrument*)clip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
			exitScaleMode();
			clip->inScaleMode = false;
		}
	}
}

void InstrumentClipView::handleProbabilityOrIteranceEditing(int8_t offset, bool editNoteRow) {
	bool hasProbabilityPopup = display->hasPopupOfType(PopupType::PROBABILITY);
	bool hasIterancePopup = display->hasPopupOfType(PopupType::ITERANCE);
	bool hasPopup = hasProbabilityPopup || hasIterancePopup;

	// if there's no probability or iterance pop-up yet and we're turning encoder left, edit probability
	// if there's a probability pop-up, continue editing probability
	bool shouldEditProbability = (!hasPopup && (offset < 0)) || hasProbabilityPopup;

	// if there's no probability or iterance pop-up yet and we're turning encoder right, edit iterance
	// if there's an iterance pop-up, continue editing iterance
	bool shouldEditIterance = (!hasPopup && (offset > 0)) || hasIterancePopup;

	if (shouldEditProbability) {
		if (editNoteRow) {
			setNoteRowProbabilityWithOffset(offset);
		}
		else {
			adjustNoteProbabilityWithOffset(offset);
		}
	}
	else if (shouldEditIterance) {
		if (editNoteRow) {
			setNoteRowIteranceWithOffset(offset, false);
		}
		else {
			adjustNoteIteranceWithOffset(offset, false);
		}
	}
}

const uint32_t editPadActionUIModes[] = {UI_MODE_NOTES_PRESSED, UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON, 0};

const uint32_t mutePadActionUIModes[] = {UI_MODE_AUDITIONING, UI_MODE_STUTTERING, 0};

const uint32_t auditionPadActionUIModes[] = {UI_MODE_AUDITIONING,
                                             UI_MODE_ADDING_DRUM_NOTEROW,
                                             UI_MODE_HORIZONTAL_SCROLL,
                                             UI_MODE_RECORD_COUNT_IN,
                                             UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON,
                                             UI_MODE_HOLDING_LOAD_BUTTON,
                                             0};

ActionResult InstrumentClipView::padAction(int32_t x, int32_t y, int32_t velocity) {

	// Drum Randomizer
	if (x == 15 && y == 2 && velocity > 0
	    && runtimeFeatureSettings.get(RuntimeFeatureSettingType::DrumRandomizer) == RuntimeFeatureStateToggle::On
	    && getCurrentOutputType() == OutputType::KIT && Buttons::isButtonPressed(deluge::hid::button::LOAD)) {

		if (sdRoutineLock) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}

		ActionResult result = potentiallyRandomizeDrumSamples();
		if (result == ActionResult::DEALT_WITH) {
			return result;
		}
	}

	// Edit pad action...
	if (x < kDisplayWidth) {
		if (sdRoutineLock) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}

		if (deluge::gui::noteClipboard.shortcutPadAction(x, y, velocity)) {
			return ActionResult::DEALT_WITH;
		}

		// Perhaps the user wants to enter the SoundEditor via a shortcut. They can do this by holding an audition pad
		// too - but this gets deactivated if they've done any "euclidean" or per-NoteRow editing already by holding
		// down that audition pad, because if they've done that, they're probably not intending to deliberately go into
		// the SoundEditor, but might be trying to edit notes. Which they currently can't do...
		if (velocity && (!isUIModeActive(UI_MODE_AUDITIONING) || !editedAnyPerNoteRowStuffSinceAuditioningBegan)) {
			// are we trying to enter the automation view velocity note editor
			// by pressing audition pad + velocity shortcut?
			if (isUIModeActive(UI_MODE_AUDITIONING) && automationView.isNoteVelocityEditorShortcut(x, y)) {
				return commandEnterNoteVelocityEditor(x, y);
			}
			// otherwise let's check for another shortcut pad action
			else {
				ActionResult soundEditorResult = soundEditor.potentialShortcutPadAction(x, y, velocity);

				if (soundEditorResult == ActionResult::NOT_DEALT_WITH) {
					goto doRegularEditPadActionProbably;
				}
				else {
					return soundEditorResult;
				}
			}
		}

		// Regular edit-pad action
		else {
doRegularEditPadActionProbably:
			if (isUIModeWithinRange(editPadActionUIModes)) {
				editPadAction(velocity, y, x, currentSong->xZoom[NAVIGATION_CLIP]);
			}
		}
	}

	// If mute pad action
	else if (x == kDisplayWidth) {
		if (currentUIMode == UI_MODE_MIDI_LEARN) [[unlikely]] {
			return commandLearnMutePad(y, velocity);
		}
		else if (isUIModeActive(UI_MODE_HOLDING_SONG_BUTTON)) {
			return commandActivateSongMacro(y, velocity);
		}
		else if (getCurrentOutputType() == OutputType::KIT && lastAuditionedYDisplay == y
		         && isUIModeActive(UI_MODE_AUDITIONING) && getNumNoteRowsAuditioning() == 1) {
			if (velocity != 0) {
				if (isUIModeActiveExclusively(UI_MODE_AUDITIONING)) {
					enterUIMode(UI_MODE_DRAGGING_KIT_NOTEROW);
				}
				else {
					goto maybeRegularMutePress;
				}
			}
			else {
				if (isUIModeActive(UI_MODE_DRAGGING_KIT_NOTEROW)) {
					exitUIMode(UI_MODE_DRAGGING_KIT_NOTEROW);
				}
				else {
					goto maybeRegularMutePress;
				}
			}
		}
		else {
maybeRegularMutePress:
			if (isUIModeWithinRange(mutePadActionUIModes) && velocity) {
				mutePadPress(y);
			}
		}
	}

	// Audition pad action
	else {
possiblyAuditionPad:
		if (x == kDisplayWidth + 1) {

			// "Learning" to this audition pad:
			if (isUIModeActiveExclusively(UI_MODE_MIDI_LEARN)) [[unlikely]] {
				if (getCurrentUI() == this) {
					InstrumentClip* clip = getCurrentInstrumentClip();
					Output* output = clip->output;
					OutputType outputType = output->type;
					return commandLearnAuditionPad(clip, output, outputType, y, velocity);
				}
			}

			// Changing the scale:
			else if (isUIModeActiveExclusively(UI_MODE_SCALE_MODE_BUTTON_PRESSED)) [[unlikely]] {
				if (sdRoutineLock) {
					return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
				}

				if (velocity && getCurrentOutputType() != OutputType::KIT) { // We probably couldn't have got this far
					                                                         // if it was a Kit, but let's just check
					toggleScaleModeOnButtonRelease = false;
					currentUIMode = UI_MODE_NONE;
					if (getCurrentInstrumentClip()->inScaleMode) {
						return commandChangeRootNote(y);
					}
					else {
						return commandEnterScaleModeWithRoot(y);
					}
				}
			}
			else if (currentUIMode == UI_MODE_HOLDING_SAVE_BUTTON && velocity) [[unlikely]] {
				InstrumentClip* clip = getCurrentInstrumentClip();
				Output* output = clip->output;
				OutputType outputType = output->type;
				return commandSaveKitRow(clip, output, outputType, y);
			}
			// We're quantizing: either adding a new note to the set being quantized, or removing.
			// In the first case we simply defer to auditionPadAction.
			else if (isUIModeActive(UI_MODE_QUANTIZE)) {
				if (velocity != 0) {
					return auditionPadAction(velocity, y, true);
				}
				else {
					return commandStopQuantize(y);
				}
			}

			// Actual basic audition pad press:
			else if (!velocity || isUIModeWithinRange(auditionPadActionUIModes)) {
				return auditionPadAction(velocity, y, Buttons::isShiftButtonPressed());
			}
		}
	}

	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::potentiallyRandomizeDrumSamples() {
	if (isUIModeActive(UI_MODE_HOLDING_LOAD_BUTTON)) {
		exitUIMode(UI_MODE_HOLDING_LOAD_BUTTON);
	}

	char chosenFilename[256] = "Nothing to randomize"; // not using "String" to avoid malloc etc. in hot loop

	InstrumentClip* instrumentClip = getCurrentInstrumentClip();

	// Randomize rows with pressed audition pads, or all non-muted rows?
	bool randomizeAll = false;
	int32_t nRows = 8;
	int32_t rowsRandomized = 0;
	if (Buttons::isButtonPressed(deluge::hid::button::AFFECT_ENTIRE)) {
		nRows = instrumentClip->noteRows.getNumElements();
		randomizeAll = true;
	}

	Kit* kit = (Kit*)instrumentClip->output;

	if (randomizeAll || isUIModeActive(UI_MODE_AUDITIONING)) {
		for (int32_t i = 0; i < nRows; i++) {

			// SHOULD this row be randomized?
			if (randomizeAll || auditionPadIsPressed[i]) {
				NoteRow* thisNoteRow;
				if (randomizeAll) {
					thisNoteRow = instrumentClip->noteRows.getElement(i);
					if (thisNoteRow->muted || thisNoteRow->hasNoNotes()) {
						continue;
					}
				}
				else {
					thisNoteRow = instrumentClip->getNoteRowOnScreen(i, currentSong);
				}

				// CAN this row be randomized?
				if (thisNoteRow == nullptr) {
					continue;
				}
				Drum* drum = thisNoteRow->drum;
				ActionResult result = potentiallyRandomizeDrumSample(kit, drum, chosenFilename);
				if (result == ActionResult::DEALT_WITH) {
					return result;
				}
				else if (result == ActionResult::ACTIONED_AND_CAUSED_CHANGE) {
					rowsRandomized++;
				}
			}
		}
	}
	else {
		ActionResult result = potentiallyRandomizeDrumSample(kit, kit->selectedDrum, chosenFilename);
		if (result == ActionResult::DEALT_WITH) {
			return result;
		}
		else if (result == ActionResult::ACTIONED_AND_CAUSED_CHANGE) {
			rowsRandomized++;
		}
	}

	switch (rowsRandomized) {
	case 0:
		// if no row was selected and shift was not pressed, we assume it was a regular edit pad press
		return ActionResult::NOT_DEALT_WITH;

	case 1:
		display->displayPopup(chosenFilename);
		return ActionResult::DEALT_WITH;

	default:
		if (randomizeAll) {
			display->displayPopup("Randomized active rows");
		}
		else {
			display->displayPopup("Randomized selected rows");
		}
		return ActionResult::DEALT_WITH;
	}
}

ActionResult InstrumentClipView::potentiallyRandomizeDrumSample(Kit* kit, Drum* drum, char* chosenFilename) {
	// we can only randomize a sound drum as only sound drum's have a sample
	if (drum == nullptr || drum->type != DrumType::SOUND) {
		return ActionResult::NOT_DEALT_WITH;
	}
	SoundDrum* soundDrum = (SoundDrum*)drum;
	MultiRange* r = soundDrum->sources[0].getRange(0);
	if (r == nullptr) {
		return ActionResult::NOT_DEALT_WITH;
	}
	AudioFileHolder* afh = r->getAudioFileHolder();
	if (afh == nullptr) {
		return ActionResult::NOT_DEALT_WITH;
	}
	char const* path = afh->filePath.get();
	if (path == &nothing) {
		return ActionResult::NOT_DEALT_WITH;
	}
	char const* slashAddress = strrchr(path, '/');
	if (slashAddress == nullptr) {
		return ActionResult::NOT_DEALT_WITH;
	}

	// This allocation avoids shenanigans with trying to terminate in place to get a subpath.
	// I think the afh filepath can get changed in this process so putting it back could later crash.
	String dirPath;
	if (dirPath.set(path, slashAddress - path) != Error::NONE) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return ActionResult::DEALT_WITH;
	}

	// Open directory of current audio file
	staticDIR = D_TRY_CATCH(FatFS::Directory::open(dirPath.get()), error, {
		display->displayError(Error::SD_CARD);
		return ActionResult::DEALT_WITH;
	});

	// Select random audio file from directory
	int32_t fileCount = 0;
	while (f_readdir(&staticDIR.inner(), &staticFNO) == FR_OK && staticFNO.fname[0] != 0) {
		audioFileManager.loadAnyEnqueuedClusters();
		if (staticFNO.fattrib & AM_DIR || !isAudioFilename(staticFNO.fname)) {
			continue;
		}
		if (random(fileCount++) == 0) { // Algorithm: Reservoir Sampling with k=1
			strncpy(chosenFilename, staticFNO.fname, 256);
		}
	}

	// Assign new audio file
	if (fileCount) {
		AudioEngine::stopAnyPreviewing();
		soundDrum->killAllVoices();

		afh->setAudioFile(nullptr);
		afh->filePath.set(&dirPath);
		afh->filePath.concatenate("/");
		afh->filePath.concatenate(chosenFilename);
		afh->loadFile(false, true, true, 1, nullptr, false);

		char* dot = strrchr(chosenFilename, '.');
		if (dot) {
			// Remove the extension (e.g., ".WAV", ".AIFF") from chosenFilename before assigning as name
			*dot = '\0';
		}
		soundDrum->drumName = chosenFilename;
		kit->beenEdited();

		// we've randomized a drum sample
		return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
	}

	// we didn't randomize a drum sample
	return ActionResult::NOT_DEALT_WITH;
}

ActionResult InstrumentClipView::commandEnterNoteVelocityEditor(int32_t x, int32_t y) {
	Clip* clip = getCurrentClip();
	if (automationView.inAutomationEditor()) {
		automationView.initParameterSelection(false);
	}
	automationView.automationParamType = AutomationParamType::NOTE_VELOCITY;
	clip->lastSelectedParamShortcutX = x;
	clip->lastSelectedParamShortcutY = y;
	changeRootUI(&automationView);
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandLearnMutePad(int32_t y, int32_t velocity) {
	if (sdRoutineLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}

	if (getCurrentOutputType() != OutputType::KIT) {
		return ActionResult::DEALT_WITH;
	}

	NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(y, currentSong);
	if (!noteRow || !noteRow->drum) {
		return ActionResult::DEALT_WITH;
	}

	view.noteRowMuteMidiLearnPadPressed(velocity, noteRow);

	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandLearnAuditionPad(InstrumentClip* clip, Output* output, OutputType outputType,
                                                         int32_t y, int32_t velocity) {
	if (sdRoutineLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}

	if (outputType == OutputType::KIT) {
		NoteRow* thisNoteRow = clip->getNoteRowOnScreen(y, currentSong);
		if (!thisNoteRow || !thisNoteRow->drum) {
			return ActionResult::DEALT_WITH;
		}
		view.drumMidiLearnPadPressed(velocity, thisNoteRow->drum, (Kit*)output);
	}
	else {
		view.instrumentMidiLearnPadPressed(velocity, (MelodicInstrument*)output);
	}
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandSaveKitRow(InstrumentClip* clip, Output* output, OutputType outputType,
                                                   int32_t y) {
	Instrument* instrument = getCurrentInstrument();

	bool isKit = (instrument->type == OutputType::KIT);
	if (isKit) {
		// this is fine - since it's a kit we don't need the song, it's only used to check scale for
		// instrument clips
		NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(y, nullptr, nullptr); // On *current* clip!

		if (noteRow && noteRow->drum && noteRow->drum->type == DrumType::SOUND) {
			auto* drum = static_cast<SoundDrum*>(noteRow->drum);
			currentUIMode = UI_MODE_NONE;
			indicator_leds::setLedState(IndicatorLED::SAVE, false);
			saveKitRowUI.setup(static_cast<SoundDrum*>(drum), &noteRow->paramManager);
			openUI(&saveKitRowUI);
		}
	}

	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandActivateSongMacro(int32_t y, int32_t velocity) {
	if (sdRoutineLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}
	// render that you're holding the macro
	if (velocity) {
		uiNeedsRendering(this, 0, 0xFFFFFFFF);
	}
	// activate macro on release
	else {
		view.activateMacro(y);
	}
	return ActionResult::DEALT_WITH;
}

uint8_t InstrumentClipView::getEditPadPressXDisplayOnScreen(uint8_t yDisplay) {
	for (int32_t i = 0; i < kEditPadPressBufferSize; i++) {
		if (editPadPresses[i].isActive && editPadPresses[i].yDisplay == yDisplay) {
			return editPadPresses[i].xDisplay;
		}
	}

	return 0; // Presumably impossible case
}

void InstrumentClipView::editPadAction(bool state, uint8_t yDisplay, uint8_t xDisplay, uint32_t xZoom) {
	RootUI* rootUI = getRootUI();

	uint32_t squareStart = getPosFromSquare(xDisplay);

	InstrumentClip* clip = getCurrentInstrumentClip();
	Instrument* instrument = (Instrument*)clip->output;

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	// If button down
	if (state) {

		// Don't allow further new presses if already done nudging
		if (numEditPadPresses && doneAnyNudgingSinceFirstEditPadPress) {
			return;
		}

		if (!isSquareDefined(xDisplay)) {
			return;
		}

		// Get existing NoteRow if there was one
		ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(yDisplay, modelStack);

		// In a scale-mode clip, the pad may be showing an accidental (a note outside the scale, drawn on this row).
		// If so, the press goes to that hidden row.
		std::optional<int16_t> yNoteOverride;
		if (auto hidden = AccidentalRows::Layout().hiddenYNotes(yDisplay)) {
			bool routed = false;

			// A second press to the right of a held accidental is a note-length edit of that accidental
			if (numEditPadPressesPerNoteRowOnScreen[yDisplay] == 1
			    && static_cast<int32_t>(timeLastEditPadPress + kEditPadHoldTime - AudioEngine::audioSampleTimer) < 0) {
				for (int32_t p = 0; p < kEditPadPressBufferSize; p++) {
					if (editPadPresses[p].isActive && editPadPresses[p].yDisplay == yDisplay) {
						if (editPadPresses[p].xDisplay < xDisplay) {
							// Length edit of the held press's own row, accidental or not. Don't probe the hidden rows,
							// or the edit would be applied to one of them.
							routed = true;
							if (editPadPresses[p].yNoteOverride) {
								yNoteOverride = editPadPresses[p].yNoteOverride;
								modelStackWithNoteRow = clip->getNoteRowForYNote(*yNoteOverride, modelStack);
							}
						}
						break;
					}
				}
			}

			// Otherwise resolve the visible note, with in-scale notes taking priority.
			if (!routed) {
				modelStackWithNoteRow = AccidentalRows::noteRowForPad(xDisplay, yDisplay, modelStack);
				if (modelStackWithNoteRow->getNoteRowAllowNull()
				    && modelStackWithNoteRow->noteRowId != clip->getYNoteFromYDisplay(yDisplay, currentSong)) {
					yNoteOverride = static_cast<int16_t>(modelStackWithNoteRow->noteRowId);
				}
			}
		}

		// If no NoteRow yet...
		if (!modelStackWithNoteRow->getNoteRowAllowNull()) {

			// Just check we're not beyond Clip length
			if (squareStart >= clip->loopLength) {
				return;
			}

			bool inNoteRowEditor = getCurrentUI() == &soundEditor && soundEditor.inNoteRowEditor();

			// if you're in note row editor, don't create new note row's for kit's
			if (inNoteRowEditor && instrument->type == OutputType::KIT) {
				return;
			}

			// And create the new NoteRow
			modelStackWithNoteRow = createNoteRowForYDisplay(modelStack, yDisplay);
			if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
				if (instrument->type == OutputType::KIT) {
					setSelectedDrum(nullptr);
				}
				return;
			}

			// If that just created a new NoteRow for a Kit, then we can't undo any further back than this
			if (instrument->type == OutputType::KIT) {
				actionLogger.deleteAllLogs();
			}
		}

		int32_t effectiveLength = modelStackWithNoteRow->getLoopLength();

		// Now that we've definitely got a NoteRow, check against NoteRow "effective" length here (though it'll very
		// possibly be the same as the Clip length we may have tested against above).
		if (squareStart >= effectiveLength) {
			return;
		}

		uint32_t squareWidth = getSquareWidth(xDisplay, effectiveLength);

		NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();

		ParamManagerForTimeline* paramManager = nullptr;
		if (instrument->type == OutputType::SYNTH) {
			paramManager = &clip->paramManager;
		}
		else if (instrument->type == OutputType::KIT) {
			paramManager = &noteRow->paramManager;
		}

		// If this is a note-length-edit press...and you're not in the note editor
		if (!(getCurrentUI() == &soundEditor && soundEditor.inNoteEditor())
		    && numEditPadPressesPerNoteRowOnScreen[yDisplay] == 1
		    && (int32_t)(timeLastEditPadPress + kEditPadHoldTime - AudioEngine::audioSampleTimer) < 0
		    && (clip->allowNoteTails(modelStackWithNoteRow) || noteLocks.heldNoteLocksSustain(yDisplay))
		    && getEditPadPressXDisplayOnScreen(yDisplay) < xDisplay) {

			// Find that original press
			int32_t i;
			for (i = 0; i < kEditPadPressBufferSize; i++) {
				if (editPadPresses[i].isActive && editPadPresses[i].yDisplay == yDisplay) {
					break;
				}
			}

			// If we found it...
			if (i < kEditPadPressBufferSize) {

				int32_t oldLength;
				int32_t noteStartPos;
				bool haveNote = false;

				// If multiple notes, pick the last one
				if (editPadPresses[i].isBlurredSquare) {
					int32_t noteI = noteRow->notes.search(squareStart + squareWidth, LESS);
					Note* note = noteRow->notes.getElement(noteI);
					if (note) {
						oldLength = note->getLength();
						noteStartPos = note->pos;
						haveNote = true;
					}
				}

				else {
					oldLength = editPadPresses[i].intendedLength;
					noteStartPos = editPadPresses[i].intendedPos;
					haveNote = true;
				}

				if (haveNote) {

					// First, figure out the lengh to take the note up to the start of the pressed square. Put it in
					// newLength
					int32_t newLength = squareStart - noteStartPos;
					if (newLength < 0) {
						newLength += effectiveLength; // Wrapped note
					}

					// If current square wasn't occupied at all to begin with, fill it up
					if (oldLength <= newLength) {
						newLength += squareWidth;
					}

					if (newLength == 0) {
						newLength = squareWidth; // Protection - otherwise we could end up with a 0-length note!
					}

					Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);

					int32_t areaStart, areaWidth;
					bool actuallyExtendNoteAtStartOfArea = (newLength > oldLength);

					if (actuallyExtendNoteAtStartOfArea) { // Increasing length

						// Make sure it doesn't eat into the next note
						int32_t maxLength = noteRow->getDistanceToNextNote(noteStartPos, modelStackWithNoteRow);
						newLength = std::min(newLength, maxLength);

						areaStart = noteStartPos;
						areaWidth = newLength;
					}

					else { // Decreasing length
						areaStart = noteStartPos + newLength;
						areaWidth = oldLength - newLength;
					}

					noteRow->clearArea(areaStart, areaWidth, modelStackWithNoteRow, action, clip->getWrapEditLevel(),
					                   actuallyExtendNoteAtStartOfArea);

					if (!editPadPresses[i].isBlurredSquare) {
						editPadPresses[i].intendedLength = newLength;
					}
					editPadPresses[i].deleteOnDepress = false;
					// The knobs edit the held notes, so their region now ends where the lengthened note does
					if (view.modLength != 0u && view.modNoteRowId == modelStackWithNoteRow->noteRowId
					    && static_cast<uint32_t>(noteStartPos) >= view.modPos) {
						view.setModRegion(view.modPos, noteStartPos + newLength - view.modPos,
						                  modelStackWithNoteRow->noteRowId, view.modRowLength);
					}
					if (rootUI == this) {
						uiNeedsRendering(this, 1 << yDisplay, 0);
					}

					if (instrument->type == OutputType::KIT) {
						setSelectedDrum(noteRow->drum);
					}

					noteRow->getRowSquareInfo(effectiveLength, gridSquareInfo[yDisplay]);
				}
			}
		}

		// Or, if this is a regular create-or-select press...
		else {

			timeLastEditPadPress = AudioEngine::audioSampleTimer;
			// Find an empty space in the press buffer, if there is one
			int32_t i;
			for (i = 0; i < kEditPadPressBufferSize; i++) {
				if (!editPadPresses[i].isActive) {
					break;
				}
			}
			if (i < kEditPadPressBufferSize) {

				ParamManagerForTimeline* paramManagerDummy;
				Sound* sound = getSoundForNoteRow(noteRow, &paramManagerDummy);

				uint32_t whichRowsToReRender = (1 << yDisplay);

				Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);

				uint32_t desiredNoteLength = squareWidth;
				if (sound) {

					int32_t yNote;

					if (instrument->type == OutputType::KIT) {
						yNote = 60;
					}
					else {
						yNote = noteRow->y;
					}

					// If a time-synced sample...
					uint32_t sampleLength = sound->hasAnyTimeStretchSyncing(paramManager, true, yNote);
					if (sampleLength) {
						uint32_t sampleLengthInTicks =
						    ((uint64_t)sampleLength << 32) / currentSong->timePerTimerTickBig;

						// Previously I was having it always jump to a "square" number, but as James Meharry pointed
						// out, what if the Clip is deliberately a non-square length?
						desiredNoteLength = effectiveLength;
						while (!(desiredNoteLength & 1)) {
							desiredNoteLength >>= 1;
						}

						while (desiredNoteLength * 1.41 < sampleLengthInTicks) {
							desiredNoteLength <<= 1;
						}

						// If desired note length too long and no existing notes, extend the Clip (or if the NoteRow has
						// independent length, do that instead).
						if (noteRow->hasNoNotes() && !clip->wrapEditing && desiredNoteLength > effectiveLength) {
							squareStart = 0;
							if (noteRow->loopLengthIfIndependent) {
								noteRow->loopLengthIfIndependent = desiredNoteLength;
							}
							else {
								currentSong->setClipLength(clip, desiredNoteLength, action);

								// Clip length changing may visually change other rows too, so must re-render them all
								whichRowsToReRender = 0xFFFFFFFF;
							}
						}
					}

					// Or if general cut-mode samples - but only for kit Clips, not synth
					else if (instrument->type == OutputType::KIT) {
						bool anyLooping;
						sampleLength = sound->hasCutOrLoopModeSamples(paramManager, yNote, &anyLooping);
						if (sampleLength) {

							// If sample loops, we want to cut out before we get to the loop-point
							if (anyLooping) {
								desiredNoteLength = ((uint64_t)sampleLength << 32) / currentSong->timePerTimerTickBig;
							}

							// Or if sample doesn't loop, we want to extend just past the end point
							else {
								desiredNoteLength =
								    (int32_t)((sampleLength - 2) / currentSong->getTimePerTimerTickFloat()) + 1;
							}
						}
					}

					desiredNoteLength = std::max(desiredNoteLength, squareWidth);
				}

				uint32_t maxNoteLengthHere = clip->getWrapEditLevel();
				desiredNoteLength = std::min(desiredNoteLength, maxNoteLengthHere);

				Note* firstNote;
				Note* lastNote;
				uint8_t squareType =
				    noteRow->getSquareType(squareStart, squareWidth, &firstNote, &lastNote, modelStackWithNoteRow,
				                           clip->allowNoteTails(modelStackWithNoteRow), desiredNoteLength, action,
				                           playbackHandler.isEitherClockActive() && currentSong->isClipActive(clip),
				                           isUIModeActive(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON));

				// If error (no ram left), get out
				if (!squareType) {
					display->displayError(Error::INSUFFICIENT_RAM);
					return;
				}

				// Otherwise, we've selected a note
				else {

					shouldIgnoreVerticalScrollKnobActionIfNotAlsoPressedForThisNotePress = false;

					// If this is the first press, record the time
					if (numEditPadPresses == 0) {
						timeFirstEditPadPress = AudioEngine::audioSampleTimer;
						doneAnyNudgingSinceFirstEditPadPress = false;
						offsettingNudgeNumberDisplay = false;
						shouldIgnoreHorizontalScrollKnobActionIfNotAlsoPressedForThisNotePress = false;
					}

					if (squareType == SQUARE_BLURRED) {
						editPadPresses[i].intendedPos = squareStart;
						editPadPresses[i].intendedLength = squareWidth;
						editPadPresses[i].deleteOnDepress = true;
					}
					else {
						editPadPresses[i].intendedPos = lastNote->pos;
						editPadPresses[i].intendedLength = lastNote->getLength();
						editPadPresses[i].deleteOnDepress =
						    (squareType == SQUARE_NOTE_HEAD || squareType == SQUARE_NOTE_TAIL_UNMODIFIED);
					}

					editPadPresses[i].isBlurredSquare = (squareType == SQUARE_BLURRED);
					editPadPresses[i].intendedVelocity = firstNote->getVelocity();
					editPadPresses[i].intendedProbability = firstNote->getProbability();
					editPadPresses[i].intendedIterance = firstNote->getIterance();
					editPadPresses[i].intendedFill = firstNote->getFill();
					editPadPresses[i].isActive = true;
					editPadPresses[i].yDisplay = yDisplay;
					editPadPresses[i].xDisplay = xDisplay;
					editPadPresses[i].yNoteOverride = yNoteOverride;
					editPadPresses[i].deleteOnScroll = true;
					editPadPresses[i].mpeCachedYet = false;
					for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
						editPadPresses[i].stolenMPE[m].num = 0;
					}
					numEditPadPresses++;
					numEditPadPressesPerNoteRowOnScreen[yDisplay]++;
					enterUIMode(UI_MODE_NOTES_PRESSED);

					// If new note...
					if (squareType == SQUARE_NEW_NOTE) {

						// If we're cross-screen-editing, create other corresponding notes too
						if (clip->wrapEditing) {
							Error error = noteRow->addCorrespondingNotes(
							    squareStart, desiredNoteLength, editPadPresses[i].intendedVelocity,
							    modelStackWithNoteRow, clip->allowNoteTails(modelStackWithNoteRow), action);

							if (error != Error::NONE) {
								display->displayError(Error::INSUFFICIENT_RAM);
							}

							// addCorrespondingNotes() rebuilds the note array and can free the old one, so firstNote
							// and lastNote (the new note at squareStart) must be found again in the new array
							firstNote = lastNote =
							    noteRow->notes.getElement(noteRow->notes.search(squareStart, GREATER_OR_EQUAL));
						}
					}

					if (instrument->type == OutputType::KIT) {
						setSelectedDrum(noteRow->drum);
					}

					// Edit mod knob values for the held notes, from the first one's start to the last one's end: the
					// square's note, or the leftmost to the rightmost of a blurred square's. Can only set the mod
					// region after setting the selected drum! Otherwise the params' currentValues don't end up right
					view.setModRegion(firstNote->pos,
					                  static_cast<uint32_t>(lastNote->pos + lastNote->getLength() - firstNote->pos),
					                  modelStackWithNoteRow->noteRowId, modelStackWithNoteRow->getLoopLength());

					// Knob turns while this is held can lock the note's params; arm its slot before the audition
					// below, so the auditioned voice can be found and updated as they come in
					editPadPresses[i].intendedLockSet = 0; // Only meaningful once a vertical drag lifts the note
					noteLocks.arm(i);

					// Now that we're holding a note down, get set up for if the user wants to edit its MPE values.
					for (int32_t t = 0; t < MPE_RECORD_LENGTH_FOR_NOTE_EDITING; t++) {
						mpeValuesAtHighestPressure[t][0] = 0;
						mpeValuesAtHighestPressure[t][1] = 0;
						mpeValuesAtHighestPressure[t][2] = -1; // -1 means not valid yet
					}
					mpeMostRecentPressure = 0;
					mpeRecordLastUpdateTime = AudioEngine::audioSampleTimer;

					reassessAuditionStatus(yDisplay);

					noteRow->getRowSquareInfo(effectiveLength, gridSquareInfo[yDisplay]);
				}

				// Might need to re-render row, if it was changed
				if (rootUI == this && (squareType == SQUARE_NEW_NOTE || squareType == SQUARE_NOTE_TAIL_MODIFIED)) {
					uiNeedsRendering(this, whichRowsToReRender, 0);
				}
			}
		}
	}

	// Or if pad press ended...
	else {

		// Find the corresponding press, if there is one
		int32_t i;
		for (i = 0; i < kEditPadPressBufferSize; i++) {
			if (editPadPresses[i].isActive && editPadPresses[i].yDisplay == yDisplay
			    && editPadPresses[i].xDisplay == xDisplay) {
				break;
			}
		}

		// If we found it...
		if (i < kEditPadPressBufferSize) {

			display->cancelPopup(); // Crude way of getting rid of the probability-editing permanent popup

			uint8_t velocity = editPadPresses[i].intendedVelocity;

			// Must mark it as inactive first, otherwise, the note-deletion code may do so and then we'd do it again
			// here
			endEditPadPress(i);

			// if you're holding multiple notes across multiple rows, we don't want to delete any of them
			// because you might be trying to, for example, edit the probability of multiple notes
			// or just view their values in the note row editor
			// removing the chance of any of the notes being deleted ensures no accidents
			bool shouldDeleteOnDepress = numEditPadPressesPerNoteRowOnScreen[yDisplay] == numEditPadPresses;

			// If we're meant to be deleting it on depress...
			if (shouldDeleteOnDepress && editPadPresses[i].deleteOnDepress
			    && AudioEngine::audioSampleTimer - timeLastEditPadPress < kShortPressTime) {

				ModelStackWithNoteRow* modelStackWithNoteRow =
				    accidentalRows.noteRowForPress(editPadPresses[i], modelStack);

				Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);

				NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();

				int32_t wrapEditLevel = clip->getWrapEditLevel();

				noteRow->clearArea(squareStart, getSquareWidth(xDisplay, modelStackWithNoteRow->getLoopLength()),
				                   modelStackWithNoteRow, action, wrapEditLevel);

				noteRow->clearMPEUpUntilNextNote(modelStackWithNoteRow, squareStart, wrapEditLevel, true);

				if (rootUI == this) {
					uiNeedsRendering(this, 1 << yDisplay, 0);
				}
			}

			// Or if not deleting...
			else {
				if (rootUI == this) {
					instrument->defaultVelocity = velocity;
				}
			}

			// Close last note nudge action, if there was one - so each such action is for one consistent set of notes
			actionLogger.closeAction(ActionType::NOTE_NUDGE);

			// If *all* presses are now ended
			checkIfAllEditPadPressesEnded();

			reassessAuditionStatus(yDisplay);
		}
	}
}

Sound* InstrumentClipView::getSoundForNoteRow(NoteRow* noteRow, ParamManagerForTimeline** getParamManager) {
	if (getCurrentOutputType() == OutputType::SYNTH) {
		*getParamManager = &getCurrentClip()->paramManager;
		return (SoundInstrument*)getCurrentOutput();
	}
	else if (getCurrentOutputType() == OutputType::KIT && noteRow && noteRow->drum
	         && noteRow->drum->type == DrumType::SOUND) {
		if (!noteRow) {
			return nullptr;
		}
		*getParamManager = &noteRow->paramManager;
		return (SoundDrum*)noteRow->drum;
	}
	else {
		*getParamManager = nullptr;
		return nullptr;
	}
}

void InstrumentClipView::endEditPadPress(uint8_t i) {
	// Every way a press ends comes through here: commit its pending parameter-lock edits now (no-op if none)
	noteLocks.commit(i);

	gridSquareInfo[editPadPresses[i].yDisplay][editPadPresses[i].xDisplay].isValid = false;
	editPadPresses[i].isActive = false;
	numEditPadPresses--;
	numEditPadPressesPerNoteRowOnScreen[editPadPresses[i].yDisplay]--;

	for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
		if (editPadPresses[i].stolenMPE[m].num) {
			delugeDealloc(editPadPresses[i].stolenMPE[m].nodes);
			// Not every place that reuses this slot resets it (the automation editor's pad presses don't), so leave it
			// empty rather than pointing at freed memory
			editPadPresses[i].stolenMPE[m].nodes = nullptr;
			editPadPresses[i].stolenMPE[m].num = 0;
		}
	}
}

void InstrumentClipView::endAllEditPadPresses() {
	for (int32_t i = 0; i < kEditPadPressBufferSize; i++) {
		if (editPadPresses[i].isActive) {
			endEditPadPress(i);
			checkIfAllEditPadPressesEnded(false);
			// don't reassess audition status if clock is active
			if (!playbackHandler.isEitherClockActive()) {
				reassessAuditionStatus(editPadPresses[i].yDisplay);
			}
		}
	}
}

void InstrumentClipView::checkIfAllEditPadPressesEnded(bool mayRenderSidebar) {
	if (numEditPadPresses == 0) {
		view.setModRegion();
		exitUIMode(UI_MODE_NOTES_PRESSED);
		actionLogger.closeAction(ActionType::NOTE_EDIT);
		quantizeAmount = 0;
	}
}

// adjust a note's velocity when pressing and holding a pad with a note in it and turning the horizontal encoder <>
// this function is also called from the automation velocity editing view
void InstrumentClipView::adjustVelocity(int32_t velocityChange, bool display_value) {
	// adjust velocity of note's pressed or remembered (if you're in note editor menu)
	auto edit_targets = get_note_edit_targets();
	int32_t velocityValue = 0;

	UI* currentUI = getCurrentUI();
	bool inAutomationView = currentUI == &automationView;
	bool inSoundEditor = currentUI == &soundEditor;

	Action* action;
	// Sean: we're only going to adjust velocity when there's a pop-up or we're in automation velocity editing view
	// or we're in the sound editor note editor
	// no need to get an action otherwise
	if (display->hasPopup() || inAutomationView || inSoundEditor) {
		action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
		if (!action) {
			return; // Necessary why?
		}
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	for (int32_t i = 0; i < edit_targets.size(); i++) {
		if (edit_targets[i].isActive) {
			edit_targets[i].deleteOnDepress = false;

			ModelStackWithNoteRow* modelStackWithNoteRow = get_note_edit_row(modelStack, edit_targets[i]);
			NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();

			// Multiple notes in square
			if (edit_targets[i].isBlurredSquare) {

				uint32_t velocitySumThisSquare = 0;
				uint32_t numNotesThisSquare = 0;

				int32_t noteI = noteRow->notes.search(edit_targets[i].intendedPos, GREATER_OR_EQUAL);
				Note* note = noteRow->notes.getElement(noteI);
				while (note && note->pos - edit_targets[i].intendedPos < edit_targets[i].intendedLength) {
					// Sean: check for pop-up so that you don't change encoder turn (cause you may just want to see the
					// value) in automation view we change it right away because you see the value on the display when
					// pressing pad
					if (display->hasPopup() || inAutomationView || inSoundEditor) {
						noteRow->changeNotesAcrossAllScreens(note->pos, modelStackWithNoteRow, action,
						                                     CORRESPONDING_NOTES_ADJUST_VELOCITY, velocityChange);
					}

					updateVelocityValue(velocityValue, note->getVelocity());

					numNotesThisSquare++;
					velocitySumThisSquare += note->getVelocity();

					noteI++;
					note = noteRow->notes.getElement(noteI);
				}

				// Sean: We're adjusting the intendedVelocity here because this is the velocity that is used to audition
				// the pad press note so you can hear the velocity changes as you're holding the note down
				edit_targets[i].intendedVelocity = velocitySumThisSquare / numNotesThisSquare;
			}

			// Only one note in square
			else {
				if (display->hasPopup() || inAutomationView || inSoundEditor) {
					// Sean: We're adjusting the intendedVelocity here because this is the velocity that is used to
					// audition the pad press note so you can hear the velocity changes as you're holding the note down
					edit_targets[i].intendedVelocity =
					    std::clamp<int32_t>((int32_t)edit_targets[i].intendedVelocity + velocityChange, 1, 127);
					noteRow->changeNotesAcrossAllScreens(edit_targets[i].intendedPos, modelStackWithNoteRow, action,
					                                     CORRESPONDING_NOTES_ADJUST_VELOCITY, velocityChange);
				}

				updateVelocityValue(velocityValue, edit_targets[i].intendedVelocity);
			}

			// grid square info is only valid when we're pressing pads
			if (numEditPadPresses) {
				gridSquareInfo[edit_targets[i].yDisplay][edit_targets[i].xDisplay].averageVelocity =
				    edit_targets[i].intendedVelocity;
			}
			uiNeedsRendering(this, 0xFFFFFFFF, 0);
		}
	}

	// the only time this is false is if you're calling this function from the note editor
	// so we don't want to refresh menu twice
	if (display_value) {
		bool velocity_menu_displayed = false; // default is to show velocity change as a popup

		// check if we're currently in the sound editor
		if (inSoundEditor) {
			// check if we're in the note editor menu or note velocity menu

			// get the current menu item
			MenuItem* current_item = soundEditor.getCurrentMenuItem();

			// is the velocity menu currently displayed?
			// it is displayed if the current item is the note editor velocity menu or the note editor horizontal menu
			velocity_menu_displayed = (current_item == &noteVelocityMenu)
			                          || (current_item == &noteEditorRootMenu
			                              && noteEditorRootMenu.renderingStyle() == menu_item::Submenu::HORIZONTAL);

			if (velocity_menu_displayed) {
				current_item->readValueAgain();
			}
		}

		// if velocity menu is not displayed, then you're on 7seg or in oled vertical menu
		// so display popup
		if (!velocity_menu_displayed) {
			displayVelocity(velocityValue, velocityChange);
		}
	}

	// update instrument default velocity value
	if (velocityValue != 255) {
		getCurrentInstrument()->defaultVelocity = velocityValue;
	}

	reassessAllAuditionStatus();
}

// determines whether or not you're trying to adjust the velocities of multiple notes
// with different starting velocities (prior to adjustment)
// used to determine whether to display the updated velocity value or a generalized
// "velocity increased / decreased" message
void InstrumentClipView::updateVelocityValue(int32_t& velocityValue, int32_t newVelocity) {
	// Compares velocityValue to newVelocity
	// Sets velocityValue to newVelocity if velocityValue is 0.
	// Keeps velocityValue the same if they're equal
	// Sets velocityValue to 255 if they're different
	// -> which means there's multiple notes with different velocities in a square
	if (velocityValue == 0) {
		velocityValue = newVelocity;
	}
	else {
		if (velocityValue != newVelocity) {
			velocityValue = 255; // Means "multiple"
		}
	}
}

// display updated velocity value for note(s) edited or generalized "velocity increased / decreased" message
void InstrumentClipView::displayVelocity(int32_t velocityValue, int32_t velocityChange) {
	if (velocityValue) {
		char buffer[22];
		char const* displayString;
		if (velocityValue == 255) {
			// this happens when you're holding two or more notes that have two different velocities, so it can't show
			// the current velocity value (so it just says note velocities have increased or decreased)
			if (velocityChange >= 0) {
				displayString = deluge::l10n::get(deluge::l10n::String::STRING_FOR_VELOCITY_INCREASED);
			}
			else {
				displayString = deluge::l10n::get(deluge::l10n::String::STRING_FOR_VELOCITY_DECREASED);
			}

			popupVelocity(displayString);

			// Rohan: Don't bother trying to think of some smart way to update lastVelocityInteractedWith. It'll get
			// updated when user releases last press.
		}
		else {
			// if we're not in automation view, show popup
			// automation view is currently only used in this context with velocity view
			// which takes care of drawing velocity changes on the display
			if (getCurrentUI() != &automationView) {
				if (display->haveOLED()) {
					strcpy(buffer, "Velocity: ");
					intToString(velocityValue, buffer + strlen(buffer));
				}
				else {
					intToString(velocityValue, buffer);
				}

				displayString = buffer;

				popupVelocity(displayString);
			}
		}
	}
}

// display velocity popup
void InstrumentClipView::popupVelocity(char const* displayString) {
	if (display->haveOLED()) {
		display->popupText(displayString);
	}
	else {
		display->displayPopup(displayString, 0, true);
	}
}

void InstrumentClipView::adjustNoteProbabilityWithOffset(int32_t offset) {
	adjustNoteParameterValue(offset, -1, CORRESPONDING_NOTES_SET_PROBABILITY, 1, kNumProbabilityValues);
}

void InstrumentClipView::adjustNoteIteranceWithOffset(int32_t offset, bool allowTogglingBetweenPresetsAndCustom) {
	adjustNoteParameterValue(offset, -1, CORRESPONDING_NOTES_SET_ITERANCE, 0, kNumIterancePresets + 1,
	                         allowTogglingBetweenPresetsAndCustom);
}

void InstrumentClipView::adjustNoteIteranceWithFinalValue(Iterance finalValue) {
	adjustNoteParameterValue(0, finalValue.toInt(), CORRESPONDING_NOTES_SET_ITERANCE, 0, kNumIterancePresets + 1);
}

void InstrumentClipView::adjustNoteFillWithOffset(int32_t offset) {
	adjustNoteParameterValue(offset, -1, CORRESPONDING_NOTES_SET_FILL, FillMode::OFF, kNumFillValues);
}

// used with the note probability, iterance and fill note editing menu
// when adjusting multiple notes, the value displayed is the value of the left most note
Note* InstrumentClipView::getLeftMostNotePressed() {
	// if we're not currently pressing notes and we're in note editor, get remembered note instead
	if (numEditPadPresses == 0 && getCurrentUI() == &soundEditor && soundEditor.inNoteEditor()) {
		return get_remembered_note();
	}
	Note* leftMostNote = nullptr;
	// are we pressing any notes
	if (numEditPadPresses != 0) {
		int32_t leftMostPos = 2147483647;
		for (int32_t i = 0; i < kEditPadPressBufferSize; i++) {
			if (editPadPresses[i].isActive) {
				NoteRow* row = accidentalRows.noteRowForPress(editPadPresses[i]);
				if (row) {
					int32_t index = row->notes.search(editPadPresses[i].intendedPos, GREATER_OR_EQUAL);
					Note* firstNote = row->notes.getElement(index);
					if (firstNote && firstNote->pos < leftMostPos) {
						leftMostPos = firstNote->pos;
						leftMostNote = firstNote;
					}
				}
				// if there's no more pad presses, we're done
				if (numEditPadPresses == 1) {
					break;
				}
			}
		}
	}
	return leftMostNote;
}

// adjusts note probability, iterance, fill for notes
//  - either via offset, providing values -1 or 1 (provide 0 if you don't want to use this parameter)
//  - or via finalValue, providing value 0 or up (provide -1 if you don't want to use this parameter)
void InstrumentClipView::adjustNoteParameterValue(int32_t withOffset, int32_t withFinalValue, int32_t changeType,
                                                  int32_t parameterMinValue, int32_t parameterMaxValue,
                                                  bool allowTogglingBetweenPresetsAndCustom) {
	// check if we're pressing any notes or, if we're in the note editor, have any remembered note presses
	auto edit_targets = get_note_edit_targets();
	int32_t num_edit_targets = 0;
	// count the number of active presses (either physical or remembered)
	for (const auto& target : edit_targets) {
		num_edit_targets += target.isActive;
	}
	// if we don't have any active targets, then return early
	if (!num_edit_targets) {
		return;
	}
	// ensure offset is valid (offset acceleration not permitted here)
	if (withOffset < 0) {
		withOffset = -1;
	}
	else if (withOffset > 0) {
		withOffset = 1;
	}
	int32_t parameterValue = -1;

	bool prevBase = false; // only used by probability parameter for latching states

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	bool inNoteEditor = getCurrentUI() == &soundEditor && (soundEditor.inNoteEditor() || soundEditor.inNoteRowEditor());

	bool hasPopup = display->hasPopupOfType(PopupType::PROBABILITY) || display->hasPopupOfType(PopupType::ITERANCE)
	                || display->hasPopupOfType(PopupType::FILL);

	// If just one press...
	if (num_edit_targets == 1) {
		// Find it
		for (int32_t i = 0; i < edit_targets.size(); i++) {
			if (edit_targets[i].isActive) {
				edit_targets[i].deleteOnDepress = false;

				if (edit_targets[i].isBlurredSquare) {
					goto multiplePresses;
				}

				int32_t originalParameter = 0;
				bool parameterHasBeenEdited = false;

				if (withOffset != 0) {
					if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
						originalParameter = edit_targets[i].intendedProbability;
						parameterValue = originalParameter & 127; // probability param is 8 bits
						prevBase = (originalParameter & 128);
					}
					else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
						originalParameter = edit_targets[i].intendedIterance.toInt();
						parameterValue = originalParameter; // iterance param is 16 bits
						// transform into preset index temporarily, to inc/dec offset
						parameterValue = Iterance::fromInt(parameterValue).toPresetIndex();
					}
					else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
						originalParameter = edit_targets[i].intendedFill;
						parameterValue = originalParameter & 127; // fill param is 8 bits
					}
				}
				else if (withFinalValue >= 0) {
					if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
						originalParameter = edit_targets[i].intendedProbability;
					}
					else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
						originalParameter = edit_targets[i].intendedIterance.toInt();
					}
					else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
						originalParameter = edit_targets[i].intendedFill;
					}
					parameterValue = withFinalValue;
					parameterHasBeenEdited = originalParameter != withFinalValue;
				}

				// If editing, continue edit
				if (hasPopup || inNoteEditor) {
					Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
					if (!action) {
						return;
					}

					// Covers probabily, iterance, and fill (set based on offset)
					if (withOffset != 0) {
						// Incrementing
						if (withOffset == 1) {
							if (parameterValue < parameterMaxValue) {
								if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
									if (prevBase) {
										parameterValue++;
										prevBase = false;
										parameterHasBeenEdited = true;
									}
									else {
										// For percentage-probabilities we set prevBase if there are
										// previous notes with the same probability
										if (parameterValue < parameterMaxValue
										    && getCurrentInstrumentClip()->doesProbabilityExist(
										        edit_targets[i].intendedPos, parameterValue,
										        parameterMaxValue - parameterValue)) {
											prevBase = true;
											parameterHasBeenEdited = true;
										}
										else {
											parameterValue++;
											parameterHasBeenEdited = true;
										}
									}
								}
								else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
									bool isLastPreset = parameterValue == kNumIterancePresets;
									if (!isLastPreset || allowTogglingBetweenPresetsAndCustom) {
										parameterValue++;
										parameterHasBeenEdited = true;
									}
								}
								else {
									parameterValue++;
									parameterHasBeenEdited = true;
								}
							}
							// Wrap around for FILL when at max value
							else if (parameterValue == parameterMaxValue && changeType == CORRESPONDING_NOTES_SET_FILL
							         && !inNoteEditor) {
								parameterValue = parameterMinValue;
								parameterHasBeenEdited = true;
							}
						}
						// Decrementing
						else {
							if (parameterValue > parameterMinValue || prevBase) {
								if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
									if (prevBase) {
										prevBase = false;
										parameterHasBeenEdited = true;
									}
									else {
										parameterValue--;
										// From any other percentage-probability we set prevBase if there are
										// previous notes with the same probability
										prevBase = (parameterValue < parameterMaxValue
										            && getCurrentInstrumentClip()->doesProbabilityExist(
										                edit_targets[i].intendedPos, parameterValue,
										                parameterMaxValue - parameterValue));
										parameterHasBeenEdited = true;
									}
								}
								else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
									bool isCustom = parameterValue == kCustomIterancePreset;
									if (!isCustom || allowTogglingBetweenPresetsAndCustom) {
										parameterValue--;
										parameterHasBeenEdited = true;
									}
								}
								else {
									parameterValue--;
									parameterHasBeenEdited = true;
								}
							}
						}

						if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
							if (prevBase) {
								parameterValue |= 128;
							}
							edit_targets[i].intendedProbability = parameterValue;
						}
						else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
							// transform back from preset to real value (only if not CUSTOM)
							if (parameterHasBeenEdited) {
								parameterValue = Iterance::fromPresetIndex(parameterValue).toInt();
							}
							else {
								// Respect the original iterance (could be a Custom one)
								parameterValue = originalParameter;
							}
							edit_targets[i].intendedIterance = Iterance::fromInt(parameterValue);
						}
						else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
							edit_targets[i].intendedFill = parameterValue;
						}
					}
					// Covers probability, iterance, and fill (set based on final value)
					else if (withFinalValue >= 0) {
						if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
							if (prevBase) {
								parameterValue |= 128;
							}
							edit_targets[i].intendedProbability = parameterValue;
						}
						else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
							edit_targets[i].intendedIterance = Iterance::fromInt(parameterValue);
						}
						else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
							edit_targets[i].intendedFill = parameterValue;
						}
					}

					ModelStackWithNoteRow* modelStackWithNoteRow = get_note_edit_row(modelStack, edit_targets[i]);
					NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();

					noteRow->changeNotesAcrossAllScreens(edit_targets[i].intendedPos, modelStackWithNoteRow, action,
					                                     changeType, parameterValue);

					// if we're in the note editor, refresh grid to show edited note(s)
					if (getCurrentUI() == &soundEditor && soundEditor.inNoteEditor()) {
						// we may have edited multiple notes across multiple rows, so refresh the whole grid
						uiNeedsRendering(this, 0xFFFFFFFF, 0);
					}
				}
				else {
					// In the case the operation didn't change anything, we need to transform Iterance back from preset
					// to real value anyway, for the Popup code at the end of this method
					if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
						parameterValue = Iterance::fromPresetIndex(parameterValue).toInt();
					}
				}
				break;
			}
		}
	}

	// Or if multiple presses...
	else {
multiplePresses:

		int32_t leftMostPos = 2147483647;
		int32_t leftMostIndex = -1;
		// Find the leftmost one. There may be more than one...
		for (int32_t i = 0; i < edit_targets.size(); i++) {
			if (edit_targets[i].isActive) {
				edit_targets[i].deleteOnDepress = false;

				// "blurred square" with multiple notes
				if (edit_targets[i].isBlurredSquare) {
					NoteRow* noteRow = get_note_edit_row(modelStack, edit_targets[i])->getNoteRow();
					int32_t noteI = noteRow->notes.search(edit_targets[i].intendedPos, GREATER_OR_EQUAL);
					Note* note = noteRow->notes.getElement(noteI);
					if (note) {
						// re-get parameters as they might not have been grabbed properly initially
						if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
							edit_targets[i].intendedProbability = note->getProbability();
						}
						else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
							edit_targets[i].intendedIterance = note->getIterance();
						}
						else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
							edit_targets[i].intendedFill = note->getFill();
						}

						if (note->pos < leftMostPos) {
							leftMostPos = note->pos;
							leftMostIndex = i;
						}
					}
				}

				// Or, just 1 note in square
				else {

					if (edit_targets[i].intendedPos < leftMostPos) {
						leftMostPos = edit_targets[i].intendedPos;
						leftMostIndex = i;
					}
				}
			}
		}

		// A blurred square whose notes can't be found sets no index; with no leftmost note there's nothing to base the
		// edit on
		if (leftMostIndex < 0) {
			return;
		}

		int32_t originalParameter = 0;
		bool parameterHasBeenEdited = false;

		// decide the parameter value, based on the existing parameter value of the leftmost note
		if (withOffset != 0) {
			if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
				originalParameter = edit_targets[leftMostIndex].intendedProbability;
				parameterValue = originalParameter & 127; // probability param is 8 bits
				prevBase = (originalParameter & 128);
			}
			else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
				originalParameter = edit_targets[leftMostIndex].intendedIterance.toInt();
				parameterValue = originalParameter; // iterance param is 16 bits
				// transform into preset index temporarily, to inc/dec offset
				parameterValue = Iterance::fromInt(parameterValue).toPresetIndex();
			}
			else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
				originalParameter = edit_targets[leftMostIndex].intendedFill;
				parameterValue = originalParameter & 127; // fill param is 8 bits
			}
		}
		else if (withFinalValue >= 0) {
			if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
				originalParameter = edit_targets[leftMostIndex].intendedProbability;
			}
			else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
				originalParameter = edit_targets[leftMostIndex].intendedIterance.toInt();
			}
			else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
				originalParameter = edit_targets[leftMostIndex].intendedFill;
			}
			parameterValue = withFinalValue;
			parameterHasBeenEdited = originalParameter != withFinalValue;
		}

		// If editing, continue edit
		if (hasPopup || inNoteEditor) {
			Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
			if (!action) {
				return;
			}

			// Covers probabily, iterance, and fill (set based on offset)
			if (withOffset != 0) {
				// Incrementing
				if (withOffset == 1) {
					// increment parameter value
					if (parameterValue < parameterMaxValue) {
						if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
							bool isLastPreset = parameterValue == kNumIterancePresets;
							if (!isLastPreset || allowTogglingBetweenPresetsAndCustom) {
								parameterValue++;
								parameterHasBeenEdited = true;
							}
						}
						else {
							parameterValue++;
							parameterHasBeenEdited = true;
							if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
								// As we are treating multiple notes, we need to reset prevBase and remove the
								// "latching" state for leftMostNote
								prevBase = false;
							}
						}
					}
					// Wrap around for FILL when at max value
					else if (parameterValue == parameterMaxValue && changeType == CORRESPONDING_NOTES_SET_FILL
					         && !inNoteEditor) {
						parameterValue = parameterMinValue;
						parameterHasBeenEdited = true;
					}
				}
				// Decrementing
				else {
					// decrement parameter value
					if (parameterValue > parameterMinValue) {
						if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
							bool isCustom = parameterValue == kCustomIterancePreset;
							if (!isCustom || allowTogglingBetweenPresetsAndCustom) {
								parameterValue--;
								parameterHasBeenEdited = true;
							}
						}
						else {
							parameterValue--;
							parameterHasBeenEdited = true;
							if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
								// As we are treating multiple notes, we need to reset prevBase and remove the
								// "latching" state for leftMostNote
								prevBase = false;
							}
						}
					}
				}
			}

			int32_t parameterValueForMultipleNotes = parameterValue;
			if (withOffset != 0) {
				if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
					if (prevBase) {
						parameterValueForMultipleNotes |= 128;
					}
				}
				else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
					// transform back from preset to real value (only if not CUSTOM)
					if (parameterHasBeenEdited) {
						parameterValue = Iterance::fromPresetIndex(parameterValue).toInt();
					}
					else {
						// Respect the original iterance (could be a Custom one)
						parameterValue = originalParameter;
					}
					parameterValueForMultipleNotes = parameterValue;
				}
			}

			// Set the parameter value of the other presses, and update all parameter values with the actual notes
			for (int32_t i = 0; i < edit_targets.size(); i++) {
				if (edit_targets[i].isActive) {
					if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
						edit_targets[i].intendedProbability = parameterValueForMultipleNotes;
					}
					else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
						edit_targets[i].intendedIterance = Iterance::fromInt(parameterValueForMultipleNotes);
					}
					else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
						edit_targets[i].intendedFill = parameterValueForMultipleNotes;
					}

					ModelStackWithNoteRow* modelStackWithNoteRow = get_note_edit_row(modelStack, edit_targets[i]);
					NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();

					// "blurred square" with multiple notes
					if (edit_targets[i].isBlurredSquare) {

						int32_t noteI = noteRow->notes.search(edit_targets[i].intendedPos, GREATER_OR_EQUAL);
						Note* note = noteRow->notes.getElement(noteI);
						while (note && note->pos - edit_targets[i].intendedPos < edit_targets[i].intendedLength) {
							int32_t changeValue = parameterValueForMultipleNotes;
							if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
								// And if not one of the leftmost notes, make it a prev-base one - if we're doing actual
								// percentage probabilities
								if (parameterValue < parameterMaxValue && note->pos != leftMostPos) {
									edit_targets[i].intendedProbability |= 128;
									changeValue = edit_targets[i].intendedProbability;
								}
							}
							noteRow->changeNotesAcrossAllScreens(note->pos, modelStackWithNoteRow, action, changeType,
							                                     changeValue);

							noteI++;
							note = noteRow->notes.getElement(noteI);
						}
					}
					// Or, just 1 note in square
					else {
						int32_t changeValue = parameterValueForMultipleNotes;
						if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
							// And if not one of the leftmost notes, make it a prev-base one - if we're doing actual
							// percentage probabilities
							if (parameterValue < parameterMaxValue && edit_targets[i].intendedPos != leftMostPos) {
								edit_targets[i].intendedProbability |= 128;
								changeValue = edit_targets[i].intendedProbability;
							}
						}
						noteRow->changeNotesAcrossAllScreens(edit_targets[i].intendedPos, modelStackWithNoteRow, action,
						                                     changeType, changeValue);
					}
				}
			}
		}
		else {
			// In the case the operation didn't change anything, we need to transform Iterance back from preset to real
			// value anyway, for the Popup code at the end of this method
			if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
				parameterValue = Iterance::fromPresetIndex(parameterValue).toInt();
			}
		}
	}

	if (!inNoteEditor && parameterValue != -1) {
		if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
			displayProbability(parameterValue, prevBase);
		}
		else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
			displayIterance(Iterance::fromInt(parameterValue));
		}
		else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
			displayFill(parameterValue);
		}
	}
}

// GCC is fine with 29 or 5 for the size, but does not like that it could be either
#pragma GCC push
#pragma GCC diagnostic ignored "-Wstack-usage="

void InstrumentClipView::displayProbability(uint8_t probability, bool prevBase) {
	char buffer[(display->haveOLED()) ? 29 : 5];

	// if it's a latching probability, remove latching from value
	if (probability > kNumProbabilityValues) {
		probability &= 127;
	}

	if (display->haveOLED()) {
		sprintf(buffer, "Probability %d%%", probability * 5);
		if (prevBase) {
			strcat(buffer, " latching");
		}
		display->popupText(buffer, PopupType::PROBABILITY);
	}
	else {
		intToString(probability * 5, buffer);
		display->displayPopup(buffer, 0, true, prevBase ? 3 : 255, 1, PopupType::PROBABILITY);
	}
}

void InstrumentClipView::displayIterance(Iterance iterance) {
	// 7-segment: room for the longest label, "CUSTOM", plus the terminator
	char buffer[(display->haveOLED()) ? 29 : 8];
	iterance.format_display_value(
	    buffer, sizeof(buffer),
	    {.step_format = display->haveOLED() ? "%d of %d" : "%dof%d",
	     .prefix = display->haveOLED() ? "Iterance: " : "",
	     .label_type = display->haveOLED() ? Iterance::DisplayLabelType::LONG : Iterance::DisplayLabelType::SHORT});

	if (display->haveOLED()) {
		display->popupText(buffer, PopupType::ITERANCE);
	}
	else {
		display->displayPopup(buffer, 0, true, 255, 1, PopupType::ITERANCE);
	}
}

void InstrumentClipView::displayFill(uint8_t mode) {
	auto buffer_length = display->haveOLED() ? 29 : 5;
	char buffer[buffer_length];

	// strncpy doesn't terminate a truncated string ("NOT FILL" on 7-segment), so terminate it ourselves
	strncpy(buffer, getFillString(mode), buffer_length - 1);
	buffer[buffer_length - 1] = '\0';

	if (display->haveOLED()) {
		display->popupText(buffer, PopupType::FILL);
	}
	else {
		display->displayPopup(buffer, 0, true, 255, 1, PopupType::FILL);
	}
}

const char* InstrumentClipView::getFillString(uint8_t fill) {
	// FILL mode
	if (fill == FILL) {
		return "FILL";
	}

	// NO-FILL mode
	if (fill == NOT_FILL) {
		return "NOT FILL";
	}

	// OFF
	return "OFF";
}

#pragma gcc pop

// A released selection can carry a note over an occupied row just like a held pad.
// Only these floating entries own cached expression nodes between encoder turns.
void InstrumentClipView::clearRememberedNotes() {
	for (int32_t i = 0; i < remembered_note_count; ++i) {
		if (remembered_note_floating[i]) {
			for (auto& nodes : remembered_notes[i].stolenMPE) {
				if (nodes.num) {
					delugeDealloc(nodes.nodes);
				}
				nodes = {};
			}
		}
		remembered_note_floating[i] = false;
	}
	remembered_note_count = 0;
}

bool InstrumentClipView::hasFloatingNoteSelection() const {
	return std::any_of(remembered_note_floating, remembered_note_floating + remembered_note_count,
	                   [](bool floating) { return floating; });
}

/// used with note editor to get remembered notes
Note* InstrumentClipView::get_remembered_note(int32_t selection_index) {
	// if we're not looking for a specific remembered note
	// return the left most remembered one
	if (selection_index < 0) {
		Note* leftmost_note = nullptr;
		// iterate through all remembered notes
		for (int32_t index = 0; index < remembered_note_count; ++index) {
			Note* note = get_remembered_note(index);
			// is this note left of the previous note found?
			if (note && (!leftmost_note || note->pos < leftmost_note->pos)) {
				// note is further left, store it
				leftmost_note = note;
			}
		}
		// return leftmost remembered note found
		return leftmost_note;
	}

	// if we're trying to get a note at an index which is greater than number of notes remembered
	// return nullptr (no remembered note found)
	if (selection_index >= remembered_note_count || remembered_note_floating[selection_index]) {
		return nullptr;
	}

	// if we're here we're trying to get a specific remembered square
	// get the remembered square and its corresponding note row id
	auto& remembered_note = remembered_notes[selection_index];
	int32_t remembered_note_row_id = remembered_note_row_ids[selection_index];

	auto* clip = getCurrentInstrumentClip();
	NoteRow* row = nullptr;
	// get note row for the remembered note
	if (clip->output->type == OutputType::KIT) {
		// make sure that the remembered note row id is valid
		if (remembered_note_row_id >= 0 && remembered_note_row_id < clip->noteRows.getNumElements()) {
			row = clip->noteRows.getElement(remembered_note_row_id);
		}
	}
	else {
		row = clip->getNoteRowForYNote(remembered_note_row_id);
	}

	// if we don't have a valid note row, return nullptr
	if (!row) {
		return nullptr;
	}

	// check if any note still exists starting from the remembered squares position
	int32_t index = row->notes.search(remembered_note.intendedPos, GREATER_OR_EQUAL);
	Note* note = row->notes.getElement(index);
	// no note found, return nullptr
	if (!note) {
		return nullptr;
	}

	// ok we found a note either at the started of the remembered note square or somewhere ahead
	// now we want to check if the note we found falls within the square we pressed

	// if it's a blurred square, it means there could be one or more notes within the square pressed
	// check if this note falls within the remembered note square's length
	if (remembered_note.isBlurredSquare) {
		// if note we found doesn't fall within the remembered square, return nullptr
		// it means the note is passed the remembered notes square
		return note->pos - remembered_note.intendedPos < remembered_note.intendedLength ? note : nullptr;
	}
	// if it's not a blurred square, it means there's a single note
	// so check that the note we found is that note (e.g. position is the same)
	return note->pos == remembered_note.intendedPos ? note : nullptr;
}

/// used with
std::span<EditPadPress> InstrumentClipView::get_note_edit_targets() {
	// if no note pads are currently being pressed and we're in the note editor, return the remembered note edit targets
	if (!numEditPadPresses && getCurrentUI() == &soundEditor && soundEditor.inNoteEditor()) {
		// iterate through all the remember note pad presses
		for (int32_t selection_index = 0; selection_index < remembered_note_count; ++selection_index) {
			auto& remembered_note = remembered_notes[selection_index];
			int32_t remembered_note_row_id = remembered_note_row_ids[selection_index];
			// try to find a note within the remembered note pad square
			Note* note = get_remembered_note(selection_index);
			// if we didn't find a note, mark the remembered ntoe pad square is inactive
			remembered_note.isActive = note != nullptr;
			// if we didn't find a note, continue
			if (!note) {
				continue;
			}
			// ok we found a left most note within the remembered note square
			// now store parameter info about that note

			// for velocity, if there's just one note, get that notes velocity,
			// but if there's more than one note with a square, calculate the average
			remembered_note.intendedVelocity = note->getVelocity();
			if (remembered_note.isBlurredSquare) {
				NoteRow* row = getCurrentInstrumentClip()->getNoteRowFromId(remembered_note_row_id);
				int32_t index = row->notes.search(remembered_note.intendedPos, GREATER_OR_EQUAL);
				uint32_t velocity_sum = 0;
				uint32_t note_count = 0;
				while (note && note->pos - remembered_note.intendedPos < remembered_note.intendedLength) {
					velocity_sum += note->getVelocity();
					++note_count;
					note = row->notes.getElement(++index);
				}
				// calculate average velocity
				remembered_note.intendedVelocity = velocity_sum / note_count;
				// restore left most remembered note
				note = get_remembered_note(selection_index);
			}
			// for other note parameters we just store the left most notes parameters
			remembered_note.intendedProbability = note->getProbability();
			remembered_note.intendedIterance = note->getIterance();
			remembered_note.intendedFill = note->getFill();
		}
		// return the remembered note pad press info
		return {remembered_notes, static_cast<size_t>(remembered_note_count)};
	}
	// if we're actively pressing note pads, return edit pad presses so we can edit notes corresponding with those
	// presses
	return editPadPresses;
}

ModelStackWithNoteRow* InstrumentClipView::get_note_edit_row(ModelStackWithTimelineCounter* model_stack,
                                                             const EditPadPress& target) {
	// if we have remembered any note presses, get the note row corresponding to that press
	// that note row may be off screen now so we need to use the note row index
	for (int32_t index = 0; index < remembered_note_count; ++index) {
		if (&target == &remembered_notes[index]) {
			int32_t remembered_note_row_id = remembered_note_row_ids[index];
			return model_stack->addNoteRow(remembered_note_row_id,
			                               getCurrentInstrumentClip()->getNoteRowFromId(remembered_note_row_id));
		}
	}
	// no remembered note presses, so we're getting a note row corresponding with an active press
	// so that note row will be on screen, get it
	return accidentalRows.noteRowForPress(target, model_stack);
}

bool InstrumentClipView::enterNoteEditor() {
	// check if you're holding one or more notes and we have a valid left-most note pressed
	if (numEditPadPresses > 0 && getLeftMostNotePressed()) {
		dontDeleteNotesOnDepress();
		display->setNextTransitionDirection(1);
		InstrumentClip* clip = getCurrentInstrumentClip();
		if (soundEditor.setup(clip, &noteEditorRootMenu)) {
			// if you're entering the note editor, you're currently holding one or more notes
			// so there are no note pad selections to "remember" yet
			clearRememberedNotes();
			// if it's a kit with affect entire enabled, toggle it off when entering note editor
			if (clip->output->type == OutputType::KIT) {
				if (clip->affectEntire) {
					clip->affectEntire = false;
					view.setActiveModControllableTimelineCounter(clip);
				}
			}
			openUI(&soundEditor);
			stopSelectedNotePulsing();
			// refresh grid to potentially highlight already edited notes
			uiNeedsRendering(this, 0xFFFFFFFF, 0);
			return true;
		}
	}
	else {
		display->displayPopup("Select Note");
	}
	return false;
}

void InstrumentClipView::exitNoteEditor() {
	deluge::gui::noteClipboard.cancelPreview();
	// if you're exiting the note editor, clear all remembered note edit targets
	clearRememberedNotes();
	// also end all edit pad presses to avoid any stuck notes
	endAllEditPadPresses();
	// stop selected note pulsing timer
	stopSelectedNotePulsing();
	// refresh grid to potentially unhighlight edited notes
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
}

void InstrumentClipView::handleNoteEditorEditPadAction(int32_t x, int32_t y, int32_t on) {
	// A lock value being edited in the menu belongs to the notes selected now: write it before the selection changes
	if (soundEditor.getCurrentMenuItem() == &noteParamLockValueMenu) {
		noteParamLockValueMenu.commit();
	}
	if (deluge::gui::noteClipboard.shortcutPadAction(x, y, on)) {
		return;
	}

	char model_stack_memory[MODEL_STACK_MAX_SIZE];
	auto* model_stack = currentSong->setupModelStackWithCurrentClip(model_stack_memory);
	// The pad may be holding an accidental hidden behind this row
	ModelStackWithNoteRow* row_stack = nullptr;
	for (const auto& press : editPadPresses) {
		if (press.isActive && press.xDisplay == x && press.yDisplay == y) {
			row_stack = accidentalRows.noteRowForPress(press, model_stack);
			break;
		}
	}
	if (!row_stack) {
		row_stack = AccidentalRows::noteRowForPad(x, y, model_stack);
	}
	NoteRow* row = row_stack->getNoteRowAllowNull();
	// On a Paste item, the grid chooses where the clipboard goes; on every other item it selects notes.
	if (on && deluge::gui::noteClipboard.pastePadAction(x, y)) {
		return;
	}
	// when pressing down, check if we're pressing on a valid note pad square
	if (on) {
		// did we press in a valid note row?
		if (!row) {
			// there can't be any notes if there's no note row, so return
			return;
		}
		// ok there's a note row, so there's notes somewhere
		// check if we're pressing on a square that has notes in it
		SquareInfo square;
		row->getSquareInfo(x, row_stack->getLoopLength(), square);
		if (!square.numNotes) {
			// we pressed on a square which as no notes, so no selection return
			return;
		}
		// ok we're pressing on a valid note square
		// if we previously selected that square and it is pulsing,
		// stop pulsing while holding down on that square
		stopSelectedNotePulsing();
	}
	// on release, we want to release previous presses but remember them so we can continue editing
	else if (row) {
		// find the presses we are releasing
		for (const auto& press : editPadPresses) {
			// does this press we found corresponding to the pad we are letting go of?
			if (press.isActive && press.xDisplay == x && press.yDisplay == y) {
				// we found the edit pad press we're releasing
				// now find the note's within that square
				int32_t index = row->notes.search(press.intendedPos, GREATER_OR_EQUAL);
				Note* note = row->notes.getElement(index);
				int32_t selection_index = 0;
				// find an existing or unused slot to save this released note pad info into
				while (selection_index < remembered_note_count) {
					const auto& target = remembered_notes[selection_index];
					if (remembered_note_row_ids[selection_index] == row_stack->noteRowId
					    && target.intendedPos == press.intendedPos && target.intendedLength == press.intendedLength
					    && target.isBlurredSquare == press.isBlurredSquare) {
						break;
					}
					++selection_index;
				}
				// if we have a note and we haven't maxed out the number of remembered notes
				// then we'll store info about the note pad we're releasing
				if (note && press.deleteOnScroll && selection_index < kEditPadPressBufferSize) {
					auto& remembered_note = remembered_notes[selection_index];
					remembered_note = {};
					remembered_note.isActive = true;
					remembered_note.intendedPos = press.intendedPos;
					remembered_note.nudgeBasePos = getPosFromSquare(press.xDisplay);
					remembered_note.intendedLength = press.intendedLength;
					remembered_note.isBlurredSquare = press.isBlurredSquare;
					remembered_note_row_ids[selection_index] = row_stack->noteRowId;
					remembered_note_count = std::max(remembered_note_count, selection_index + 1);
					note_pulse_progress = 1;
					note_pulse_increasing = true;
				}
				// exit out of the edit pad press search
				// we either stored the remembered note info or we didn't
				break;
			}
		}
	}
	// remember if this is a new note pad selection press
	bool starting_selection = on && !numEditPadPresses;
	// forward edit pad press to instrument clip view
	editPadAction(on, y, x, currentSong->xZoom[NAVIGATION_CLIP]);
	// if we just selected a note, initialize the remember note count
	// because we'll want to refresh it entirely when we let go of current selection
	if (starting_selection && numEditPadPresses) {
		clearRememberedNotes();
	}
	// because we're forwarding note presses to instrument clip view
	// we want to make sure notes don't get deleted
	// the note editor is used for quickly selecting notes and not for deleting them
	dontDeleteNotesOnDepress();
	// after updating note selection, we want to update the parameter values shown in the menu
	soundEditor.getCurrentMenuItem()->readValueAgain();
	// refresh grid in case selection has changed
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	pulseSelectedNote();
}

// before scrolling, we need to reset the note selection
// if we're in a submenu or horizontal menu, we'll need to go up a level
void InstrumentClipView::deselectNoteAndGoUpOneLevel() {
	exitNoteEditor();
	if (soundEditor.getCurrentMenuItem() != &noteEditorRootMenu) {
		soundEditor.goUpOneLevel();
	}
}

ActionResult InstrumentClipView::handleNoteEditorVerticalEncoderAction(int32_t offset, bool inCardRoutine) {
	return verticalEncoderAction(offset, inCardRoutine);
}

ActionResult InstrumentClipView::handleNoteEditorHorizontalEncoderAction(int32_t offset) {
	return horizontalEncoderAction(offset);
}

ActionResult InstrumentClipView::handleNoteEditorButtonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	using namespace deluge::hid::button;

	if (b == LEARN) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		deluge::gui::noteClipboard.learnButton(on);
		return ActionResult::DEALT_WITH;
	}
	// Shift + Cross Screen arms gentle pad paste, without changing the menu page.
	if (b == CROSS_SCREEN_EDIT && Buttons::isShiftButtonPressed()) {
		Buttons::considerCrossScreenReleaseForCrossScreenMode = false;
		return ActionResult::DEALT_WITH;
	}

	// Route horizontal-menu item selection to the menu.
	if (util::one_of<hid::Button>(b, {SYNTH, KIT, MIDI, CV})) {
		ActionResult result = soundEditor.getCurrentMenuItem()->buttonAction(b, on, inCardRoutine);
		deluge::gui::noteClipboard.syncPasteItem();
		return result;
	}
	// Route page navigation to the menu without toggling clip scale or wrap edit.
	if (b == CROSS_SCREEN_EDIT || b == SCALE_MODE) {
		soundEditor.getCurrentMenuItem()->buttonAction(b, on, inCardRoutine);
		deluge::gui::noteClipboard.syncPasteItem();
		return ActionResult::DEALT_WITH;
	}

	// to allow you to zoom in / out
	// to allow you to toggle fill
	if (b == X_ENC || b == SYNC_SCALING) {
		return buttonAction(b, on, inCardRoutine);
	}
	// to allow you to toggle playback on / off
	// to allow you to toggle shift on / off
	// to allow you to toggle mod encoders on / off
	if (b == PLAY || b == SHIFT || b == MOD_ENCODER_0 || b == MOD_ENCODER_1) {
		return ActionResult::NOT_DEALT_WITH;
	}

	return ActionResult::DEALT_WITH;
}

// if you've selected a single note row and pressed the select encoder, you can enter the note row editor menu
bool InstrumentClipView::enterNoteRowEditor() {
	if (getNumNoteRowsAuditioning() == 1) {
		InstrumentClip* clip = getCurrentInstrumentClip();

		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
		    currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		ModelStackWithNoteRow* modelStackWithNoteRow =
		    clip->getNoteRowOnScreen(lastAuditionedYDisplay,
		                             modelStackWithTimelineCounter); // don't create

		// if note row does not exist and we're not in a kit, create it
		if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
			if (clip->output->type != OutputType::KIT) {
				modelStackWithNoteRow = createNoteRowForYDisplay(modelStackWithTimelineCounter, lastAuditionedYDisplay);
			}
		}

		// does note row exist?
		if (modelStackWithNoteRow->getNoteRowAllowNull()) {
			display->setNextTransitionDirection(1);
			InstrumentClip* clip = getCurrentInstrumentClip();
			if (soundEditor.setup(clip, &noteRowEditorRootMenu)) {
				// if it's a kit with affect entire enabled, toggle it off when entering note row editor
				if (clip->output->type == OutputType::KIT) {
					if (clip->affectEntire) {
						clip->affectEntire = false;
						view.setActiveModControllableTimelineCounter(clip);
					}
				}
				openUI(&soundEditor);
				// if we weren't auditioning silently when we entered note row editor
				// let's cancel the previous audition and re-audition silently
				// this prevents any re-auditioning from happening
				if (!auditioningSilently) {
					auditionPadAction(0, lastAuditionedYDisplay, true);
					auditionPadAction(1, lastAuditionedYDisplay, true);
				}
				blinkSelectedNoteRow();
				return true;
			}
		}
		else {
			display->displayPopup("Select valid row");
		}
	}
	else {
		display->displayPopup("Please select only one row");
	}

	return false;
}

void InstrumentClipView::exitNoteRowEditor() {
	if (isUIModeActive(UI_MODE_AUDITIONING)) {
		auditionPadAction(0, lastAuditionedYDisplay, true);
	}
	resetSelectedNoteRowBlinking();
}

bool InstrumentClipView::handleNoteRowEditorPadAction(int32_t x, int32_t y, int32_t on) {
	// main pad action
	if (x < kDisplayWidth) {
		return handleNoteRowEditorMainPadAction(x, y, on);
	}
	// sidebar pad action
	else {
		if (on) {
			if (x == kDisplayWidth) {
				mutePadPress(y);
			}
			else {
				handleNoteRowEditorAuditionPadAction(y);
			}
		}
	}
	return true;
}

// handles editing notes on the grid
bool InstrumentClipView::handleNoteRowEditorMainPadAction(int32_t x, int32_t y, int32_t on) {
	bool wasntHoldingNote = !isUIModeActive(UI_MODE_NOTES_PRESSED);

	editPadAction(on, y, x, currentSong->xZoom[NAVIGATION_CLIP]);

	bool nowHoldingNote = isUIModeActive(UI_MODE_NOTES_PRESSED);

	// toggle note menu if you weren't holding note and now you are
	// or if you were holding note and now you aren't
	bool toggleMenu = (wasntHoldingNote && nowHoldingNote) || (!wasntHoldingNote && !nowHoldingNote);

	// if we selected a note / created a note
	// update the row selection
	// so that menu can be potentially refreshed
	int32_t selected_y = kNoSelection;
	int32_t preferred_y = on ? y : lastAuditionedYDisplay;
	for (const auto& press : editPadPresses) {
		if (press.isActive) {
			if (selected_y == kNoSelection || press.yDisplay == preferred_y) {
				selected_y = press.yDisplay;
			}
		}
	}
	if (selected_y != kNoSelection) {
		handleNoteRowEditorAuditionPadAction(selected_y);
	}

	if (toggleMenu) {
		// toggle showing note editor param menu while holding / release note pad
		soundEditor.toggleNoteEditorParamMenu(on);
	}
	else {
		// if you were holding a note and are still holding a note
		// it means you were holding more than one note and released one
		// so refresh parameter menu so it reflects the note remaining
		soundEditor.getCurrentMenuItem()->readValueAgain();
	}

	return true;
}

void InstrumentClipView::handleNoteRowEditorAuditionPadAction(int32_t y) {
	// did you press a different pad?
	// if no, ignore press
	if (!isUIModeActive(UI_MODE_AUDITIONING) || y != lastAuditionedYDisplay) {
		InstrumentClip* clip = getCurrentInstrumentClip();

		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
		    currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		ModelStackWithNoteRow* modelStackWithNoteRow =
		    clip->getNoteRowOnScreen(y,
		                             modelStackWithTimelineCounter); // don't create

		// if note row does not exist and we're not in a kit, create it
		if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
			if (clip->output->type != OutputType::KIT) {
				modelStackWithNoteRow = createNoteRowForYDisplay(modelStackWithTimelineCounter, y);
			}
		}

		// does note row exist?
		if (modelStackWithNoteRow->getNoteRowAllowNull()) {
			// update note row selection and refresh menu
			// but first, release previous press and make new press
			exitNoteRowEditor();

			// now make new press for new note row selection
			auditionPadAction(1, y, true);

			// update menu selection
			soundEditor.getCurrentMenuItem()->readValueAgain();
			blinkSelectedNoteRow();
		}
	}
}

ActionResult InstrumentClipView::handleNoteRowEditorVerticalEncoderAction(int32_t offset, bool inCardRoutine) {
	bool isHoldingVerticalEncoder = Buttons::isButtonPressed(deluge::hid::button::Y_ENC);
	bool isInHorizontalMenu = display->haveOLED() && runtimeFeatureSettings.get(HorizontalMenus) == On;

	// if you haven't selected a row and you are holding down vertical encoder
	// ignore this action because it makes it too easy to transpose by mistake
	if (!isUIModeActive(UI_MODE_AUDITIONING) && isHoldingVerticalEncoder) {
		return ActionResult::DEALT_WITH;
	}

	if (!isHoldingVerticalEncoder) {
		shouldIgnoreVerticalScrollKnobActionIfNotAlsoPressedForThisNotePress = false;
		actionLogger.closeAction(ActionType::EUCLIDEAN_NUM_EVENTS_EDIT);
		actionLogger.closeAction(ActionType::NOTEROW_ROTATE);
	}

	ActionResult result = verticalEncoderAction(offset, inCardRoutine);

	// if you're not pressing vertical encoder, then you did some vertical scrolling
	// if you're in a parameter menu or in the horizontal note row editor menu, update value displayed
	if (!isHoldingVerticalEncoder) {
		MenuItem* currentMenuItem = soundEditor.getCurrentMenuItem();
		if (isInHorizontalMenu || currentMenuItem != &noteRowEditorRootMenu) {
			currentMenuItem->readValueAgain();
		}
	}
	return result;
}

ActionResult InstrumentClipView::handleNoteRowEditorHorizontalEncoderAction(int32_t offset) {
	if (!isUIModeActive(UI_MODE_AUDITIONING)) {
		return ActionResult::DEALT_WITH;
	}

	if (sdRoutineLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE; // Just be safe - maybe not necessary
	}

	if (Buttons::isButtonPressed(deluge::hid::button::X_ENC)) {
		// nudge notes
		if (isUIModeActive(UI_MODE_NOTES_PRESSED)) {
			nudgeNotes(offset);
			return ActionResult::DEALT_WITH;
		}
		// rotate row
		else if (!matrixDriver.isPadPressed(kDisplayWidth + 1, lastAuditionedYDisplay)) {
			rotateNoteRowHorizontally(offset);
			return ActionResult::DEALT_WITH;
		}
	}
	else {
		// adjust velocity
		if (isUIModeActive(UI_MODE_NOTES_PRESSED)) {
			adjustVelocity(offset);
			return ActionResult::DEALT_WITH;
		}
		// edit note row length
		else if (matrixDriver.isPadPressed(kDisplayWidth + 1, lastAuditionedYDisplay)) {
			editNoteRowLength(offset);
			return ActionResult::DEALT_WITH;
		}
	}

	// horizontal scroll / zoom
	return ClipView::horizontalEncoderAction(offset);
}

ActionResult InstrumentClipView::handleNoteRowEditorButtonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	using namespace deluge::hid::button;

	// to allow you to switch between items in horizontal menu
	if (util::one_of<hid::Button>(b, {SYNTH, KIT, MIDI, CV})) {
		return soundEditor.getCurrentMenuItem()->buttonAction(b, on, inCardRoutine);
	}

	// to allow you to zoom in / out
	// to allow you to toggle fill
	if (b == X_ENC || b == SYNC_SCALING) {
		return buttonAction(b, on, inCardRoutine);
	}
	// to allow you to toggle affect entire on / off in kits
	if (on && b == AFFECT_ENTIRE) {
		InstrumentClip* clip = getCurrentInstrumentClip();
		if (clip->output->type == OutputType::KIT) {
			clip->affectEntire = !clip->affectEntire;
			view.setActiveModControllableTimelineCounter(clip);
		}
	}
	// to allow you to toggle playback on / off
	// to allow you to toggle shift on / off
	// to allow you to toggle mod encoders on / off
	else if (b == PLAY || b == SHIFT || b == MOD_ENCODER_0 || b == MOD_ENCODER_1) {
		return ActionResult::NOT_DEALT_WITH;
	}

	return ActionResult::DEALT_WITH;
}

int32_t InstrumentClipView::setNoteRowProbabilityWithOffset(int32_t offset) {
	return setNoteRowParameterValue(offset, -1, CORRESPONDING_NOTES_SET_PROBABILITY, 1, kNumProbabilityValues);
}

int32_t InstrumentClipView::setNoteRowIteranceWithOffset(int32_t offset, bool allowTogglingBetweenPresetsAndCustom) {
	return setNoteRowParameterValue(offset, -1, CORRESPONDING_NOTES_SET_ITERANCE, 0, kNumIterancePresets + 1,
	                                allowTogglingBetweenPresetsAndCustom);
}

int32_t InstrumentClipView::setNoteRowIteranceWithFinalValue(Iterance finalValue) {
	return setNoteRowParameterValue(0, finalValue.toInt(), CORRESPONDING_NOTES_SET_ITERANCE, 0,
	                                kNumIterancePresets + 1);
}

int32_t InstrumentClipView::setNoteRowFillWithOffset(int32_t offset) {
	return setNoteRowParameterValue(offset, -1, CORRESPONDING_NOTES_SET_FILL, FillMode::OFF, FillMode::FILL);
}

// adjusts note probability, iterance, fill for note rows
//  - either via offset, providing values -1 or 1 (provide 0 if you don't want to use this parameter)
//  - or via finalValue, providing value 0 or up (provide -1 if you don't want to use this parameter)
int32_t InstrumentClipView::setNoteRowParameterValue(int32_t withOffset, int32_t withFinalValue, int32_t changeType,
                                                     int32_t parameterMinValue, int32_t parameterMaxValue,
                                                     bool allowTogglingBetweenPresetsAndCustom) {
	// ensure offset is valid (offset acceleration not permitted here)
	if (withOffset < 0) {
		withOffset = -1;
	}
	else if (withOffset > 0) {
		withOffset = 1;
	}
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	ModelStackWithNoteRow* modelStackWithNoteRow = getOrCreateNoteRowForYDisplay(modelStack, lastAuditionedYDisplay);

	NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();

	// If we're in Kit mode, the NoteRow will exist, or else we wouldn't be auditioning it. But if in other mode, we
	// need to do this
	if (!noteRow) {
		return -1; // Get out if NoteRow doesn't exist and can't be created
	}

	bool hasPopup = display->hasPopupOfType(PopupType::PROBABILITY) || display->hasPopupOfType(PopupType::ITERANCE)
	                || display->hasPopupOfType(PopupType::FILL);

	uint16_t original_parameter{0};
	bool parameter_has_been_edited = false;
	int32_t parameter_value{0};

	if (withOffset != 0) {
		if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
			original_parameter = noteRow->probabilityValue;
			parameter_value = original_parameter & 127; // probability param is 8 bits
		}
		else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
			original_parameter = noteRow->iteranceValue.toInt();
			parameter_value = original_parameter; // iterance param is 16 bits
			// transform into preset index temporarily, to inc/dec offset
			parameter_value = Iterance::fromInt(parameter_value).toPresetIndex();
		}
		else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
			original_parameter = noteRow->fillValue;
			parameter_value = original_parameter & 127; // fill param is 8 bits
		}
	}
	else if (withFinalValue >= 0) {
		if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
			original_parameter = noteRow->probabilityValue;
		}
		else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
			original_parameter = noteRow->iteranceValue.toInt();
		}
		else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
			original_parameter = noteRow->fillValue;
		}
		parameter_value = withFinalValue;
		parameter_has_been_edited = original_parameter != withFinalValue;
	}

	bool inNoteRowEditor = getCurrentUI() == &soundEditor && soundEditor.inNoteRowEditor();

	// If editing, continue edit
	if (hasPopup || inNoteRowEditor) {
		ActionAddition actionAddition =
		    inNoteRowEditor ? ActionAddition::ALLOWED : ActionAddition::ALLOWED_ONLY_IF_NO_TIME_PASSED;
		Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, actionAddition);
		if (!action) {
			return -1;
		}

		action->recordNoteArrayChangeIfNotAlreadySnapshotted((InstrumentClip*)modelStack->getTimelineCounter(),
		                                                     modelStackWithNoteRow->noteRowId, &noteRow->notes,
		                                                     false); // Snapshot for undoability. Don't steal data.

		// Covers probabily, iterance, and fill (set based on offset)
		if (withOffset != 0) {
			// Incrementing
			if (withOffset == 1) {
				if (parameter_value < parameterMaxValue) {
					if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
						bool isLastPreset = parameter_value == kNumIterancePresets;
						if (!isLastPreset || allowTogglingBetweenPresetsAndCustom) {
							parameter_value++;
							parameter_has_been_edited = true;
						}
					}
					else {
						parameter_value++;
						parameter_has_been_edited = true;
					}
				}
				// Wrap around for FILL when at max value
				else if (parameter_value == parameterMaxValue && changeType == CORRESPONDING_NOTES_SET_FILL
				         && !inNoteRowEditor) {
					parameter_value = parameterMinValue;
					parameter_has_been_edited = true;
				}
			}
			// Decrementing
			else {
				if (parameter_value > parameterMinValue) {
					if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
						bool isCustom = parameter_value == kCustomIterancePreset;
						if (!isCustom || allowTogglingBetweenPresetsAndCustom) {
							parameter_value--;
							parameter_has_been_edited = true;
						}
					}
					else {
						parameter_value--;
						parameter_has_been_edited = true;
					}
				}
			}
			if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
				noteRow->probabilityValue = parameter_value;
			}
			else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
				// transform back from preset to real value (only if not CUSTOM)
				if (parameter_has_been_edited) {
					parameter_value = Iterance::fromPresetIndex(parameter_value).toInt();
				}
				else {
					// Respect the original iterance (could be a Custom one)
					parameter_value = original_parameter;
				}
				noteRow->iteranceValue = Iterance::fromInt(parameter_value);
			}
			else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
				noteRow->fillValue = parameter_value;
			}
		}
		// Covers probability, iterance, and fill (set based on final value)
		else if (withFinalValue >= 0) {
			if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
				noteRow->probabilityValue = parameter_value;
			}
			else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
				noteRow->iteranceValue = Iterance::fromInt(parameter_value);
			}
			else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
				noteRow->fillValue = parameter_value;
			}
		}

		uint32_t numNotes = noteRow->notes.getNumElements();
		for (int i = 0; i < numNotes; i++) {
			Note* note = noteRow->notes.getElement(i);
			if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
				note->setProbability(parameter_value);
			}
			else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
				note->setIterance(Iterance::fromInt(parameter_value));
			}
			else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
				note->setFill(parameter_value);
			}
		}
	}
	else {
		// In the case the operation didn't change anything, we need to transform Iterance back from preset
		// to real value anyway, for the Popup code at the end of this method
		if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
			parameter_value = Iterance::fromPresetIndex(parameter_value).toInt();
		}
	}

	if (!inNoteRowEditor) {
		if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
			displayProbability(parameter_value, false);
		}
		else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
			displayIterance(Iterance::fromInt(parameter_value));
		}
		else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
			displayFill(parameter_value);
		}
	}

	return parameter_value;
}

void InstrumentClipView::mutePadPress(uint8_t yDisplay) {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	// We do not want to change the selected Drum if stutter is happening, because the user needs to keep
	// controlling, and eventually stop stuttering on, their current selected Drum
	bool wasStuttering = isUIModeActive(UI_MODE_STUTTERING);

	// We do not want to change the selected drum if we're in the automation view note editor
	// because the selected drum for note editing is the last auditioned note row and we don't want
	// these two to get out of sync.
	// Same if you're in the note row editor menu
	bool inNoteEditor = (getRootUI() == &automationView && automationView.inNoteEditor())
	                    || (getCurrentUI() == &soundEditor && soundEditor.inNoteRowEditor());

	// Try getting existing NoteRow.
	ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(yDisplay, modelStack);

	// If no existing NoteRow...
	if (!modelStackWithNoteRow->getNoteRowAllowNull()) {

		// For Kits, get out.
		if (clip->output->type == OutputType::KIT) {
fail:
			if (!wasStuttering && !inNoteEditor) {
				setSelectedDrum(nullptr);
			}
			return;
		}

		// Create new NoteRow.
		modelStackWithNoteRow = createNoteRowForYDisplay(modelStack, yDisplay);
		if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
			return;
		}
	}

	NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();

	clip->toggleNoteRowMute(modelStackWithNoteRow);

	if (!wasStuttering && !inNoteEditor && clip->output->type == OutputType::KIT) {
		setSelectedDrum(noteRow->drum);
	}

	// getRootUI() in case called from automation view
	uiNeedsRendering(getRootUI(), 0, 1 << yDisplay);
}

NoteRow* InstrumentClipView::getOrCreateEmptyNoteRowForKit(ModelStackWithTimelineCounter* modelStack, int32_t yDisplay,
                                                           int32_t* getIndex) {
	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	// We check for existing no-sound rows at the y first. Even if we try not to create any, existing
	// songs may have them!
	NoteRow* row = clip->getNoteRowOnScreen(yDisplay, modelStack->song, getIndex);
	if (row == nullptr || row->drum != nullptr) {
		// No row, or the row isn't empty - create a new one.
		row = clip->createNewNoteRowForKit(modelStack, (yDisplay < -clip->yScroll), getIndex);
	}

	recalculateColour(yDisplay);

	return row;
}

ModelStackWithNoteRow* InstrumentClipView::getOrCreateNoteRowForYDisplay(ModelStackWithTimelineCounter* modelStack,
                                                                         int32_t yDisplay) {

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(yDisplay, modelStack);

	if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
		modelStackWithNoteRow = createNoteRowForYDisplay(modelStack, yDisplay);
	}

	return modelStackWithNoteRow;
}

ModelStackWithNoteRow* InstrumentClipView::createNoteRowForYDisplay(ModelStackWithTimelineCounter* modelStack,
                                                                    int32_t yDisplay) {

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	NoteRow* noteRow = nullptr;
	int32_t noteRowId;

	// If *not* a kit
	if (clip->output->type != OutputType::KIT) {

		noteRow = clip->createNewNoteRowForYVisual(getYVisualFromYDisplay(yDisplay), modelStack->song);

		if (!noteRow) { // If memory full
doDisplayError:
			display->displayError(Error::INSUFFICIENT_RAM);
		}
		else {
			noteRowId = noteRow->y;
		}
	}

	// If a kit, prevents creating a new kit row beyond the adjacent empty rows
	else {
		// If it's more than one row below, we can't do it
		if (yDisplay < -1 - clip->yScroll) {
			goto getOut;
		}

		// If it's more than one row above, we can't do it
		if (yDisplay > clip->getNumNoteRows() - clip->yScroll) {
			goto getOut;
		}
	}

getOut:
	return modelStack->addNoteRow(noteRowId, noteRow);
}

void InstrumentClipView::recalculateColours() {
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		recalculateColour(yDisplay);
	}
}

void InstrumentClipView::recalculateColour(uint8_t yDisplay) {
	int32_t colourOffset = 0;
	NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong);
	if (noteRow) {
		colourOffset = noteRow->getColourOffset(getCurrentInstrumentClip());
	}
	rowColour[yDisplay] = getCurrentInstrumentClip()->getMainColourFromY(
	    getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong), colourOffset);
	rowTailColour[yDisplay] = rowColour[yDisplay].forTail();
	rowBlurColour[yDisplay] = rowColour[yDisplay].forBlur();

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(SpecificMidiDevice::Hook::HOOK_ON_RECALCULATE_COLOUR);
}

ActionResult InstrumentClipView::scrollVertical(int32_t scrollAmount, bool inCardRoutine, bool draggingNoteRow,
                                                ModelStackWithTimelineCounter* modelStack) {

	if (modelStack == nullptr) {
		return ActionResult::DEALT_WITH;
	}

	InstrumentClip* clip = getCurrentInstrumentClip();
	Output* output = clip->output;
	OutputType outputType = output->type;

	int32_t noteRowToShiftI;
	int32_t noteRowToSwapWithI;

	bool isKit = outputType == OutputType::KIT;

	bool inSoundEditor = getCurrentUI() == &soundEditor;
	bool inAutomationView = getRootUI() == &automationView;
	bool inNoteRowEditor = inSoundEditor && soundEditor.inNoteRowEditor();
	bool inAutomationNoteEditor = inAutomationView && automationView.inNoteEditor();

	bool draggingNote = (numEditPadPresses > 0);

	// The first ordinary pitch turn brings accidentals onto their displayed scale
	// rows. Consume this turn without scrolling; subsequent turns move by degrees.
	// Keep the whole selection on its current rows when any note needs snapping.
	if (scrollAmount && draggingNote && !draggingNoteRow && !inAutomationView && !isKit && clip->isScaleModeClip()
	    && std::any_of(std::begin(editPadPresses), std::end(editPadPresses), [](const auto& press) {
		       return press.isActive && !press.isBlurredSquare && press.yNoteOverride
		              && !currentSong->key.isInKey(*press.yNoteOverride);
	       })) {
		scrollAmount = 0;
	}

	// if we're in the note row editor or in the automation note editor
	// we don't want to over-scroll so that selected row is not a valid note row
	bool preventOverScrolling = inNoteRowEditor || inAutomationNoteEditor;
	// check if we've reached vertical scrolling limit
	ActionResult result = scrollVertical_limit(scrollAmount, inCardRoutine, draggingNoteRow, modelStack, clip, isKit,
	                                           preventOverScrolling, noteRowToShiftI, noteRowToSwapWithI);
	if (result == ActionResult::DEALT_WITH) {
		return result;
	}

	if (inCardRoutine && (draggingNote || draggingNoteRow)) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}

	bool currentClipIsActive = currentSong->isClipActive(clip);

	// Switch off any auditioned notes. But leave on the one whose NoteRow we're moving, if we are
	scrollVertical_potentiallySwitchOffAuditionedNotes(draggingNoteRow, modelStack, clip, currentClipIsActive);

	// if we're not in automation view (note rows aren't moved around in automation view)
	if (!inAutomationView) {
		// If any presses happening, grab those Notes...
		if (draggingNote) {
			scrollVertical_grabNotesPressed(modelStack, clip);

			// Held notes land on the in-scale row under the pad after the scroll, even if they were accidentals. Forget
			// the overrides now, so the audition switch-on below doesn't sound the old hidden pitch.
			for (int32_t i = 0; i < kEditPadPressBufferSize; i++) {
				if (editPadPresses[i].isActive) {
					editPadPresses[i].yNoteOverride.reset();
				}
			}
		}

		// Shift the selected NoteRow, if that's what we're doing. We know we're in Kit mode then
		if (draggingNoteRow) {
			scrollVertical_dragSelectedNoteRow(clip, output, isKit, noteRowToShiftI, noteRowToSwapWithI);
		}
	}

	// Do actual scroll
	clip->yScroll += scrollAmount;

	// Don't render - we'll do that after we've dealt with presses (potentially creating Notes)
	recalculateColours();

	// Switch on any auditioned notes - remembering that the one we're shifting (if we are) was left on before
	bool renderDisplay = !inAutomationNoteEditor; // note code already on display in automation note editor
	bool updateDrumSelection = !inNoteRowEditor && !inAutomationNoteEditor;
	scrollVertical_potentiallySwitchOnAuditionedNotes(draggingNoteRow, modelStack, clip, output, outputType, isKit,
	                                                  inSoundEditor, currentClipIsActive, renderDisplay,
	                                                  updateDrumSelection);

	// if we're not in automation view (note rows aren't moved around in automation view)
	if (!inAutomationView) {
		// If presses happening, place the Notes on the newly-aligned NoteRows
		if (draggingNote) {
			scrollVertical_placeNotesPressed(modelStack, clip, isKit);
		}
	}

	uiNeedsRendering(getRootUI()); // Might be in waveform view

	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::scrollVertical_limit(int32_t scrollAmount, bool inCardRoutine, bool draggingNoteRow,
                                                      ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip,
                                                      bool isKit, bool preventOverScrolling, int32_t& noteRowToShiftI,
                                                      int32_t& noteRowToSwapWithI) {
	// If a Kit...
	if (isKit) {
		// Limit scrolling
		if (scrollAmount >= 0) {
			if ((int16_t)(clip->yScroll + scrollAmount) > (int16_t)(clip->getNumNoteRows() - 1)) {
				return ActionResult::DEALT_WITH;
			}
		}
		else {
			if (clip->yScroll + scrollAmount < 1 - kDisplayHeight) {
				return ActionResult::DEALT_WITH;
			}
		}

		// if we're in the note row editor or automation note editor
		// we don't want to over-scroll so that selected row is not a valid note row
		if (preventOverScrolling) {
			int32_t lastAuditionedYDisplayScrolled = lastAuditionedYDisplay + scrollAmount;
			ModelStackWithNoteRow* modelStackWithNoteRow =
			    clip->getNoteRowOnScreen(lastAuditionedYDisplayScrolled, modelStack);
			// over-scrolled, no valid note row, so return and don't do the actual scrolling
			if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
				return ActionResult::DEALT_WITH;
			}
			// we have a valid note row, so let's set selected drum equal to previous auditioned y display
			else {
				NoteRow* noteRow = clip->getNoteRowOnScreen(lastAuditionedYDisplayScrolled, currentSong);
				if (noteRow) {
					setSelectedDrum(noteRow->drum, true);
				}
			}
		}

		// Limit how far we can shift a NoteRow
		if (draggingNoteRow) {
			noteRowToShiftI = lastAuditionedYDisplay + clip->yScroll;
			if (noteRowToShiftI < 0 || noteRowToShiftI >= clip->noteRows.getNumElements()) {
				return ActionResult::DEALT_WITH;
			}

			if (scrollAmount >= 0) {
				if (noteRowToShiftI >= clip->noteRows.getNumElements() - 1) {
					return ActionResult::DEALT_WITH;
				}
				noteRowToSwapWithI = noteRowToShiftI + 1;
			}
			else {
				if (noteRowToShiftI == 0) {
					return ActionResult::DEALT_WITH;
				}
				noteRowToSwapWithI = noteRowToShiftI - 1;
			}
		}
	}

	// Or if not a Kit...
	else {
		int32_t newYNote;
		if (scrollAmount > 0) {
			newYNote = clip->getYNoteFromYDisplay(kDisplayHeight - 1 + scrollAmount, currentSong);
		}
		else {
			newYNote = clip->getYNoteFromYDisplay(scrollAmount, currentSong);
		}

		if (!clip->isScrollWithinRange(scrollAmount, newYNote)) {
			return ActionResult::DEALT_WITH;
		}
	}

	return ActionResult::NOT_DEALT_WITH;
}

void InstrumentClipView::scrollVertical_potentiallySwitchOffAuditionedNotes(bool draggingNoteRow,
                                                                            ModelStackWithTimelineCounter* modelStack,
                                                                            InstrumentClip* clip,
                                                                            bool currentClipIsActive) {
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (lastAuditionedVelocityOnScreen[yDisplay] != 255
		    && (!draggingNoteRow || lastAuditionedYDisplay != yDisplay)) {
			sendAuditionNote(false, yDisplay, 127, 0);

			ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(yDisplay, modelStack);
			NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();

			if (noteRow) {
				// If recording, record a note-off for this NoteRow, if one exists
				if (playbackHandler.shouldRecordNotesNow() && currentClipIsActive) {
					clip->recordNoteOff(modelStackWithNoteRow);
				}
			}
		}
	}
}

void InstrumentClipView::scrollVertical_grabNotesPressed(ModelStackWithTimelineCounter* modelStack,
                                                         InstrumentClip* clip) {
	Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);

	for (int32_t i = 0; i < kEditPadPressBufferSize; i++) {
		if (editPadPresses[i].isActive) {
			if (editPadPresses[i].isBlurredSquare) {
				endEditPadPress(i); // We can't deal with multiple notes per square
				checkIfAllEditPadPressesEnded(false);
				reassessAuditionStatus(editPadPresses[i].yDisplay);
			}
			else {
				if (editPadPresses[i].deleteOnScroll) {
					// Pending lock edits go into the note before it's lifted, and its locks travel with it
					noteLocks.commit(i);
					int32_t pos = editPadPresses[i].intendedPos;
					ModelStackWithNoteRow* modelStackWithNoteRow =
					    accidentalRows.noteRowForPress(editPadPresses[i], modelStack);
					NoteRow* thisNoteRow = modelStackWithNoteRow->getNoteRowAllowNull();
					// If the row has gone from under the press, there's no note to carry along - let go of it
					if (thisNoteRow == nullptr) {
						endEditPadPress(i);
						checkIfAllEditPadPressesEnded(false);
						reassessAuditionStatus(editPadPresses[i].yDisplay);
						continue;
					}
					Note* liftedNote = thisNoteRow->notes.getElement(thisNoteRow->notes.search(pos, GREATER_OR_EQUAL));
					editPadPresses[i].intendedLockSet =
					    (liftedNote && liftedNote->pos == pos) ? liftedNote->lockSet : 0;
					thisNoteRow->deleteNoteByPos(modelStackWithNoteRow, pos, action);

					ParamCollectionSummary* mpeParamsSummary = thisNoteRow->paramManager.getExpressionParamSetSummary();
					ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;
					if (mpeParams != nullptr) {
						int32_t distanceToNextNote = thisNoteRow->getDistanceToNextNote(pos, modelStackWithNoteRow);
						int32_t loopLength = modelStackWithNoteRow->getLoopLength();
						ModelStackWithParamCollection* modelStackWithParamCollection =
						    modelStackWithNoteRow->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(
						        mpeParams, mpeParamsSummary);

						for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
							StolenParamNodes* stolenNodeRecord = nullptr;
							if (!editPadPresses[i].mpeCachedYet) {
								stolenNodeRecord = &editPadPresses[i].stolenMPE[m];
							}
							AutoParam* param = &mpeParams->params[m];
							ModelStackWithAutoParam* modelStackWithAutoParam =
							    modelStackWithParamCollection->addAutoParam(m, param);

							param->stealNodes(modelStackWithAutoParam, pos, distanceToNextNote, loopLength, action,
							                  stolenNodeRecord);
						}
					}

					editPadPresses[i].mpeCachedYet = true;
				}
			}
		}
	}
}

void InstrumentClipView::scrollVertical_dragSelectedNoteRow(InstrumentClip* clip, Output* output, bool isKit,
                                                            int32_t noteRowToShiftI, int32_t noteRowToSwapWithI) {
	actionLogger.deleteAllLogs(); // Can't undo past this!

	clip->noteRows.getElement(noteRowToShiftI)->y = -32768; // Need to remember not to try and use the yNote value
	                                                        // of this NoteRow if we switch back out of Kit mode
	clip->noteRows.swapElements(noteRowToShiftI, noteRowToSwapWithI);

	// If the Kit arpeggiator is active and playback is stopped, we must reset it so notes are reassigned
	// If playback is active, the rendering will take care of it
	if (isKit && !playbackHandler.isEitherClockActive()) {
		// Kit NoteRows can have no Drum
		for (int32_t i : {noteRowToShiftI, noteRowToSwapWithI}) {
			Drum* drum = clip->noteRows.getElement(i)->drum;
			if (drum) {
				drum->arpeggiator.reset();
			}
		}
		((Kit*)output)->arpeggiator.reset();
	}
}

void InstrumentClipView::scrollVertical_potentiallySwitchOnAuditionedNotes(
    bool draggingNoteRow, ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip, Output* output,
    OutputType outputType, bool isKit, bool inSoundEditor, bool currentClipIsActive, bool renderDisplay,
    bool updateDrumSelection) {
	// Switch on any auditioned notes - remembering that the one we're shifting (if we are) was left on before
	bool drawnNoteCodeYet = false;
	bool forceStoppedAnyAuditioning = false;
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (lastAuditionedVelocityOnScreen[yDisplay] != 255) {
			// If shifting a NoteRow..
			if (draggingNoteRow && lastAuditionedYDisplay == yDisplay) {}

			// Otherwise, switch its audition back on
			else {
				// Check NoteRow exists, incase we've got a Kit
				ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(yDisplay, modelStack);

				if (!isKit || modelStackWithNoteRow->getNoteRowAllowNull()) {

					if (modelStackWithNoteRow->getNoteRowAllowNull()
					    && modelStackWithNoteRow->getNoteRow()->sequenced) {}
					else {

						// Record note-on if we're recording
						if (playbackHandler.shouldRecordNotesNow() && currentClipIsActive) {

							// If no NoteRow existed before, try creating one
							if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
								modelStackWithNoteRow = createNoteRowForYDisplay(modelStack, yDisplay);
							}

							if (modelStackWithNoteRow->getNoteRowAllowNull()) {
								clip->recordNoteOn(modelStackWithNoteRow, ((Instrument*)output)->defaultVelocity);
							}
						}

						// Should this technically grab the note-length of the note if there is one?
						sendAuditionNote(true, yDisplay, lastAuditionedVelocityOnScreen[yDisplay], 0);
					}
				}
				else {
					auditionPadIsPressed[yDisplay] = false;
					lastAuditionedVelocityOnScreen[yDisplay] = 255;
					forceStoppedAnyAuditioning = true;
				}
			}

			// If we're shiftingNoteRow, no need to re-draw the noteCode, because it'll be the same
			if (!draggingNoteRow && !drawnNoteCodeYet && auditionPadIsPressed[yDisplay]) {
				// don't draw note code if you're in the automation view note editor as the note is on the display
				if (renderDisplay) {
					drawNoteCode(yDisplay);
				}
				// don't update selected drum if you're in automation view note editor / note row editor
				// as the selected drum was already updated when vertical scrolling was limited
				if (isKit && updateDrumSelection) {
					Drum* newSelectedDrum = nullptr;
					NoteRow* noteRow = clip->getNoteRowOnScreen(yDisplay, currentSong);
					if (noteRow) {
						newSelectedDrum = noteRow->drum;
					}
					setSelectedDrum(newSelectedDrum, true);
				}

				if (outputType == OutputType::SYNTH) {
					if (inSoundEditor && soundEditor.getCurrentMenuItem() == &menu_item::multiRangeMenu) {
						menu_item::multiRangeMenu.noteOnToChangeRange(
						    clip->getYNoteFromYDisplay(yDisplay, currentSong)
						    + static_cast<SoundInstrument&>(*output).transpose);
					}
				}

				drawnNoteCodeYet = true;
			}
		}
	}
	if (forceStoppedAnyAuditioning) {
		someAuditioningHasEnded(true);
	}
}

void InstrumentClipView::scrollVertical_placeNotesPressed(ModelStackWithTimelineCounter* modelStack,
                                                          InstrumentClip* clip, bool isKit, bool keepYNoteOverride) {
	Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
	// getNewAction() returns null e.g. while recording to the arrangement, or if out of memory
	if (action) {
		action->updateYScrollClipViewAfter(clip);
	}

	for (int32_t i = 0; i < kEditPadPressBufferSize; i++) {
		if (editPadPresses[i].isActive) {

			// After a vertical scroll, the note is placed on the in-scale row now under the pad, even if it was an
			// accidental
			if (!keepYNoteOverride) {
				editPadPresses[i].yNoteOverride.reset();
			}

			// Try getting existing NoteRow. If none...
			ModelStackWithNoteRow* modelStackWithNoteRow =
			    accidentalRows.noteRowForPress(editPadPresses[i], modelStack);
			if (!modelStackWithNoteRow->getNoteRowAllowNull()) {

				// don't create note row if you're in a kit
				if (isKit) {
					goto cancelPress;
				}

				// Try creating NoteRow
				if (editPadPresses[i].yNoteOverride) {
					modelStackWithNoteRow =
					    clip->getOrCreateNoteRowForYNote(*editPadPresses[i].yNoteOverride, modelStack);
				}
				else {
					modelStackWithNoteRow = createNoteRowForYDisplay(modelStack, editPadPresses[i].yDisplay);
				}

				if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
					display->displayError(Error::INSUFFICIENT_RAM);
cancelPress:
					endEditPadPress(i);
					continue;
				}
			}

			NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();

			int32_t pos = editPadPresses[i].intendedPos;

			bool success = noteRow->attemptNoteAdd(
			    pos, editPadPresses[i].intendedLength, editPadPresses[i].intendedVelocity,
			    editPadPresses[i].intendedProbability, editPadPresses[i].intendedIterance,
			    editPadPresses[i].intendedFill, modelStackWithNoteRow, action, editPadPresses[i].intendedLockSet);

			editPadPresses[i].deleteOnDepress = false;
			editPadPresses[i].deleteOnScroll = success;
			// Further lock edits go to the note in its new row. Same press: the voice it's sounding keeps hearing them,
			// and edits made while it couldn't be placed (floating) are kept for when it is.
			noteLocks.arm(i, true);

			if (success) {
				if (editPadPresses[i].mpeCachedYet) {
					int32_t anyActualNodes = 0;
					for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
						anyActualNodes += editPadPresses[i].stolenMPE[m].num;
					}

					if (anyActualNodes) {
						// If this fails, we'll detect that below.
						noteRow->paramManager.ensureExpressionParamSetExists(isKit);
					}

					ParamCollectionSummary* mpeParamsSummary = noteRow->paramManager.getExpressionParamSetSummary();
					ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;

					if (mpeParams) {
						ModelStackWithParamCollection* modelStackWithParamCollection =
						    modelStackWithNoteRow->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(
						        mpeParams, mpeParamsSummary);

						int32_t distanceToNextNote = noteRow->getDistanceToNextNote(pos, modelStackWithNoteRow);
						int32_t loopLength = modelStackWithNoteRow->getLoopLength();

						for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
							AutoParam* param = &mpeParams->params[m];
							ModelStackWithAutoParam* modelStackWithAutoParam =
							    modelStackWithParamCollection->addAutoParam(m, param);

							param->insertStolenNodes(modelStackWithAutoParam, pos, distanceToNextNote, loopLength,
							                         action, &editPadPresses[i].stolenMPE[m]);
						}
					}
				}
			}
		}
	}
	// Don't allow to redraw sidebar - it's going to be redrawn below anyway
	checkIfAllEditPadPressesEnded(false);
}

void InstrumentClipView::reassessAllAuditionStatus() {
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		reassessAuditionStatus(yDisplay);
	}
}

void InstrumentClipView::reassessAuditionStatus(uint8_t yDisplay) {
	uint32_t sampleSyncLength;
	uint8_t newVelocity = getVelocityForAudition(yDisplay, &sampleSyncLength);
	// If some change in the NoteRow's audition status (it's come on or off or had its velocity changed)...
	if (newVelocity != lastAuditionedVelocityOnScreen[yDisplay]) {

		// Switch note off if it was on
		if (lastAuditionedVelocityOnScreen[yDisplay] != 255) {
			sendAuditionNote(false, yDisplay, 127, 0);
		}

		// Switch note on if we want it on (it may have a different velocity now)
		if (newVelocity != 255) {
			sendAuditionNote(true, yDisplay, newVelocity, sampleSyncLength);
		}

		lastAuditionedVelocityOnScreen[yDisplay] = newVelocity;
	}
}

// This may send it on a different Clip, if a different one is the activeClip
void InstrumentClipView::sendAuditionNote(bool on, uint8_t yDisplay, uint8_t velocity, uint32_t sampleSyncLength) {
	Instrument* instrument = getCurrentInstrument();

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	// A held note pad auditions its note with the note's parameter locks, plus any edits pending on the pad (the
	// voices get the pad's tag, so further knob turns reach them)
	NoteLockEditor::HeldNote heldNote = on ? noteLocks.getHeldNote(yDisplay) : NoteLockEditor::HeldNote{};
	deluge::note_locks::PendingScope locks(currentSong->noteLocks, heldNote.lockSet, heldNote.live);

	if (instrument->type == OutputType::KIT) {
		ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
		    modelStack->addTimelineCounter(getCurrentInstrumentClip());
		ModelStackWithNoteRow* modelStackWithNoteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(
		    yDisplay, modelStackWithTimelineCounter); // On *current* clip!

		NoteRow* noteRowOnCurrentClip = modelStackWithNoteRow->getNoteRowAllowNull();

		// There may be no NoteRow at all if a different Clip than the one we're viewing is the activeClip, and it
		// can't be changed
		if (noteRowOnCurrentClip) {

			Drum* drum = noteRowOnCurrentClip->drum;

			if (drum) {

				if (getCurrentClip() != instrument->getActiveClip()) {
					modelStackWithTimelineCounter->setTimelineCounter(instrument->getActiveClip());
					modelStackWithNoteRow =
					    ((InstrumentClip*)instrument->getActiveClip())
					        ->getNoteRowForDrum(modelStackWithTimelineCounter, drum); // On *active* clip!
					if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
						return;
					}
				}

				if (on) {
					if (drum->type == DrumType::SOUND
					    && !modelStackWithNoteRow->getNoteRow()->paramManager.containsAnyMainParamCollections()) {
						FREEZE_WITH_ERROR("E325"); // Trying to catch an E313 that Vinz got
					}
					((Kit*)instrument)->beginAuditioningforDrum(modelStackWithNoteRow, drum, velocity, zeroMPEValues);
				}
				else {
					((Kit*)instrument)->endAuditioningForDrum(modelStackWithNoteRow, drum);
				}
			}
		}
	}
	else {
		// If the pad is holding an accidental hidden behind this row, that is the pitch to audition
		int32_t yNote = accidentalRows.auditionYNote(
		    on, yDisplay, getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong), editPadPresses);

		if (on) {
			((MelodicInstrument*)instrument)
			    ->beginAuditioningForNote(modelStack, yNote, velocity, zeroMPEValues, MIDI_CHANNEL_NONE,
			                              sampleSyncLength);
		}
		else {
			((MelodicInstrument*)instrument)->endAuditioningForNote(modelStack, yNote);
		}
	}
}

uint8_t InstrumentClipView::getVelocityForAudition(uint8_t yDisplay, uint32_t* sampleSyncLength) {
	int32_t numInstances = 0;
	uint32_t sum = 0;
	*sampleSyncLength = 0;
	if (auditionPadIsPressed[yDisplay] && !auditioningSilently) {
		sum += getCurrentInstrument()->defaultVelocity;
		numInstances++;
	}
	if (!playbackHandler.playbackState && numEditPadPressesPerNoteRowOnScreen[yDisplay] > 0) {

		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

		if (makeCurrentClipActiveOnInstrumentIfPossible(modelStack)) { // Should always be true, cos playback is stopped

			for (const auto& press : editPadPresses) {
				if (press.isActive && press.yDisplay == yDisplay) {
					sum += press.intendedVelocity;
					numInstances++;
					*sampleSyncLength = press.intendedLength;
				}
			}
		}
	}

	if (numInstances == 0) {
		return 255;
	}
	return sum / numInstances;
}

uint8_t InstrumentClipView::getNumNoteRowsAuditioning() {
	uint8_t num = 0;
	for (int32_t i = 0; i < kDisplayHeight; i++) {
		if (auditionPadIsPressed[i]) {
			num++;
		}
	}
	return num;
}

uint8_t InstrumentClipView::oneNoteAuditioning() {
	return (currentUIMode == UI_MODE_AUDITIONING && getNumNoteRowsAuditioning() == 1);
}

void InstrumentClipView::offsetNoteCodeAction(int32_t newOffset) {

	actionLogger.deleteAllLogs(); // Can't undo past this!

	uint8_t yVisualWithinOctave;

	// If in scale mode, need to check whether we're allowed to change scale..
	if (getCurrentInstrumentClip()->isScaleModeClip()) {
		newOffset = std::clamp<int32_t>(newOffset, -1, 1);
		yVisualWithinOctave = getYVisualWithinOctaveFromYDisplay(lastAuditionedYDisplay);

		// If not allowed to move, blink the scale mode button to remind the user that that's why
		if (!currentSong->mayMoveModeNote(yVisualWithinOctave, newOffset)) {
			indicator_leds::indicateAlertOnLed(IndicatorLED::SCALE_MODE);
			int32_t noteCode = getCurrentInstrumentClip()->getYNoteFromYDisplay(lastAuditionedYDisplay, currentSong);
			drawActualNoteCode(noteCode); // Draw it again so that blinking stops temporarily
			return;
		}
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	ModelStackWithNoteRow* modelStackWithNoteRow = getOrCreateNoteRowForYDisplay(modelStack, lastAuditionedYDisplay);

	NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();

	// If we're in Kit mode, the NoteRow will exist, or else we wouldn't be auditioning it. But if in other mode, we
	// need to do this
	if (!noteRow) {
		return; // Get out if NoteRow doesn't exist and can't be created
	}

	// Stop current note-sound from the NoteRow in question
	if (playbackHandler.isEitherClockActive()) {
		noteRow->stopCurrentlyPlayingNote(modelStackWithNoteRow);
	}

	// Stop the auditioning
	auditionPadIsPressed[lastAuditionedYDisplay] = false;
	reassessAuditionStatus(lastAuditionedYDisplay);

	if (getCurrentOutputType() != OutputType::KIT) {
		// If in scale mode, edit the scale
		if (getCurrentInstrumentClip()->inScaleMode) {
			currentSong->changeMusicalMode(yVisualWithinOctave, newOffset);
			// If we're shifting the root note, compensate scrolling
			if (yVisualWithinOctave == 0) {
				getCurrentInstrumentClip()->yScroll += newOffset;
			}
			recalculateColour(lastAuditionedYDisplay); // RGB will have changed slightly

			// Accidentals are drawn on a neighbouring row, and which one can change with the scale (and with whether
			// the new key is spelled with sharps or flats), so the other rows need redrawing too
			uiNeedsRendering(this, 0xFFFFFFFF, 0);

doRenderRow:
			uiNeedsRendering(this, 1 << lastAuditionedYDisplay, 0);
		}

		// Otherwise, can't do anything - give error
		else {
			indicator_leds::indicateAlertOnLed(IndicatorLED::SCALE_MODE);
		}
	}

	// Switch Drums, if we're in Kit mode
	else {
		Drum* oldDrum = noteRow->drum;
		Drum* newDrum = flipThroughAvailableDrums(newOffset, oldDrum);

		if (oldDrum) {
			oldDrum->drumWontBeRenderedForAWhile();
		}

		noteRow->setDrum(newDrum, getCurrentKit(), modelStackWithNoteRow);
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
		setSelectedDrum(newDrum, true);
		goto doRenderRow;
	}

	// Restart the auditioning
	auditionPadIsPressed[lastAuditionedYDisplay] = true;
	reassessAuditionStatus(lastAuditionedYDisplay);

	// Redraw the NoteCode
	drawNoteCode(lastAuditionedYDisplay);

	uiNeedsRendering(this, 0, 1 << lastAuditionedYDisplay);
}

Drum* InstrumentClipView::flipThroughAvailableDrums(int32_t newOffset, Drum* drum, bool mayBeNone) {

	Drum* startedAtDrum = drum;
	Drum* newDrum = startedAtDrum;

	if (newOffset >= 0) {
		while (true) {
			newDrum = getNextDrum(newDrum, mayBeNone);
			// Keep going until we get back to where we started, or we're on "none" or "new", or we find an unused
			// Drum.
			if (newDrum == startedAtDrum || newDrum == nullptr || newDrum == (Drum*)0xFFFFFFFF
			    || !getCurrentInstrumentClip()->getNoteRowForDrum(newDrum)) {
				break;
			}
		}
	}
	else {
		Drum* lookAheadDrum = startedAtDrum;

		while (true) {
			lookAheadDrum = getNextDrum(lookAheadDrum, mayBeNone);
			// Keep going until we get back to where we started
			if (lookAheadDrum == startedAtDrum) {
				break;
			}

			if (lookAheadDrum == nullptr || lookAheadDrum == (Drum*)0xFFFFFFFF
			    || !getCurrentInstrumentClip()->getNoteRowForDrum(lookAheadDrum)) {
				newDrum = lookAheadDrum;
			}
		}
	}
	return newDrum;
}

Drum* InstrumentClipView::getNextDrum(Drum* oldDrum, bool mayBeNone) {
	if (oldDrum == nullptr) {
		Drum* newDrum = getCurrentKit()->firstDrum;
		/*
		if (newDrum == NULL) {
		    newDrum = (Drum*)0xFFFFFFFF;
		}
		*/
		return newDrum;
	}
	// if (oldDrum == (Drum*)0xFFFFFFFF) return NULL;

	Drum* nextDrum = ((SoundDrum*)oldDrum)->next;
	// if (!nextDrum) nextDrum = (Drum*)0xFFFFFFFF;
	return nextDrum;
}

int32_t InstrumentClipView::getYVisualFromYDisplay(int32_t yDisplay) {
	return yDisplay + getCurrentInstrumentClip()->yScroll;
}

int32_t InstrumentClipView::getYVisualWithinOctaveFromYDisplay(int32_t yDisplay) {
	int32_t yVisual = getYVisualFromYDisplay(yDisplay);
	int32_t yVisualRelativeToRoot = yVisual - currentSong->key.rootNote;
	int32_t yVisualWithinOctave = yVisualRelativeToRoot % currentSong->key.modeNotes.count();
	if (yVisualWithinOctave < 0) {
		yVisualWithinOctave += currentSong->key.modeNotes.count();
	}
	return yVisualWithinOctave;
}

// Beware - supplying shouldRedrawStuff as false will cause the activeModControllable to *not* update! Probably
// never should do this anymore...
void InstrumentClipView::setSelectedDrum(Drum* drum, bool shouldRedrawStuff, Kit* selectedKit,
                                         bool shouldSendMidiFeedback) {
	Clip* clip = getCurrentClip();
	// check if you've already selected this drum
	Kit* kit;
	if (selectedKit) {
		kit = selectedKit;
	}
	else {
		kit = (Kit*)clip->output;
	}
	UI* currentUI = getCurrentUI();

	bool drumSelectionChanged = false;

	bool inNoteOrNoteRowEditor =
	    getCurrentUI() == &soundEditor && (soundEditor.inNoteEditor() || soundEditor.inNoteRowEditor());

	// is the drum the same as the currently selected drum in the kit?
	// if so, no need to reselect it or redraw the clip or resend midi feedback
	// if no, update selected drum
	if (kit->selectedDrum != drum) {
		if ((currentUI != &soundEditor || inNoteOrNoteRowEditor) && currentUI != &sampleBrowser
		    && currentUI != &sampleMarkerEditor && currentUI != &renameDrumUI) {

			kit->selectedDrum = drum;
			drumSelectionChanged = true;
		}
	}

	if (shouldRedrawStuff) {
		// make sure the clip we're displaying actually belongs to this kit
		// if you selected a clip and then sent a midi note to a kit that is part of a different clip, well
		// we don't need to do anything here because we're in a different clip.
		// Note: don't gate on the kit's *active* clip - when editing a clip that isn't the one currently
		// playing, the displayed clip still needs its sidebar redrawn so stale audition squares clear (#2897).
		if (clip->output == kit) {
			// let's make sure that that the output type for that clip is a kit
			//(if for some strange reason you changed the drum selection for a hibernated instrument...)
			if (clip->output->type == OutputType::KIT) {
				// are we currently in the instrument clip UI?
				// if yes, we may need to refresh it (main pads and / or sidebar)
				if (currentUI == &instrumentClipView || currentUI == &automationView || currentUI == &keyboardScreen
				    || inNoteOrNoteRowEditor) {
					bool affectEntire = ((InstrumentClip*)clip)->affectEntire;

					// don't reset mod controllable when affect entire is enabled because mod controllable is
					// unchanged
					//(you can't control the newly selected row's model stack with gold encoders when affect entire
					// is
					// enabled) no need to potentially send midi follow feedback either because context hasn't
					// changed
					if (!affectEntire && drumSelectionChanged) {
						// reset mod controllable stack / send midi feedback
						// redraw mod (gold) encoder led indicators
						view.setActiveModControllableTimelineCounter(clip, shouldSendMidiFeedback);
					}

					// if in automation clip view with affect entire disabled
					// redraw main pads (go back to overview) + sidebar
					if (currentUI == &automationView && !affectEntire && drumSelectionChanged) {
						if (!automationView.inNoteEditor()) {
							automationView.initParameterSelection();
						}
						uiNeedsRendering(currentUI);
					}
					// if in instrument clip view
					// or automation clip view (with affect entire enabled)
					// or just auditioning the same drum selection
					// redraw sidebar
					else if (currentUI != &keyboardScreen) {
						renderingNeededRegardlessOfUI(0, 0xFFFFFFFF);
					}
				}
				else if (getRootUI() != &keyboardScreen) {
					// Some other top-level view currently, don't overwrite the active ModControllable but do
					// request rendering
					renderingNeededRegardlessOfUI(0, 0xFFFFFFFF);
				}
			}
		}
	}
}

ActionResult InstrumentClipView::auditionPadAction(int32_t velocity, int32_t yDisplay, bool shiftButtonDown) {
	exitUIMode(UI_MODE_DRAGGING_KIT_NOTEROW);
	if (sdRoutineLock && !allowSomeUserActionsEvenWhenInCardRoutine) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE; // Allowable sometimes if in card routine.
	}

	if (editedAnyPerNoteRowStuffSinceAuditioningBegan && !velocity) {
		actionLogger.closeAction(ActionType::NOTE_NUDGE);
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	bool clipIsActiveOnInstrument = makeCurrentClipActiveOnInstrumentIfPossible(modelStack);

	Instrument* instrument = getCurrentInstrument();

	bool isKit = (instrument->type == OutputType::KIT);

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(getCurrentClip());
	ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip =
	    getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, modelStackWithTimelineCounter);

	Drum* drum = nullptr;

	// If Kit...
	if (isKit) {
		drum = getAuditionedDrum(velocity, yDisplay, shiftButtonDown, instrument, modelStackWithTimelineCounter,
		                         modelStackWithNoteRowOnCurrentClip);
		if (drum == nullptr) {
			return ActionResult::DEALT_WITH;
			; // don't continue auditioning if drum is null
		}
	}

	// Or if synth
	else if (instrument->type == OutputType::SYNTH) {
		potentiallyUpdateMultiRangeMenu(velocity, yDisplay, instrument);
	}

	potentiallyRecordAuditionPadAction(clipIsActiveOnInstrument, velocity, yDisplay, instrument, isKit,
	                                   modelStackWithTimelineCounter, modelStackWithNoteRowOnCurrentClip, drum);

	NoteRow* noteRowOnActiveClip = getNoteRowOnActiveClip(yDisplay, instrument, clipIsActiveOnInstrument,
	                                                      modelStackWithNoteRowOnCurrentClip, drum);

	bool doRender = true;

	// If note on...
	if (velocity != 0) {
		doRender = startAuditioningRow(velocity, yDisplay, shiftButtonDown, isKit, noteRowOnActiveClip, drum);
	}

	// Or if auditioning this NoteRow just finished...
	else {
		finishAuditioningRow(yDisplay, modelStackWithNoteRowOnCurrentClip, noteRowOnActiveClip);
	}

	if (doRender) {
		renderingNeededRegardlessOfUI(0, 1 << yDisplay);
	}

	// This has to happen after setSelectedDrum is called, cos that resets LEDs
	if (!clipIsActiveOnInstrument && velocity) {
		indicator_leds::indicateAlertOnLed(IndicatorLED::SESSION_VIEW);
	}

	return ActionResult::DEALT_WITH;
}

void InstrumentClipView::potentiallyRecordAuditionPadAction(
    bool clipIsActiveOnInstrument, int32_t velocity, int32_t yDisplay, Instrument* instrument, bool isKit,
    ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
    ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip, Drum* drum) {
	// Recording - only allowed if currentClip is activeClip
	if (clipIsActiveOnInstrument && playbackHandler.shouldRecordNotesNow()
	    && currentSong->isClipActive(getCurrentClip()) && getCurrentClip()->armedForRecording) {

		// Note-on
		if (velocity != 0) {

			// If count-in is on, we only got here if it's very nearly finished, so pre-empt that note.
			// This is basic. For MIDI input, we do this in a couple more cases - see noteMessageReceived()
			// in MelodicInstrument and Kit
			if (isUIModeActive(UI_MODE_RECORD_COUNT_IN)) {
				recordNoteOnEarly(velocity, yDisplay, instrument, isKit, modelStackWithNoteRowOnCurrentClip, drum);
			}
			else {
				recordNoteOn(velocity, yDisplay, instrument, modelStackWithTimelineCounter,
				             modelStackWithNoteRowOnCurrentClip);
			}
		}

		// Note-off
		else {
			recordNoteOff(yDisplay, modelStackWithNoteRowOnCurrentClip);
		}
	}
}

// sub-function of AuditionPadAction
// if we're in a kit clip, get the drum that were trying to audition
Drum* InstrumentClipView::getAuditionedDrum(int32_t velocity, int32_t yDisplay, bool shiftButtonDown,
                                            Instrument* instrument,
                                            ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                            ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip) {
	bool doRender = false;

	Drum* drum = nullptr;

	// if NoteRow exists, get drum assigned to it
	if (modelStackWithNoteRowOnCurrentClip->getNoteRowAllowNull()) {
		drum = modelStackWithNoteRowOnCurrentClip->getNoteRow()->drum;
	}

	// If drum or noterow doesn't exist here, we'll see about creating one
	if (drum == nullptr) {
		// But not if we're actually not on this screen
		if (getCurrentUI() != this) {
			return drum;
		}

		// Press-down
		if (velocity != 0) {

			setSelectedDrum(nullptr);

			if (currentUIMode == UI_MODE_NONE) {
				currentUIMode = UI_MODE_ADDING_DRUM_NOTEROW;
				fileBrowserShouldNotPreview = shiftButtonDown;

				drumForNewNoteRow = nullptr; //(Drum*)0xFFFFFFFF;
				// newDrumOptionSelected = true;
				drawDrumName(drumForNewNoteRow);

				// Remember what NoteRow was pressed - and limit to being no further than 1 above or 1 below the
				// existing NoteRows
				yDisplayOfNewNoteRow = yDisplay;
				yDisplayOfNewNoteRow =
				    std::max((int32_t)yDisplayOfNewNoteRow, (int32_t)-1 - getCurrentInstrumentClip()->yScroll);
				int32_t maximum = getCurrentInstrumentClip()->getNumNoteRows() - getCurrentInstrumentClip()->yScroll;
				yDisplayOfNewNoteRow = std::min((int32_t)yDisplayOfNewNoteRow, maximum);

				doRender = true;
			}
		}

		// Press-up
		else {
			if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW) {
				currentUIMode = UI_MODE_NONE;

				// If the user didn't select "none"...
				if (drumForNewNoteRow) {

					// Make a new NoteRow
					int32_t noteRowIndex;
					NoteRow* newNoteRow = getOrCreateEmptyNoteRowForKit(modelStackWithTimelineCounter,
					                                                    yDisplayOfNewNoteRow, &noteRowIndex);
					if (newNoteRow) {
						// uiNeedsRendering(this, 0, 1 << yDisplayOfNewNoteRow);

						ModelStackWithNoteRow* modelStackWithNoteRow =
						    modelStackWithTimelineCounter->addNoteRow(noteRowIndex, newNoteRow);
						newNoteRow->setDrum(drumForNewNoteRow, (Kit*)instrument, modelStackWithNoteRow);
						AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
					}
				}
				if (display->haveOLED()) {
					deluge::hid::display::OLED::removePopup();
				}
				else {
					redrawNumericDisplay();
				}
				doRender = true;
			}
		}
	}

	if (doRender) {
		uiNeedsRendering(this, 0, 1 << yDisplayOfNewNoteRow);
	}

	return drum;
}

// sub-function of AuditionPadAction
// record note on early if count in is on
void InstrumentClipView::recordNoteOnEarly(int32_t velocity, int32_t yDisplay, Instrument* instrument, bool isKit,
                                           ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip, Drum* drum) {
	if (isKit) {
		if (drum) {
			drum->recordNoteOnEarly((velocity == USE_DEFAULT_VELOCITY) ? instrument->defaultVelocity : velocity,
			                        getCurrentInstrumentClip()->allowNoteTails(modelStackWithNoteRowOnCurrentClip));
		}
	}
	else {
		// NoteRow is allowed to be NULL in this case.
		int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
		static_cast<MelodicInstrument*>(instrument)->earlyNotes[yNote] = {
		    .velocity =
		        (velocity == USE_DEFAULT_VELOCITY) ? instrument->defaultVelocity : static_cast<uint8_t>(velocity),
		    .still_active = getCurrentInstrumentClip()->allowNoteTails(modelStackWithNoteRowOnCurrentClip),
		};
	}
}

// sub-function of AuditionPadAction
// if count in is not on, record note on as per usual
void InstrumentClipView::recordNoteOn(int32_t velocity, int32_t yDisplay, Instrument* instrument,
                                      ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                      ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip) {

	// May need to create NoteRow if there wasn't one previously
	if (!modelStackWithNoteRowOnCurrentClip->getNoteRowAllowNull()) {

		modelStackWithNoteRowOnCurrentClip = createNoteRowForYDisplay(modelStackWithTimelineCounter, yDisplay);
	}

	if (modelStackWithNoteRowOnCurrentClip->getNoteRowAllowNull()) {
		getCurrentInstrumentClip()->recordNoteOn(modelStackWithNoteRowOnCurrentClip, (velocity == USE_DEFAULT_VELOCITY)
		                                                                                 ? instrument->defaultVelocity
		                                                                                 : velocity);
		if (!(currentUIMode & UI_MODE_HORIZONTAL_SCROLL)) { // What about zoom too?
			uiNeedsRendering(getRootUI(), 1 << yDisplay, 0);
		}
	}
}

// sub-function of AuditionPadAction
// if recording is on, make sure to record note off so that you can end tails
void InstrumentClipView::recordNoteOff(int32_t yDisplay, ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip) {
	if (modelStackWithNoteRowOnCurrentClip->getNoteRowAllowNull()) {
		getCurrentInstrumentClip()->recordNoteOff(modelStackWithNoteRowOnCurrentClip);
		if (!(currentUIMode & UI_MODE_HORIZONTAL_SCROLL)) { // What about zoom too?
			uiNeedsRendering(getRootUI(), 1 << yDisplay, 0);
		}
	}
}

// sub-function of AuditionPadAction
// if you're in a multi range menu, you can use audition pads to set the note range
void InstrumentClipView::potentiallyUpdateMultiRangeMenu(int32_t velocity, int32_t yDisplay, Instrument* instrument) {
	if (velocity != 0) {
		if (getCurrentUI() == &soundEditor && soundEditor.getCurrentMenuItem() == &menu_item::multiRangeMenu) {
			menu_item::multiRangeMenu.noteOnToChangeRange(
			    getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong)
			    + static_cast<SoundInstrument&>(*instrument).transpose);
		}
	}
}

// sub-function of AuditionPadAction
// get the note row that we're auditioning
NoteRow* InstrumentClipView::getNoteRowOnActiveClip(int32_t yDisplay, Instrument* instrument,
                                                    bool clipIsActiveOnInstrument,
                                                    ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip,
                                                    Drum* drum) {
	NoteRow* noteRowOnActiveClip = nullptr;

	if (clipIsActiveOnInstrument) {
		noteRowOnActiveClip = modelStackWithNoteRowOnCurrentClip->getNoteRowAllowNull();
	}

	else {
		// Kit
		if (instrument->type == OutputType::KIT) {
			noteRowOnActiveClip = ((InstrumentClip*)instrument->getActiveClip())->getNoteRowForDrum(drum);
		}

		// Non-kit
		else {
			int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
			noteRowOnActiveClip = ((InstrumentClip*)instrument->getActiveClip())->getNoteRowForYNote(yNote);
		}
	}
	return noteRowOnActiveClip;
}

// sub-function of AuditionPadAction
// get the velocity that should be used to sound the audition pad of the note row selected
int32_t InstrumentClipView::getVelocityToSound(int32_t velocity) {
	int32_t velocityToSound = velocity;
	if (velocityToSound == USE_DEFAULT_VELOCITY) {
		velocityToSound = getCurrentInstrument()->defaultVelocity;
	}
	return velocityToSound;
}

// Stops the note a row of the Instrument's active Clip is playing, as a press on that row sounds instead
void InstrumentClipView::stopNoteOnActiveClip(NoteRow* noteRow) {
	auto* active_clip = static_cast<InstrumentClip*>(getCurrentInstrument()->getActiveClip());
	for (int32_t i = 0; i < active_clip->noteRows.getNumElements(); ++i) {
		if (active_clip->noteRows.getElement(i) == noteRow) {
			std::array<char, MODEL_STACK_MAX_SIZE> model_stack_memory{};
			ModelStackWithNoteRow* model_stack_with_note_row =
			    setupModelStackWithSong(model_stack_memory.data(), currentSong)
			        ->addTimelineCounter(active_clip)
			        ->addNoteRow(active_clip->getNoteRowId(noteRow, i), noteRow);
			noteRow->stopCurrentlyPlayingNote(model_stack_with_note_row);
			return;
		}
	}
}

// sub-function of AuditionPadAction
// audition pad is pressed, we'll either do a silent audition or non-silent audition
bool InstrumentClipView::startAuditioningRow(int32_t velocity, int32_t yDisplay, bool shiftButtonDown, bool isKit,
                                             NoteRow* noteRowOnActiveClip, Drum* drum, bool displayNoteCode) {
	bool doSilentAudition = false;

	int32_t velocityToSound = getVelocityToSound(velocity);

	auditionPadIsPressed[yDisplay] = velocityToSound; // Yup, need to do this even if we're going to do a
	                                                  // "silent" audition, so pad lights up etc.

	// Audition silently for shortcut presses (shift or euclidean), which won't actually sound the Instrument
	if (shiftButtonDown || Buttons::isButtonPressed(deluge::hid::button::Y_ENC)) {
		fileBrowserShouldNotPreview = true;

		doSilentAudition = true;
	}
	else if (!auditioningSilently) {
		fileBrowserShouldNotPreview = false;

		// A press on a row playing one of its notes replaces it, recorded or not, so what's played is heard: the row
		// stops its note
		if (noteRowOnActiveClip != nullptr && noteRowOnActiveClip->sequenced) {
			stopNoteOnActiveClip(noteRowOnActiveClip);
		}

		sendAuditionNote(true, yDisplay, velocityToSound, 0);

		lastAuditionedVelocityOnScreen[yDisplay] = velocityToSound;
	}

	// if we are auditioning silently
	if (doSilentAudition) {
		auditioningSilently = true;
		reassessAllAuditionStatus();
	}

	// If wasn't already auditioning...
	if (!isUIModeActive(UI_MODE_AUDITIONING)) {
		shouldIgnoreVerticalScrollKnobActionIfNotAlsoPressedForThisNotePress = false;
		shouldIgnoreHorizontalScrollKnobActionIfNotAlsoPressedForThisNotePress = false;
		editedAnyPerNoteRowStuffSinceAuditioningBegan = false;
		enterUIMode(UI_MODE_AUDITIONING);
	}

	if (displayNoteCode) {
		drawNoteCode(yDisplay);
	}
	bool lastAuditionedYDisplayChanged = lastAuditionedYDisplay != yDisplay;
	lastAuditionedYDisplay = yDisplay;

	// are we in a synth / midi / cv clip
	// and have we changed our note row selection
	if (!isKit && lastAuditionedYDisplayChanged) {
		potentiallyRefreshNoteRowMenu();
	}

	// Begin resampling / output-recording
	if (Buttons::isButtonPressed(deluge::hid::button::RECORD)
	    && audioRecorder.recordingSource == AudioInputChannel::NONE) {
		audioRecorder.beginOutputRecording();
		Buttons::recordButtonPressUsedUp = true;
	}

	if (isKit) {
		setSelectedDrum(drum);
	}

	if (displayNoteCode) {
		drawNoteCode(yDisplay);
	}

	return !isKit; // No need to redraw any squares in kit, because setSelectedDrum() has done it
}

// sub-function of AuditionPadAction
// if you're in the sequence direction menu,
// pressing audition pad will change the note row selected in the menu
void InstrumentClipView::potentiallyRefreshNoteRowMenu() {
	// are we in the sound editor menu for a selected note row?
	if (getCurrentUI() == &soundEditor && soundEditor.selectedNoteRow) {
		MenuItem* currentMenuItem = soundEditor.getCurrentMenuItem();
		// are we in the play direction menu?
		if (currentMenuItem == &sequenceDirectionMenu) {
			// if yes to all the above, then we want to refresh the menu
			// to update play direction for the newly selected note row
			currentMenuItem->readValueAgain();
		}
	}
}

// sub-function of AuditionPadAction
// pad is released, end previous audition pad press
void InstrumentClipView::finishAuditioningRow(int32_t yDisplay, ModelStackWithNoteRow* modelStack,
                                              NoteRow* noteRowOnActiveClip, bool changeRowSelection) {
	if (auditionPadIsPressed[yDisplay]) {
		bool auditionNoteWasSounding = lastAuditionedVelocityOnScreen[yDisplay] != 255;
		auditionPadIsPressed[yDisplay] = 0;
		lastAuditionedVelocityOnScreen[yDisplay] = 255;

		// Stop the note sounding - but only if we previously auditioned the note
		// and only if a sequenced note isn't in fact being played here.
		// Or if it's drone note, end auditioning to transfer the note's sustain to the sequencer
		if (auditionNoteWasSounding
		    && (!noteRowOnActiveClip || !noteRowOnActiveClip->sequenced
		        || noteRowOnActiveClip->isDroning(modelStack->getLoopLength()))) {
			sendAuditionNote(false, yDisplay, 64, 0);
		}
	}
	display->cancelPopup(); // In case euclidean stuff was being edited etc
	someAuditioningHasEnded(changeRowSelection);
	actionLogger.closeAction(ActionType::EUCLIDEAN_NUM_EVENTS_EDIT);
	actionLogger.closeAction(ActionType::NOTEROW_ROTATE);
}

void InstrumentClipView::cancelAllAuditioning() {
	if (isUIModeActive(UI_MODE_AUDITIONING)) {
		memset(auditionPadIsPressed, 0, sizeof(auditionPadIsPressed));
		reassessAllAuditionStatus();
		exitUIMode(UI_MODE_AUDITIONING);
		uiNeedsRendering(this, 0, 0xFFFFFFFF);
	}
}

SoundDrum* InstrumentClipView::createSoundDrum(ModelStackWithNoteRow* modelStack, char const* namePrefix,
                                               std::optional<deluge::SynthType> synthType) {
	String soundName;
	soundName.set(namePrefix);

	// safe since we can't get here without being in a kit
	Kit* kit = getCurrentKit();

	Error error = kit->makeDrumNameUnique(&soundName, 1);
	if (error != Error::NONE) {
doDisplayError:
		display->displayError(error);
		return nullptr;
	}

	void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(SoundDrum));
	if (!memory) {
		error = Error::INSUFFICIENT_RAM;
		goto doDisplayError;
	}

	ParamManagerForTimeline paramManager;
	error = paramManager.setupWithPatching();
	if (error != Error::NONE) {
		delugeDealloc(memory);
		goto doDisplayError;
	}

	Sound::initParams(&paramManager);
	SoundDrum* newDrum = new (memory) SoundDrum();
	if (synthType) {
		newDrum->setupAsNewSynthType(*synthType, modelStack->song, &paramManager);
	}
	else {
		newDrum->setupAsSample(&paramManager);
	}

	modelStack->song->backUpParamManager(newDrum, modelStack->song->getCurrentClip(), &paramManager, true);

	newDrum->drumName = soundName.get();
	newDrum->nameIsDiscardable = true;

	kit->addDrum(newDrum);
	modelStack->getNoteRow()->setDrum(newDrum, kit,
	                                  modelStack); // Sets noteRow->paramManager to newDrum->backedUpParamManager

	kit->beenEdited();

	setSelectedDrum(newDrum); // Does this really need to render?
	return newDrum;
}

bool InstrumentClipView::setUpDrumCreator(ModelStackWithNoteRow* modelStack, bool doRecording) {

	D_PRINTLN("enterDrumCreator");

	// "TEM" means "temp". Actual "REC" name is set in audioRecorder
	if (createSoundDrum(modelStack, doRecording ? "TEM" : "U") == nullptr) {
		return false;
	}

	// This operation targets the new drum, even with Affect Entire on
	if (!soundEditor.setup(getCurrentInstrumentClip(), &menu_item::file0SelectorMenu, 0,
	                       SoundEditor::KitTarget::DRUM)) {
		// The new drum stays in the kit as an ordinary empty drum, but say why the browser didn't open
		display->displayError(Error::UNSPECIFIED);
		return false;
	}
	return true;
}

void InstrumentClipView::enterDrumCreator(ModelStackWithNoteRow* modelStack, bool doRecording) {
	if (!setUpDrumCreator(modelStack, doRecording)) {
		return;
	}

	bool success;
	if (doRecording) {
		success = openUI(&audioRecorder);
		if (success) {
			audioRecorder.process();
		}
	}
	else {
		sampleBrowser.targetRoundRobinSlot =
		    0; // Reset stale slot index — this path bypasses FileSelector::beginSession()

		success = openUI(&sampleBrowser);
		if (success) {
			PadLEDs::skipGreyoutFade(); // Greyout can't be done at same time as horizontal scroll, which is now
			                            // happening probably.
			PadLEDs::sendOutSidebarColoursSoon();
		}
	}

	if (!success) {
		openUI(&soundEditor);
	}
}

ModControllableAudio* InstrumentClipView::getModControllableAudioOrNone() {
	InstrumentClip* clip = getCurrentInstrumentClip();
	auto output = clip->output;
	auto type = output->type;

	switch (type) {
		using enum OutputType;

	case SYNTH:
		return static_cast<SoundInstrument*>(output);
	case KIT: {
		if (getAffectEntire()) {
			return static_cast<ModControllableAudio*>(output->toModControllable());
		}
		// Use the same selected drum as the sound editor when checking shortcut relevance.
		Drum* drum = static_cast<Kit*>(output)->selectedDrum;
		if (drum != nullptr && drum->type == DrumType::SOUND) {
			return static_cast<SoundDrum*>(drum);
		}
		break;
	}
	case MIDI_OUT:
	case CV:
	case AUDIO:
	case NONE:
		break;
	}

	return nullptr;
}

void InstrumentClipView::deleteDrum(SoundDrum* drum) {

	Kit* kit = getCurrentKit();

	kit->removeDrum(drum);

	// Find Drum's NoteRow
	int32_t noteRowIndex;
	NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowForDrum(drum, &noteRowIndex);
	if (noteRow) {

		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

		ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowIndex, noteRow);

		// Give NoteRow another unassigned Drum, or no Drum if there are none
		noteRow->setDrum(kit->getFirstUnassignedDrum(getCurrentInstrumentClip()), kit, modelStackWithNoteRow);

		if (!noteRow->drum) {
			// If NoteRow has no Notes, just delete it - if it's not the last one
			if (noteRow->hasNoNotes() && getCurrentInstrumentClip()->getNumNoteRows() > 1) {
				if (noteRowIndex == 0) {
					getCurrentInstrumentClip()->yScroll--;
				}

				getCurrentInstrumentClip()->deleteNoteRow(modelStack, noteRowIndex);
			}
		}
	}

	// Delete the Drum we came here to delete
	currentSong->deleteBackedUpParamManagersForModControllable(drum);
	currentSong->checkNothingBoundToBaselinesOf(drum, kit);
	void* toDealloc = dynamic_cast<void*>(drum);
	drum->~SoundDrum();
	delugeDealloc(toDealloc);

	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;

	// We should repopulateNoteRowsOnscreen() and everything, but this will only be called just before the UI
	// sessions starts again anyway
}

void InstrumentClipView::someAuditioningHasEnded(bool recalculateLastAuditionedNoteOnScreen) {
	// Try to find another auditioned NoteRow so we can show its name etc
	int32_t i;
	for (i = 0; i < kDisplayHeight; i++) {
		if (auditionPadIsPressed[i]) {
			// Show this note's noteCode, if the noteCode we were showing before is the note we just stopped
			// auditioning
			if (recalculateLastAuditionedNoteOnScreen) {
				drawNoteCode(i);
				lastAuditionedYDisplay = i;
			}
			break;
		}
	}

	// Or, if all auditioning now finished...
	if (i == kDisplayHeight) {
		exitUIMode(UI_MODE_AUDITIONING);
		auditioningSilently = false;

		// check that you're not in automation instrument clip view and holding an automation pad down
		// if not, clear popup's / re-draw screen
		if (!((getCurrentUI() == &automationView) && isUIModeActive(UI_MODE_NOTES_PRESSED))) {
			if (display->haveOLED()) {
				deluge::hid::display::OLED::removePopup();
			}
			else {
				redrawNumericDisplay();
			}
		}
	}
}

void InstrumentClipView::drawNoteCode(uint8_t yDisplay) {
	// Might not want to actually do this...
	if (!getCurrentUI()->toClipMinder()) {
		return;
	}

	if (getCurrentOutputType() != OutputType::KIT) {
		drawActualNoteCode(getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong));
	}
	else {
		InstrumentClip* clip = getCurrentInstrumentClip();
		Kit* thisKit = (Kit*)clip->output;
		if (thisKit->selectedDrum != nullptr) {
			drawDrumName(thisKit->selectedDrum);
		}
	}
}

void InstrumentClipView::drawDrumName(Drum* drum, bool justPopUp) {
	std::string drumName;
	if (drum != nullptr) {
		drumName = drum->getDrumName();
	}
	else {
		drumName = "NONE";
	}

	if (display->haveOLED()) {
		display->popupText(drumName.c_str());
	}
	else {
		bool andAHalf;
		if (drum && (drum->type == DrumType::SOUND)
		    && (display->getEncodedPosFromLeft(99999, drumName.c_str(), &andAHalf) > kNumericDisplayLength)) {
			display->setScrollingText(drumName.c_str(), 0, kInitialFlashTime + kFlashTime);
		}
		else {
			if (justPopUp && currentUIMode != UI_MODE_AUDITIONING) {
				display->displayPopup(drumName.c_str());
			}
			else {
				display->setText(drumName.c_str(), false, 255, true);
			}
		}
	}

	if (drum && drum->type != DrumType::SOUND) {
		if (drum->type == DrumType::MIDI) {
			indicator_leds::blinkLed(IndicatorLED::MIDI, 1, 1);
		}
		else if (drum->type == DrumType::GATE) {
			indicator_leds::blinkLed(IndicatorLED::CV, 1, 1);
		}
	}
}

int32_t InstrumentClipView::setupForEnteringScaleMode(int32_t newRootNote, int32_t yDisplay) {
	// Having got to this function, we have recently calculated the default root note

	uiTimerManager.unsetTimer(TimerName::DEFAULT_ROOT_NOTE);
	int32_t scrollAdjust = 0;
	uint8_t pinAnimationToYDisplay;
	uint8_t pinAnimationToYNote;

	// If user manually selected what root note they want, then we've got it easy!
	if (newRootNote != 2147483647) {
		pinAnimationToYDisplay = yDisplay;
		// This is needed in case we're coming from Keyboard Screen
		pinAnimationToYNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
	}

	// Otherwise, go with the previously calculated default root note
	else {
		newRootNote = defaultRootNote;

		// If there's a root-note (or its octave) currently onscreen, pin animation to that
		for (int32_t i = 0; i < kDisplayHeight; i++) {
			int32_t thisNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(i, currentSong);
			if (isSameNote(newRootNote, thisNote)) {
				pinAnimationToYDisplay = i;
				pinAnimationToYNote = thisNote;
				goto doneLookingForRootNoteOnScreen;
			}
		}

		// Or if there wasn't an instance of the root note onscreen..
		pinAnimationToYDisplay = 2;
		pinAnimationToYNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(pinAnimationToYDisplay, currentSong);
	}

doneLookingForRootNoteOnScreen:

	// Need to figure out the scale first...
	getCurrentInstrumentClip()->inScaleMode = true;
	// Computation to find out what notes in scale
	currentSong->setRootNoteForClipEnteringScaleMode(newRootNote, getCurrentInstrumentClip());

	int32_t yVisual = getCurrentInstrumentClip()->getYVisualFromYNote(pinAnimationToYNote, currentSong);

	int32_t newScroll = yVisual - pinAnimationToYDisplay;

	getCurrentInstrumentClip()->deleteOldDrumNames();

	return newScroll;
}

void InstrumentClipView::enterScaleMode(uint8_t yDisplay) {

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	if (clip->output->type == OutputType::MIDI_OUT
	    && MIDITranspose::controlMethod == MIDITransposeControlMethod::CHROMATIC
	    && ((NonAudioInstrument*)clip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_ENTER_SCALE));
		return;
	}

	int32_t newRootNote;
	if (yDisplay == 255) {
		newRootNote = 2147483647;
	}
	else {
		newRootNote = clip->getYNoteFromYDisplay(yDisplay, currentSong);
	}

	int32_t newScroll = setupForEnteringScaleMode(newRootNote, yDisplay);

	UI* currentUI = getCurrentUI();

	// don't do animation if called from another view (e.g. automation view)
	if (currentUI == this) {
		// See which NoteRows need to animate
		PadLEDs::numAnimatedRows = 0;
		for (int32_t i = 0; i < clip->noteRows.getNumElements(); i++) {
			NoteRow* thisNoteRow = clip->noteRows.getElement(i);
			int32_t yVisualTo = clip->getYVisualFromYNote(thisNoteRow->y, currentSong);
			int32_t yDisplayTo = yVisualTo - newScroll;
			int32_t yDisplayFrom = thisNoteRow->y - clip->yScroll;

			// If this NoteRow is going to end up on-screen or come from on-screen...
			if ((yDisplayTo >= 0 && yDisplayTo < kDisplayHeight)
			    || (yDisplayFrom >= 0 && yDisplayFrom < kDisplayHeight)) {

				ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(thisNoteRow->y, thisNoteRow);

				PadLEDs::animatedRowGoingTo[PadLEDs::numAnimatedRows] = yDisplayTo;
				PadLEDs::animatedRowGoingFrom[PadLEDs::numAnimatedRows] = yDisplayFrom;
				RGB mainColour = clip->getMainColourFromY(thisNoteRow->y, thisNoteRow->getColourOffset(clip));
				RGB tailColour = mainColour.forTail();
				RGB blurColour = mainColour.forBlur();

				thisNoteRow->renderRow(
				    this, mainColour, tailColour, blurColour, PadLEDs::imageStore[PadLEDs::numAnimatedRows],
				    PadLEDs::occupancyMaskStore[PadLEDs::numAnimatedRows], true, modelStackWithNoteRow->getLoopLength(),
				    clip->allowNoteTails(modelStackWithNoteRow), kDisplayWidth, currentSong->xScroll[NAVIGATION_CLIP],
				    currentSong->xZoom[NAVIGATION_CLIP], 0, kDisplayWidth, false, thisNoteRow->locksTakeEffect(clip));
				drawMuteSquare(thisNoteRow, PadLEDs::imageStore[PadLEDs::numAnimatedRows],
				               PadLEDs::occupancyMaskStore[PadLEDs::numAnimatedRows]);
				PadLEDs::numAnimatedRows++;
				if (PadLEDs::numAnimatedRows >= kMaxNumAnimatedRows) {
					break;
				}
			}
		}

		PadLEDs::setupInstrumentClipCollapseAnimation(false);
	}

	clip->yScroll = newScroll;

	if (display->haveOLED()) {
		currentSong->displayCurrentRootNoteAndScaleName();
	}
	else {
		displayCurrentScaleName();
	}

	// And tidy up
	recalculateColours();
	setLedStates();

	// don't do animation if called from another view (e.g. automation view)
	if (currentUI == this) {
		currentUIMode = UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING;
		PadLEDs::recordTransitionBegin(kNoteRowCollapseSpeed);
		PadLEDs::renderNoteRowExpandOrCollapse();
	}

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(SpecificMidiDevice::Hook::HOOK_ON_ENTER_SCALE_MODE);
}

int32_t InstrumentClipView::setupForExitingScaleMode() {

	int32_t scrollAdjust;
	// See if there's a root note onscreen
	bool foundRootNoteOnScreen = false;
	for (int32_t i = 0; i < kDisplayHeight; i++) {
		int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(i, currentSong);
		if (isSameNote(currentSong->key.rootNote, yNote)) {
			scrollAdjust = yNote - i - getCurrentInstrumentClip()->yScroll;
			foundRootNoteOnScreen = true;
			break;
		}
	}

	// Or if there wasn't an instance of the root note onscreen..
	if (!foundRootNoteOnScreen) {
		scrollAdjust =
		    getCurrentInstrumentClip()->getYNoteFromYVisual(getCurrentInstrumentClip()->yScroll + 1, currentSong) - 1
		    - getCurrentInstrumentClip()->yScroll;
	}

	getCurrentInstrumentClip()->inScaleMode = false;

	getCurrentInstrumentClip()->deleteOldDrumNames();

	return scrollAdjust;
}

void InstrumentClipView::exitScaleMode() {

	int32_t scrollAdjust = setupForExitingScaleMode();

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	UI* currentUI = getCurrentUI();
	// don't do animation if called from another view (e.g. automation view)
	if (currentUI == this) {
		// See which NoteRows need to animate
		PadLEDs::numAnimatedRows = 0;
		for (int32_t i = 0; i < clip->noteRows.getNumElements(); i++) {
			NoteRow* thisNoteRow = clip->noteRows.getElement(i);
			int32_t yDisplayTo = thisNoteRow->y - (clip->yScroll + scrollAdjust);
			clip->inScaleMode = true;
			int32_t yDisplayFrom = clip->getYVisualFromYNote(thisNoteRow->y, currentSong) - clip->yScroll;
			clip->inScaleMode = false;

			// If this NoteRow is going to end up on-screen or come from on-screen...
			if ((yDisplayTo >= 0 && yDisplayTo < kDisplayHeight)
			    || (yDisplayFrom >= 0 && yDisplayFrom < kDisplayHeight)) {
				PadLEDs::animatedRowGoingTo[PadLEDs::numAnimatedRows] = yDisplayTo;
				PadLEDs::animatedRowGoingFrom[PadLEDs::numAnimatedRows] = yDisplayFrom;
				RGB mainColour = clip->getMainColourFromY(thisNoteRow->y, thisNoteRow->getColourOffset(clip));
				RGB tailColour = mainColour.forTail();
				RGB blurColour = mainColour.forBlur();

				ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(thisNoteRow->y, thisNoteRow);

				thisNoteRow->renderRow(
				    this, mainColour, tailColour, blurColour, PadLEDs::imageStore[PadLEDs::numAnimatedRows],
				    PadLEDs::occupancyMaskStore[PadLEDs::numAnimatedRows], true, modelStackWithNoteRow->getLoopLength(),
				    clip->allowNoteTails(modelStackWithNoteRow), kDisplayWidth, currentSong->xScroll[NAVIGATION_CLIP],
				    currentSong->xZoom[NAVIGATION_CLIP], 0, kDisplayWidth, false, thisNoteRow->locksTakeEffect(clip));
				drawMuteSquare(thisNoteRow, PadLEDs::imageStore[PadLEDs::numAnimatedRows],
				               PadLEDs::occupancyMaskStore[PadLEDs::numAnimatedRows]);
				PadLEDs::numAnimatedRows++;
				if (PadLEDs::numAnimatedRows >= kMaxNumAnimatedRows) {
					break;
				}
			}
		}
	}

	clip->yScroll += scrollAdjust;

	recalculateColours();
	setLedStates();

	// don't do animation if called from another view (e.g. automation view)
	if (currentUI == this) {
		PadLEDs::setupInstrumentClipCollapseAnimation(false);
		currentUIMode = UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING;
		PadLEDs::recordTransitionBegin(kNoteRowCollapseSpeed);
		PadLEDs::renderNoteRowExpandOrCollapse();
	}

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(SpecificMidiDevice::Hook::HOOK_ON_EXIT_SCALE_MODE);
}

// If called from KeyboardScreen, the newRootNote won't correspond to the yDisplay, and that's ok
void InstrumentClipView::setupChangingOfRootNote(int32_t newRootNote, int32_t yDisplay) {
	int32_t oldYVisual = getYVisualFromYDisplay(yDisplay);
	int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYVisual(oldYVisual, currentSong);
	currentSong->setRootNote(newRootNote, getCurrentInstrumentClip()); // Computation to find out what scale etc

	int32_t newYVisual = getCurrentInstrumentClip()->getYVisualFromYNote(yNote, currentSong);
	int32_t scrollChange = newYVisual - oldYVisual;
	getCurrentInstrumentClip()->yScroll += scrollChange;
}

bool InstrumentClipView::renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                       uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (!image) {
		return true;
	}

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return true;
	}

	int32_t macroColumn = kDisplayWidth;
	bool armed = false;
	for (int32_t i = 0; i < kDisplayHeight; i++) {
		if (whichRows & (1 << i)) {
			if (sessionMacroSidebarActive) {
				// Only long-press Session mode draws macro colours into the mute column.
				armed |= view.renderMacros(macroColumn, i, -1, image, occupancyMask);
			}
			else {
				drawMuteSquare(getCurrentInstrumentClip()->getNoteRowOnScreen(i, currentSong), image[i],
				               occupancyMask[i]);
			}
			drawAuditionSquare(i, image[i]);

			PadLEDs::refreshSidebarOccupancy(image[i], occupancyMask[i]);
		}
	}
	if (armed) {
		view.flashPlayEnable();
	}

	return true;
}

void InstrumentClipView::drawMuteSquare(NoteRow* thisNoteRow, RGB thisImage[], uint8_t thisOccupancyMask[]) {
	RGB& thisColour = thisImage[kDisplayWidth];
	uint8_t* thisOccupancy = &(thisOccupancyMask[kDisplayWidth]);

	// If user assigning MIDI controls and this NoteRow has a command assigned, flash pink
	if (view.midiLearnFlashOn && thisNoteRow && thisNoteRow->drum
	    && thisNoteRow->drum->muteMIDICommand.containsSomething()) {
		thisColour = colours::midi_command;
	}

	else if (thisNoteRow == nullptr || !thisNoteRow->muted) {
		if (thisNoteRow == nullptr && getCurrentOutputType() == OutputType::KIT) {
			thisColour = colours::black;
		}
		else {
			thisColour = menu_item::activeColourMenu.getRGB();
		}
	}
	else {
		thisColour = menu_item::mutedColourMenu.getRGB();
	}

	// If user assigning MIDI controls and has this Clip selected, flash to half brightness
	if (view.midiLearnFlashOn && thisNoteRow != nullptr && view.thingPressedForMidiLearn == MidiLearn::NOTEROW_MUTE
	    && thisNoteRow->drum && &thisNoteRow->drum->muteMIDICommand == view.learnedThing) {
		thisColour = thisColour.dim();
	}

	// Keep the occupancy mask in sync with the final colour, including kit rows with no note row.
	*thisOccupancy = (thisColour == colours::black) ? 0 : 64;
}

bool InstrumentClipView::isRowAuditionedByInstrument(int32_t yDisplay) {
	if (getCurrentOutputType() == OutputType::KIT) {
		NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong);
		if (!noteRow || !noteRow->drum) {
			return false;
		}
		return noteRow->drum->auditioned;
	}
	else {
		int32_t note = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
		return (((MelodicInstrument*)getCurrentOutput())->isNoteAuditioning(note));
	}
}

void InstrumentClipView::drawAuditionSquare(uint8_t yDisplay, RGB thisImage[]) {
	RGB& thisColour = thisImage[kDisplayWidth + 1];

	if (view.midiLearnFlashOn) {
		NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong);

		bool midiCommandAssigned;
		if (getCurrentOutputType() == OutputType::KIT) {
			midiCommandAssigned = (noteRow && noteRow->drum && noteRow->drum->midiInput.containsSomething());
		}
		else {
			midiCommandAssigned = (((MelodicInstrument*)getCurrentOutput())->midiInput.containsSomething());
		}

		// If MIDI command already assigned...
		if (midiCommandAssigned) {
			thisColour = colours::midi_command;
		}

		// Or if not assigned but we're holding it down...
		else {
			bool holdingDown = false;
			if (view.thingPressedForMidiLearn == MidiLearn::INSTRUMENT_INPUT) {
				holdingDown = true;
			}
			else if (view.thingPressedForMidiLearn == MidiLearn::DRUM_INPUT) {
				holdingDown = (&noteRow->drum->midiInput == view.learnedThing);
			}

			if (holdingDown) {
				thisColour = rowColour[yDisplay].dim();
			}
			else {
				goto drawNormally;
			}
		}
	}

	else if ((getRootUI() == &automationView && automationView.inNoteEditor())
	         || (getCurrentUI() == &soundEditor && soundEditor.inNoteRowEditor())) {
		if (noteRowFlashOn && yDisplay == lastAuditionedYDisplay) {
			thisColour = rowColour[yDisplay].forBlur();
		}
		else {
			goto drawNormally;
		}
	}

	// If audition pad pressed...
	else if (auditionPadIsPressed[yDisplay]
	         || (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW && yDisplay == yDisplayOfNewNoteRow)) {
		thisColour = rowColour[yDisplay];
		goto checkIfSelectingRanges;
	}

	else {
drawNormally:

		// Kit - draw "selected Drum"
		if (getCurrentOutputType() == OutputType::KIT) {
			// only turn selected drum off if we're not currently in that UI and affect entire is on
			// we turn it off when affect entire is on because the selected drum is not relevant in that context
			// e.g. if you're in the affect entire menu, you're not editing params for the selected drum
			UI* currentUI = getCurrentUI();
			bool isInstrumentClipView = (currentUI->getUIContextType() == UIType::INSTRUMENT_CLIP);
			if (!isInstrumentClipView && getAffectEntire()) {
				thisColour = colours::black;
				return;
			}

			NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong);
			if (noteRow != nullptr && noteRow->drum != nullptr && noteRow->drum == getCurrentKit()->selectedDrum) {

				int32_t totalColour =
				    (uint16_t)rowColour[yDisplay][0] + rowColour[yDisplay][1] + rowColour[yDisplay][2]; // max 765

				for (int32_t colour = 0; colour < 3; colour++) {
					thisColour[colour] = ((int32_t)rowColour[yDisplay][colour] * (8421504 - 6500000)
					                      + ((int32_t)totalColour * (6500000 >> 5)))
					                     >> 23;
				}
				return;
			}
		}

		// Not kit
		else {

			if (currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED) {
				if (flashDefaultRootNoteOn) {
					int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
					if (isSameNote(yNote, defaultRootNote)) {
						thisColour = rowColour[yDisplay];
						return;
					}
				}
			}
			else {

				{
					// If this is the root note, indicate
					int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
					if (isSameNote(yNote, currentSong->key.rootNote)) {
						thisColour = rowColour[yDisplay];
					}
					else {
						thisColour = colours::black;
					}
				}

checkIfSelectingRanges:
				// If we're selecting ranges...
				if (getCurrentUI() == &sampleBrowser || getCurrentUI() == &audioRecorder
				    || (getCurrentUI() == &soundEditor && soundEditor.getCurrentMenuItem()->isRangeDependent())) {
					int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
					if (soundEditor.isUntransposedNoteWithinRange(yNote)) {
						thisColour = thisColour.transform([](RGB::channel_type channel) {
							return std::clamp<uint32_t>((uint32_t)channel + 30, 0, RGB::channel_max);
						});
					}
				}

				return;
			}
		}
		thisColour = colours::black;
	}
}

void InstrumentClipView::cutAuditionedNotesToOne() {
	uint32_t whichRowsNeedReRendering = 0;

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (yDisplay != lastAuditionedYDisplay && auditionPadIsPressed[yDisplay]) {
			auditionPadIsPressed[yDisplay] = false;

			getCurrentInstrumentClip()->yDisplayNoLongerAuditioning(yDisplay, currentSong);

			whichRowsNeedReRendering |= (1 << yDisplay);
		}
	}
	reassessAllAuditionStatus();
	if (whichRowsNeedReRendering) {
		uiNeedsRendering(this, 0, whichRowsNeedReRendering);
	}
}

static const uint32_t verticalScrollUIModes[] = {
    UI_MODE_NOTES_PRESSED, UI_MODE_AUDITIONING, UI_MODE_RECORD_COUNT_IN, UI_MODE_DRAGGING_KIT_NOTEROW, 0,
};

ActionResult InstrumentClipView::verticalEncoderAction(int32_t offset, bool inCardRoutine) {

	exitedShortcutOverview = true;
	if (inCardRoutine && !allowSomeUserActionsEvenWhenInCardRoutine) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE; // Allow sometimes.
	}

	bool inNoteRowEditor = getCurrentUI() == &soundEditor && soundEditor.inNoteRowEditor();

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	// If horizontal encoder button pressed, rotate notes within octave
	if (Buttons::isButtonPressed(deluge::hid::button::X_ENC)) {
		if (getCurrentOutputType() != OutputType::KIT) {
			commandTransposeScreen(offset, Buttons::isButtonPressed(hid::button::Y_ENC));
			return ActionResult::DEALT_WITH;
		}
	}

	// If encoder button pressed
	else if (Buttons::isButtonPressed(deluge::hid::button::Y_ENC)) {
		// User may be trying to move a noteCode...
		if (isUIModeActiveExclusively(UI_MODE_AUDITIONING)) {
			commandEuclidean(offset);
		}

		// Or note repeat...
		else if (isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)
		         || (inNoteRowEditor && isUIModeActive(UI_MODE_NOTES_PRESSED))) {
			editNoteRepeat(offset);
		}

		// If user not wanting to move a noteCode, they want to transpose the key
		else if (!currentUIMode && getCurrentOutputType() != OutputType::KIT) {
			return commandTransposeKey(offset, inCardRoutine);
		}
	}

	// Or, if shift key is pressed
	// no colour shifting in note row editor
	else if (Buttons::isShiftButtonPressed() && !inNoteRowEditor) {
		// Holding note(s) in a scale-mode clip: move them by a semitone, which may leave the scale
		if (isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED) && getCurrentOutputType() != OutputType::KIT
		    && getCurrentInstrumentClip()->isScaleModeClip()) {
			nudgeHeldNotesBySemitone(offset);
		}
		else {
			commandShiftColour(offset);
		}
	}

	// If neither button is pressed, we'll do vertical scrolling
	else {
		if (isUIModeWithinRange(verticalScrollUIModes)) {
			if (!shouldIgnoreVerticalScrollKnobActionIfNotAlsoPressedForThisNotePress
			    || (!isUIModeActive(UI_MODE_NOTES_PRESSED) && !isUIModeActive(UI_MODE_AUDITIONING))) {
				bool draggingNoteRow = (isUIModeActive(UI_MODE_DRAGGING_KIT_NOTEROW));
				return scrollVertical(offset, inCardRoutine, draggingNoteRow, modelStack);
			}
		}
	}

	return ActionResult::DEALT_WITH;
}

// Hold note pad(s) + SHIFT + turn the vertical encoder in a scale-mode clip: move the held notes by a semitone, onto
// a row outside the scale (an accidental) if need be. Does nothing if any note couldn't move.
void InstrumentClipView::nudgeHeldNotesBySemitone(int32_t offset) {
	offset = std::clamp<int32_t>(offset, -1, 1);
	if (!offset) {
		return;
	}

	InstrumentClip* clip = getCurrentInstrumentClip();
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	// Check every note can move before touching anything. Presses on squares with several notes can't be moved.
	int32_t destYNotes[kEditPadPressBufferSize];
	for (int32_t i = 0; i < kEditPadPressBufferSize; i++) {
		if (!editPadPresses[i].isActive) {
			continue;
		}
		if (editPadPresses[i].isBlurredSquare || !editPadPresses[i].deleteOnScroll) {
			return;
		}
		NoteRow* sourceRow = accidentalRows.noteRowForPress(editPadPresses[i]);
		if (!sourceRow) {
			return;
		}
		int32_t destY = sourceRow->y + offset;
		if (destY < 0 || destY >= 128) {
			return;
		}
		destYNotes[i] = destY;

		// Would the note collide with one on the destination row?
		NoteRow* destRow = clip->getNoteRowForYNote(destY);
		if (destRow && destRow->notes.getNumElements()) {
			int32_t loopLength = destRow->loopLengthIfIndependent ? destRow->loopLengthIfIndependent : clip->loopLength;
			int32_t pos = editPadPresses[i].intendedPos;
			int32_t iLeft = destRow->notes.search(pos + 1, GREATER_OR_EQUAL) - 1;
			bool wrapping = (iLeft == -1);
			if (wrapping) {
				iLeft = destRow->notes.getNumElements() - 1;
			}
			Note* noteLeft = destRow->notes.getElement(iLeft);
			int32_t noteLeftEnd = noteLeft->pos + noteLeft->length;
			if (wrapping) {
				noteLeftEnd -= loopLength;
			}
			if (noteLeftEnd > pos) {
				return;
			}
		}
	}

	// Stop auditioning the old pitches
	for (int32_t i = 0; i < kEditPadPressBufferSize; i++) {
		if (editPadPresses[i].isActive) {
			uint8_t yDisplay = editPadPresses[i].yDisplay;
			if (lastAuditionedVelocityOnScreen[yDisplay] != 255) {
				sendAuditionNote(false, yDisplay, 127, 0);
				lastAuditionedVelocityOnScreen[yDisplay] = 255;
			}
		}
	}

	scrollVertical_grabNotesPressed(modelStack, clip);

	int32_t lastDestY = -1;
	for (int32_t i = 0; i < kEditPadPressBufferSize; i++) {
		if (editPadPresses[i].isActive) {
			int32_t destY = destYNotes[i];
			bool underPad = (destY == clip->getYNoteFromYDisplay(editPadPresses[i].yDisplay, currentSong));
			editPadPresses[i].yNoteOverride = underPad ? std::nullopt : std::optional(static_cast<int16_t>(destY));
			lastDestY = destY;
		}
	}

	scrollVertical_placeNotesPressed(modelStack, clip, false, true);

	for (int32_t i = 0; i < kEditPadPressBufferSize; i++) {
		if (editPadPresses[i].isActive) {
			reassessAuditionStatus(editPadPresses[i].yDisplay);
		}
	}

	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	if (lastDestY >= 0) {
		drawActualNoteCode(lastDestY);
	}
}

ActionResult InstrumentClipView::commandTransposeKey(int32_t offset, bool inCardRoutine) {
	if (inCardRoutine) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	InstrumentClip* clip = getCurrentInstrumentClip();
	auto nudge_type = Buttons::isShiftButtonPressed() ? VerticalNudgeType::ROW : VerticalNudgeType::OCTAVE;
	clip->nudgeNotesVertically(offset, nudge_type, modelStack);

	if (display->haveOLED()) {
		DEF_STACK_STRING_BUF(buffer, 40);
		buffer.append(offset < 0 ? "--" : "++");

		if (nudge_type == VerticalNudgeType::ROW) {
			// int32_t note = clip->getYNoteFromYDisplay(0, currentSong);
			if (getCurrentInstrumentClip()->inScaleMode) {
				buffer.append("INTERVAL");
			}
			else {
				buffer.append("SEMITONE");
			}
		}
		else {
			buffer.append("OCTAVE");
		}
		char top_note[7];
		char bottom_note[7];
		InstrumentClip* clip = getCurrentInstrumentClip(); // so we can account for the scale
		int32_t top_note_code = clip->getYNoteFromYDisplay(7, currentSong);
		int32_t bottom_note_code = clip->getYNoteFromYDisplay(0, currentSong);
		noteCodeToString(top_note_code, top_note, nullptr, true, useSharpsForNoteNames());
		noteCodeToString(bottom_note_code, bottom_note, nullptr, true, useSharpsForNoteNames());
		buffer.append(" ");
		if (nudge_type == VerticalNudgeType::OCTAVE
		    || (nudge_type == VerticalNudgeType::ROW && strlen(bottom_note) == 2)) {
			// Add padding to keep things more stable with the note switching between natural and flat,
			// or just to keep things spaced out a bit more
			buffer.append(" ");
		}
		buffer.append(bottom_note);
		buffer.append(":");
		buffer.append(top_note);
		static_cast<deluge::hid::display::OLED*>(display)->displayNotification(buffer, std::nullopt);
	}

	actionLogger.deleteAllLogs(); // Can't undo past this

	recalculateColours();
	uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0xFFFFFFFF);

	return ActionResult::DEALT_WITH;
}

void InstrumentClipView::commandTransposeScreen(int32_t offset, bool inOctave) {
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	InstrumentClip* clip = getCurrentInstrumentClip();

	// Calculate horizontal bounds of current screen
	int32_t xScroll = currentSong->xScroll[NAVIGATION_CLIP];
	uint32_t xZoom = currentSong->xZoom[NAVIGATION_CLIP];
	int32_t screenStartPos = xScroll;
	int32_t screenEndPos = xScroll + (xZoom * kDisplayWidth);
	if (getBarPageLayout(xZoom).active()) {
		// Bar by bar, the screen is the page holding xScroll, up to the bar's end.
		screenStartPos = getPosFromSquare(0);
		screenEndPos = getPosFromSquare(kDisplayWidth);
	}

	auto num_note_rows = clip->getNumNoteRows();

	// A row only moves if it has at least one note on the current screen.
	auto rowHasNoteOnScreen = [&](NoteRow* noteRow) {
		for (int32_t i = 0; i < noteRow->notes.getNumElements(); i++) {
			Note* note = noteRow->notes.getElement(i);
			if (note->pos >= screenStartPos && note->pos < screenEndPos) {
				return true;
			}
		}
		return false;
	};

	// Where a row goes. An accidental keeps its place relative to the in-scale row it is displayed on, instead of
	// snapping into the scale.
	auto destYNoteFor = [&](int32_t yNote) {
		int32_t anchor = clip->getDisplayAnchorYNote(yNote, currentSong);
		return currentSong->incrementYNoteInKey(anchor, offset, inOctave, clip->inScaleMode) + (yNote - anchor);
	};

	// Reject the whole transpose if it would push any note out of the playable range, matching the
	// limit that vertical scrolling and key transposition enforce. It's all-or-nothing so that the
	// intervals between the moved notes are preserved. Do this before touching anything, since the
	// collection pass below already steals MPE data.
	for (int32_t index = 0; index < num_note_rows; index++) {
		NoteRow* noteRow = clip->noteRows.getElement(index);
		if (!noteRow || noteRow->hasNoNotes()) {
			continue;
		}
		int32_t currentYNote = noteRow->y;
		int32_t destYNote = destYNoteFor(currentYNote);
		if (destYNote == currentYNote) {
			continue;
		}
		// Rows can move in either direction regardless of `offset` - keeping within the octave wraps
		// some of them the other way - so ask about the direction this row is actually travelling.
		if (rowHasNoteOnScreen(noteRow) && !clip->isScrollWithinRange(destYNote - currentYNote, destYNote)) {
			return;
		}
	}

	// Collect all notes from visible rows that need to be moved
	struct NoteToMove {
		int32_t sourceYNote;
		int32_t destYNote;
		int32_t pos;
		int32_t length;
		uint8_t velocity;
		uint8_t lift;
		uint8_t probability;
		Iterance iterance;
		uint8_t fill;
		uint16_t lockSet;
		StolenParamNodes stolenMPE[kNumExpressionDimensions]{0};
	};

	std::vector<NoteToMove> notesToMove;
	// allocate enough to probably not need to expand if there's lots of notes
	notesToMove.reserve(100);
	// First pass: collect all notes from visible rows within screen bounds
	Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);

	for (int32_t index = 0; index < num_note_rows; index++) {
		NoteRow* noteRow = clip->noteRows.getElement(index);
		ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRow->y, noteRow);

		if (noteRow && !noteRow->hasNoNotes()) {
			int32_t currentYNote = noteRow->y;
			// what if it's not in key?
			auto destYNote = destYNoteFor(currentYNote);
			D_PRINTLN("Moving note from row %i to %i", currentYNote, destYNote);

			// Skip if note would stay in same row
			if (destYNote == currentYNote) {
				continue;
			}

			// Collect only notes that are within the current horizontal screen position
			for (int32_t i = 0; i < noteRow->notes.getNumElements(); i++) {
				Note* note = noteRow->notes.getElement(i);

				// Check if note is within screen bounds
				if (note->pos >= screenStartPos && note->pos < screenEndPos) {
					NoteToMove ntm;
					ntm.sourceYNote = currentYNote;
					ntm.destYNote = destYNote;
					ntm.pos = note->pos;
					ntm.length = note->length;
					ntm.velocity = note->velocity;
					ntm.lift = note->lift;
					ntm.probability = note->probability;
					ntm.iterance = note->iterance;
					ntm.fill = note->fill;
					ntm.lockSet = note->lockSet;

					// Steal expression/MPE parameter data
					ParamCollectionSummary* mpeParamsSummary = noteRow->paramManager.getExpressionParamSetSummary();
					ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;
					if (mpeParams) {
						int32_t distanceToNextNote = noteRow->getDistanceToNextNote(note->pos, modelStackWithNoteRow);
						int32_t loopLength = modelStackWithNoteRow->getLoopLength();
						ModelStackWithParamCollection* modelStackWithParamCollection =
						    modelStackWithNoteRow->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(
						        mpeParams, mpeParamsSummary);

						for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
							AutoParam* param = &mpeParams->params[m];
							ModelStackWithAutoParam* modelStackWithAutoParam =
							    modelStackWithParamCollection->addAutoParam(m, param);

							param->stealNodes(modelStackWithAutoParam, note->pos, distanceToNextNote, loopLength,
							                  action, &ntm.stolenMPE[m]);
						}
					}

					notesToMove.push_back(ntm);
				}
			}
		}
	}

	// Second pass: delete all source notes (from screen positions). Can't do it safely while iterating
	for (const auto& ntm : notesToMove) {
		ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowForYNote(ntm.sourceYNote, modelStack);
		NoteRow* sourceRow = modelStackWithNoteRow->getNoteRowAllowNull();
		if (sourceRow) {
			sourceRow->deleteNoteByPos(modelStackWithNoteRow, ntm.pos, action);
		}
	}

	// Third pass: add notes to destination rows
	for (auto& ntm : notesToMove) {
		// Get or create destination row
		ModelStackWithNoteRow* destModelStack = clip->getOrCreateNoteRowForYNote(ntm.destYNote, modelStack);
		if (destModelStack) {
			NoteRow* destRow = destModelStack->getNoteRowAllowNull();
			if (destRow) {
				// Use attemptNoteAdd like scrollVertical_placeNotesPressed does
				bool success = destRow->attemptNoteAdd(ntm.pos, ntm.length, ntm.velocity, ntm.probability, ntm.iterance,
				                                       ntm.fill, destModelStack, action, ntm.lockSet);

				if (success) {
					// Check if there are any MPE nodes to restore
					int32_t anyActualNodes = 0;
					for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
						anyActualNodes += ntm.stolenMPE[m].num;
					}

					if (anyActualNodes) {
						// Ensure expression param set exists
						destRow->paramManager.ensureExpressionParamSetExists(false);
					}

					ParamCollectionSummary* mpeParamsSummary = destRow->paramManager.getExpressionParamSetSummary();
					ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;

					if (mpeParams) {
						ModelStackWithParamCollection* modelStackWithParamCollection =
						    destModelStack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(
						        mpeParams, mpeParamsSummary);

						int32_t distanceToNextNote = destRow->getDistanceToNextNote(ntm.pos, destModelStack);
						int32_t loopLength = destModelStack->getLoopLength();

						for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
							AutoParam* param = &mpeParams->params[m];
							ModelStackWithAutoParam* modelStackWithAutoParam =
							    modelStackWithParamCollection->addAutoParam(m, param);

							param->insertStolenNodes(modelStackWithAutoParam, ntm.pos, distanceToNextNote, loopLength,
							                         action, &ntm.stolenMPE[m]);
						}
					}
				}
			}
		}
	}

	// insertStolenNodes() copies the nodes, so the stolen arrays are ours to free - including for any note that
	// couldn't be placed
	for (NoteToMove& ntm : notesToMove) {
		for (StolenParamNodes& stolen : ntm.stolenMPE) {
			if (stolen.num) {
				delugeDealloc(stolen.nodes);
			}
		}
	}

	recalculateColours();
	uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0xFFFFFFFF);
}

void InstrumentClipView::commandShiftColour(int32_t offset) {
	uint32_t whichRowsToRender = 0;

	// If NoteRow(s) auditioned, shift its colour (Kits only)
	if (isUIModeActive(UI_MODE_AUDITIONING)) {
		editedAnyPerNoteRowStuffSinceAuditioningBegan = true;
		if (!shouldIgnoreVerticalScrollKnobActionIfNotAlsoPressedForThisNotePress) {
			if (getCurrentOutputType() != OutputType::KIT) {
				goto shiftAllColour;
			}

			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

			for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
				if (auditionPadIsPressed[yDisplay]) {
					ModelStackWithNoteRow* modelStackWithNoteRow =
					    getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, modelStack);
					NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();
					if (noteRow) { // This is fine. If we were in Kit mode, we could only be auditioning if
						           // there was a NoteRow already
						noteRow->colourOffset += offset;
						if (noteRow->colourOffset >= 72) {
							noteRow->colourOffset -= 72;
						}
						if (noteRow->colourOffset < 0) {
							noteRow->colourOffset += 72;
						}
						recalculateColour(yDisplay);
						whichRowsToRender |= (1 << yDisplay);
					}
				}
			}
		}
	}

	// Otherwise, adjust whole colour spectrum
	else if (currentUIMode == UI_MODE_NONE) {
shiftAllColour:
		getCurrentInstrumentClip()->colourOffset += offset;
		recalculateColours();
		whichRowsToRender = 0xFFFFFFFF;
	}

	if (whichRowsToRender) {
		uiNeedsRendering(getRootUI(), whichRowsToRender, whichRowsToRender);
	}
}

static const uint32_t noteNudgeUIModes[] = {UI_MODE_NOTES_PRESSED, UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON, 0};

ActionResult InstrumentClipView::horizontalEncoderAction(int32_t offset) {
	exitedShortcutOverview = true;
	uiNeedsRendering(this);
	if (sdRoutineLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE; // Just be safe - maybe not necessary
	}

	// If holding down notes
	if (isUIModeActive(UI_MODE_NOTES_PRESSED)) {

		if (!Buttons::isShiftButtonPressed()) {

			// If nothing else held down, adjust velocity
			if (isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)) {
				if (!shouldIgnoreHorizontalScrollKnobActionIfNotAlsoPressedForThisNotePress) {
					adjustVelocity(offset);
				}
			}

			// Or, if horizontal encoder held down, nudge note
			else if (isUIModeActive(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)
			         && isUIModeWithinRange(noteNudgeUIModes)) {
				nudgeNotes(offset);
			}
		}
		return ActionResult::DEALT_WITH;
	}

	// Auditioning but not holding down <> encoder - edit length of just one row
	else if (isUIModeActiveExclusively(UI_MODE_AUDITIONING)) {
		editNoteRowLength(offset);
		return ActionResult::DEALT_WITH;
	}

	// Auditioning *and* holding down <> encoder - rotate/shift just one row
	else if (isUIModeActiveExclusively(UI_MODE_AUDITIONING | UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)) {
		rotateNoteRowHorizontally(offset);
		return ActionResult::DEALT_WITH;
	}

	// Or, let parent deal with it
	else {
		return ClipView::horizontalEncoderAction(offset);
	}
}

void InstrumentClipView::editNoteRowLength(int32_t offset) {
	if (!shouldIgnoreHorizontalScrollKnobActionIfNotAlsoPressedForThisNotePress) {
wantToEditNoteRowLength:
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		ModelStackWithNoteRow* modelStackWithNoteRow =
		    getOrCreateNoteRowForYDisplay(modelStack, lastAuditionedYDisplay);

		editNoteRowLength(modelStackWithNoteRow, offset, lastAuditionedYDisplay);
		editedAnyPerNoteRowStuffSinceAuditioningBegan = true;
	}

	// Unlike for all other cases where we protect against the user accidentally turning the encoder more after
	// releasing their press on it, for this edit-NoteRow-length action, because it's a related action, it's
	// quite likely that the user actually will want to do it after the yes-pressed-encoder-down action, which
	// is "rotate/shift notes in row". So, we have a 250ms timeout for this one.
	else if ((uint32_t)(AudioEngine::audioSampleTimer - timeHorizontalKnobLastReleased) >= 250 * 44) {
		shouldIgnoreHorizontalScrollKnobActionIfNotAlsoPressedForThisNotePress = false;
		goto wantToEditNoteRowLength;
	}
}

void InstrumentClipView::rotateNoteRowHorizontally(int32_t offset) {
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	ModelStackWithNoteRow* modelStackWithNoteRow =
	    ((InstrumentClip*)modelStack->getTimelineCounter())
	        ->getNoteRowOnScreen(lastAuditionedYDisplay, modelStack); // Don't create

	rotateNoteRowHorizontally(modelStackWithNoteRow, offset, lastAuditionedYDisplay, true);
	// So don't accidentally shorten row after
	shouldIgnoreHorizontalScrollKnobActionIfNotAlsoPressedForThisNotePress = true;
	editedAnyPerNoteRowStuffSinceAuditioningBegan = true;
}

void InstrumentClipView::tempoEncoderAction(int8_t offset, bool encoderButtonPressed, bool shiftButtonPressed) {
	exitedShortcutOverview = true;
	auto quantizeType = encoderButtonPressed ? NudgeMode::QUANTIZE_ALL : NudgeMode::QUANTIZE;
	if (isUIModeActive(UI_MODE_QUANTIZE)) {
		commandQuantizeNotes(offset, quantizeType);
	}
	else if (isUIModeActive(UI_MODE_AUDITIONING)
	         && runtimeFeatureSettings.get(RuntimeFeatureSettingType::Quantize)
	                == RuntimeFeatureStateToggle::On) { // quantize
		commandStartQuantize(offset, quantizeType);
	}
	else {
		playbackHandler.tempoEncoderAction(offset, encoderButtonPressed, shiftButtonPressed);
	}
}

void appendQuantizeMode(StringBuf& text, int8_t direction, NudgeMode mode) {
	switch (mode) {
	case NudgeMode::QUANTIZE:
		if (direction >= 0) {
			text.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_QUANTIZE));
		}
		else {
			text.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_HUMANIZE));
		}
		break;
	case NudgeMode::QUANTIZE_ALL:
		if (direction >= 0) {
			text.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_QUANTIZE_ALL));
		}
		else {
			text.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_HUMANIZE_ALL));
		}
		break;
	}
}

void InstrumentClipView::commandStartQuantize(int8_t offset, NudgeMode mode) {
	auditioningSilently = true;
	reassessAllAuditionStatus();
	enterUIMode(UI_MODE_QUANTIZE);
	quantizeAmount = 0;
	DEF_STACK_STRING_BUF(text, 30);
	appendQuantizeMode(text, offset, mode);
	display->popupText(text.c_str(), PopupType::QUANTIZE);
}

ActionResult InstrumentClipView::commandStopQuantize(int32_t y) {
	ActionResult res;
	// Automation View owns the audition release even if a shortcut changed its editor.
	if (getRootUI() == &automationView) {
		InstrumentClip* clip = getCurrentInstrumentClip();
		Output* output = clip->output;
		OutputType outputType = output->type;
		res = automationView.auditionPadAction(clip, output, outputType, y, 0, true);
	}
	else {
		res = auditionPadAction(0, y, true);
	}
	if (res != ActionResult::DEALT_WITH) {
		return res;
	}
	if (!getNumNoteRowsAuditioning()) {
		// No pads pressed, can actually stop quantizing
		if (display->hasPopupOfType(PopupType::QUANTIZE)) {
			display->cancelPopup();
		}
		exitUIMode(UI_MODE_QUANTIZE);
	}
	return ActionResult::DEALT_WITH;
	;
}

void InstrumentClipView::commandQuantizeNotes(int8_t offset, NudgeMode nudgeMode) {
	shouldIgnoreHorizontalScrollKnobActionIfNotAlsoPressedForThisNotePress = true;

	int32_t squareSize = getPosFromSquare(1) - getPosFromSquare(0);

	if (quantizeAmount >= kQuantizationPrecision && offset > 0) {
		return;
	}
	if (quantizeAmount <= -kQuantizationPrecision && offset < 0) {
		return;
	}
	quantizeAmount += offset;
	if (quantizeAmount >= kQuantizationPrecision) {
		quantizeAmount = kQuantizationPrecision;
	}
	if (quantizeAmount <= -kQuantizationPrecision) {
		quantizeAmount = -kQuantizationPrecision;
	}

	if (display->haveOLED()) {
		DEF_STACK_STRING_BUF(text, 24);
		appendQuantizeMode(text, quantizeAmount, nudgeMode);
		text.append(" ");
		text.appendInt(abs(quantizeAmount * 10));
		text.append("%");
		display->popupText(text.c_str(), PopupType::QUANTIZE);
	}
	else {
		DEF_STACK_STRING_BUF(text, 6);
		// Put A in front for QUANTIZE ALL if there's space for it.
		if (nudgeMode == NudgeMode::QUANTIZE_ALL && quantizeAmount > -10) {
			text.append("A");
		}
		text.appendInt(quantizeAmount * 10); // Negative means humanize
		display->popupText(text.c_str(), PopupType::QUANTIZE);
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	InstrumentClip* currentClip = getCurrentInstrumentClip();

	// If the previous action was a note nudge, it was probably a previous quantization iteration. Replace it with
	// this quantization operation by first reverting it and then re-quantizing.
	Action* lastAction = actionLogger.firstAction[BEFORE];
	if (lastAction && lastAction->type == ActionType::NOTE_NUDGE && lastAction->openForAdditions) {
		actionLogger.undoJustOneConsequencePerNoteRow(modelStack->toWithSong());
	}

	// Get the action in to which we should back up the current state
	Action* action = actionLogger.getNewAction(ActionType::NOTE_NUDGE, ActionAddition::ALLOWED);
	if (action) {
		// XXX(sapphire): the old QUANTIZE_ALL code used quantizeAmount here instead, but I don't think anything
		// reads this so it's probably fine?
		action->offset = offset;
	}

	bool quantizeAll{false};
	uint32_t nRows{0};

	switch (nudgeMode) {
	case NudgeMode::QUANTIZE:
		nRows = kDisplayHeight;
		quantizeAll = false;
		break;
	case NudgeMode::QUANTIZE_ALL:
		nRows = currentClip->noteRows.getNumElements();
		quantizeAll = true;
		break;
	default:
		break;
	}

	uint32_t rowUpdateMask = 0;

	for (int32_t i = 0; i < nRows; ++i) {
		ModelStackWithNoteRow* modelStackWithNoteRow;
		NoteRow* thisNoteRow{nullptr};
		if (quantizeAll) {
			thisNoteRow = currentClip->noteRows.getElement(i);
			if (thisNoteRow == nullptr) {
				// Note row missing
				continue;
			}
			uint32_t noteRowId = currentClip->getNoteRowId(thisNoteRow, i);
			modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, thisNoteRow);

			// If the note row being quantized is on screen, mark the row as dirty
			if (currentClip->yScroll <= thisNoteRow->y && thisNoteRow->y <= currentClip->yScroll + kDisplayHeight) {
				rowUpdateMask |= 1 << (thisNoteRow->y - currentClip->yScroll);
			}
		}
		else {
			if (!auditionPadIsPressed[i]) {
				// Do not quantize rows the user hasn't asked for
				continue;
			}
			modelStackWithNoteRow = currentClip->getNoteRowOnScreen(i, modelStack);
			if (modelStackWithNoteRow == nullptr) {
				// No note row here, no need to quantize
				continue;
			}
			thisNoteRow = modelStackWithNoteRow->getNoteRowAllowNull();
			if (thisNoteRow == nullptr) {
				continue;
			}

			// We're going to quanitize this row, so mark it dirty
			rowUpdateMask |= 1 << i;
		}

		if (thisNoteRow->hasNoNotes()) {
			// Nothing to do, no notes in this row
			continue;
		}

		if (action != nullptr) {
			action->recordNoteArrayChangeDefinitely(currentClip, modelStackWithNoteRow->noteRowId, &thisNoteRow->notes,
			                                        false);
		}

		thisNoteRow->quantize(modelStackWithNoteRow, squareSize, quantizeAmount);
	}

	// root UI in case called from automation note editor
	uiNeedsRendering(getCurrentUI(), rowUpdateMask, 0);

	if (playbackHandler.isEitherClockActive() && currentClip->isActiveOnOutput()) {
		currentClip->expectEvent();
		currentClip->reGetParameterAutomation(modelStack);
	}

	editedAnyPerNoteRowStuffSinceAuditioningBegan = true;
}

// Supply offset as 0 to just popup number, not change anything
int32_t InstrumentClipView::editNoteRepeat(int32_t offset, bool displayValue) {

	if (displayValue) {
		shouldIgnoreVerticalScrollKnobActionIfNotAlsoPressedForThisNotePress = true;
	}
	auto targets = get_note_edit_targets();
	EditPadPress* selected = nullptr;
	for (auto& target : targets) {
		if (target.isActive) {
			if (selected) {
				return 0; // As with the shortcut, repeats require a single selected square.
			}
			selected = &target;
		}
	}
	if (!selected) {
		return 0;
	}
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	InstrumentClip* currentClip = (InstrumentClip*)modelStack->getTimelineCounter();

	ModelStackWithNoteRow* modelStackWithNoteRow = get_note_edit_row(modelStack, *selected);

	int32_t square = displayValue && numEditPadPresses ? selected->xDisplay : getSquareFromPos(selected->intendedPos);
	int32_t squareStart = getPosFromSquare(square);
	int32_t squareWidth = getSquareWidth(square, modelStackWithNoteRow->getLoopLength());

	int32_t searchTerms[2];
	searchTerms[0] = squareStart;
	searchTerms[1] = squareStart + squareWidth;
	int32_t resultingIndexes[2];
	modelStackWithNoteRow->getNoteRow()->notes.searchDual(searchTerms, resultingIndexes);

	int32_t oldNumNotes = resultingIndexes[1] - resultingIndexes[0];
	int32_t newNumNotes = oldNumNotes + offset;

	// If "just displaying not editing" or unable to move any further, just display and get out
	if (!offset || newNumNotes < 1 || newNumNotes > squareWidth) {
		newNumNotes = oldNumNotes; // And just output that below without editing
	}

	else {
		selected->deleteOnDepress = false;

		// See if we can do a "secret UNDO".
		Action* lastAction = actionLogger.firstAction[BEFORE];
		if (offset && lastAction && lastAction->type == ActionType::NOTE_REPEAT_EDIT && lastAction->openForAdditions
		    && lastAction->offset == -offset) {
			actionLogger.undoJustOneConsequencePerNoteRow(
			    modelStack->toWithSong()); // Only ok because we're not going to use the
			                               // ModelStackWithTimelineCounter or with any more stuff again here.
		}

		else {
			Action* action = actionLogger.getNewAction(ActionType::NOTE_REPEAT_EDIT, ActionAddition::ALLOWED);
			if (action) {
				action->offset = offset;
			}

			modelStackWithNoteRow->getNoteRow()->editNoteRepeatAcrossAllScreens(
			    squareStart, squareWidth, modelStackWithNoteRow, action, currentClip->getWrapEditLevel(), newNumNotes);
			D_PRINTLN("did actual note repeat edit");
		}

		// use current UI because this might be called from automation view note editor
		uiNeedsRendering(getCurrentUI(), 0xFFFFFFFF, 0);
		currentClip->expectEvent();
	}

	// Rebuild the selection from the result, including after a reverse turn restores
	// an earlier pattern. A single note must stop being a blurred square so Position
	// and Pitch can edit it again without requiring another pad press.
	modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	modelStackWithNoteRow = get_note_edit_row(modelStack, *selected);
	auto* row = modelStackWithNoteRow->getNoteRowAllowNull();
	if (row) {
		row->notes.searchDual(searchTerms, resultingIndexes);
		newNumNotes = resultingIndexes[1] - resultingIndexes[0];
		if (newNumNotes > 0) {
			auto* firstNote = row->notes.getElement(resultingIndexes[0]);
			selected->isBlurredSquare = newNumNotes > 1;
			selected->intendedPos = selected->isBlurredSquare ? squareStart : firstNote->pos;
			selected->intendedLength = selected->isBlurredSquare ? squareWidth : firstNote->length;
			selected->intendedVelocity = firstNote->getVelocity();
			selected->intendedProbability = firstNote->getProbability();
			selected->intendedIterance = firstNote->getIterance();
			selected->intendedFill = firstNote->getFill();
		}
	}

	if (!displayValue) {
		return newNumNotes;
	}
	if (display->haveOLED()) {
		char buffer[20];
		strcpy(buffer, "Note repeats: ");
		intToString(newNumNotes, buffer + strlen(buffer));
		display->popupTextTemporary(buffer);
	}
	else {
		char buffer[12];
		intToString(newNumNotes, buffer);
		display->displayPopup(buffer, 0, true);
	}
	return newNumNotes;
}

// Sets the knobs' region over the notes held at a pad after a nudge, which moved the held note (the one at notePos, if
// any) and none of the pad's others: from the leftmost of the notes starting in the pad's square, and the held note,
// which the nudge can move out of the square, to the rightmost one's end.
void InstrumentClipView::setModRegionForNudgedNotes(ModelStackWithNoteRow* modelStack, int32_t xDisplay,
                                                    int32_t notePos) {
	NoteRow* noteRow = modelStack->getNoteRow();
	const int32_t rowLength = modelStack->getLoopLength();
	const int32_t squareStart = getPosFromSquare(xDisplay);
	const int32_t squareWidth = getSquareWidth(xDisplay, rowLength);

	// The notes' starts and ends, from the square's start
	int32_t regionStart = std::numeric_limits<int32_t>::max();
	int32_t regionEnd = std::numeric_limits<int32_t>::min();
	auto take = [&](Note* note, int32_t start) {
		regionStart = std::min(regionStart, start);
		regionEnd = std::max(regionEnd, start + note->getLength());
	};
	for (int32_t i = noteRow->notes.search(squareStart, GREATER_OR_EQUAL); i < noteRow->notes.getNumElements(); i++) {
		Note* note = noteRow->notes.getElement(i);
		if (note->pos >= squareStart + squareWidth) {
			break;
		}
		take(note, note->pos - squareStart);
	}
	Note* held = noteRow->notes.getElement(noteRow->notes.search(notePos, GREATER_OR_EQUAL));
	if (held != nullptr && held->pos == notePos) {
		// Outside the square, on whichever side of it is nearer, round the row
		int32_t start = notePos - squareStart;
		if (start < 0) {
			start += rowLength;
		}
		if (start >= squareWidth && start - squareWidth > rowLength - start) {
			start -= rowLength;
		}
		take(held, start);
	}

	if (regionStart > regionEnd) {
		view.setModRegion();
		return;
	}
	int32_t pos = squareStart + regionStart;
	if (pos < 0) {
		pos += rowLength;
	}
	else if (pos >= rowLength) {
		pos -= rowLength;
	}
	view.setModRegion(pos, regionEnd - regionStart, modelStack->noteRowId, rowLength);
}

// GCC doesn't like the MODEL_STACK_MAX_SIZE on the stack
#pragma GCC push
#pragma GCC diagnostic ignored "-Wstack-usage="

// Supply offset as 0 to just popup number, not change anything
void InstrumentClipView::nudgeNotes(int32_t offset, bool displayValue, int32_t* value) {
	// moveRegionHorizontally (called via nudgeAutomationHorizontallyAtPos) assumes |offset| == 1 in its
	// wrap-region path, so clamp here to keep notes and automation in sync.
	offset = std::clamp(offset, (int32_t)-1, (int32_t)1);

	// if we're in note row editor and we nudge a note we're holding
	bool inNoteRowEditor = getCurrentUI() == &soundEditor && soundEditor.inNoteRowEditor();

	if (displayValue) {
		shouldIgnoreHorizontalScrollKnobActionIfNotAlsoPressedForThisNotePress = true;
	}
	auto targets = get_note_edit_targets();
	int32_t targetCount =
	    std::count_if(targets.begin(), targets.end(), [](const auto& target) { return target.isActive; });
	if (!targetCount) {
		if (value) {
			*value = 0;
		}
		return;
	}

	if (!offset && !displayValue) {
		const EditPadPress* selected = nullptr;
		for (const auto& target : targets) {
			if (target.isActive && (!selected || target.intendedPos < selected->intendedPos)) {
				selected = &target;
			}
		}
		char memory[MODEL_STACK_MAX_SIZE];
		auto* stack = currentSong->setupModelStackWithCurrentClip(memory);
		auto* row = get_note_edit_row(stack, *selected);
		int32_t square = numEditPadPresses ? selected->xDisplay : getSquareFromPos(selected->nudgeBasePos);
		int32_t result = selected->intendedPos - getPosFromSquare(square);
		bool offsetFromNextSquare = offsettingNudgeNumberDisplay;
		result = deluge::gui::noteNudgeDisplayOffset(result, getCurrentInstrumentClip()->loopLength,
		                                             getSquareWidth(square, row->getLoopLength()),
		                                             doneAnyNudgingSinceFirstEditPadPress, offsetFromNextSquare);
		if (value) {
			*value = result;
		}
		return;
	}

	// If just popping up number, but multiple presses, we're quite limited with what intelligible stuff we can
	// display
	if (!offset && displayValue && targetCount > 1) {
		return;
	}

	int32_t resultingTotalOffset = 0;

	bool foundOne = false;
	int32_t xDisplay;

	// Declare these out here so we can keep the value - we'll use this for the mod region if there was only 1 press
	int32_t newPos;
	NoteRow* noteRow;
	int32_t noteRowId;

	bool didAnySuccessfulNudging = false;

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
	// safe since we can't be in instrument clip view if it's not an instrument clip
	auto currentClip = (InstrumentClip*)modelStack->song->getCurrentClip();

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter;

	Action* action = nullptr;

	if (offset) {
		// Pending lock edits go into the notes before they move (their locks move with them)
		noteLocks.commitAll();
		action = actionLogger.getNewAction(ActionType::NOTE_NUDGE, ActionAddition::ALLOWED);
		if (action) {
			action->offset = offset;
		}
	}

	modelStackWithTimelineCounter = modelStack->addTimelineCounter(currentClip);

	// For each note / pad held down...
	for (auto& target : targets) {
		if (target.isActive) {
			target.deleteOnDepress = false;

			if (offset && displayValue && numEditPadPresses) {
				target.isBlurredSquare = true; // So it doesn't get dragged along with a vertical scroll
			}

			ModelStackWithNoteRow* modelStackWithNoteRow = get_note_edit_row(modelStackWithTimelineCounter, target);
			noteRow = modelStackWithNoteRow->getNoteRow();
			noteRowId = modelStackWithNoteRow->noteRowId;

			int32_t noteRowEffectiveLength = modelStackWithNoteRow->getLoopLength();

			newPos = target.intendedPos + offset;
			if (newPos < 0) {
				newPos += noteRowEffectiveLength;
			}
			else if (newPos >= noteRowEffectiveLength) {
				newPos -= noteRowEffectiveLength;
			}

			bool gotCollision = false;

			if (offset) {
				// We're going to nudge notes across all screens, but before we do, check if this particular note is
				// gonna collide with anything
				int32_t searchBoundary;
				int32_t searchDirection;
				int32_t n;
				if (offset >= 0) { // Nudging right
					if (newPos == 0) {
						n = 0;
						goto doCompareNote;
					}
					else {
						searchBoundary = newPos;
						searchDirection = GREATER_OR_EQUAL;
doSearch:
						n = noteRow->notes.search(searchBoundary, searchDirection);
doCompareNote:
						Note* note = noteRow->notes.getElement(n);
						if (note && note->pos == newPos) {
							newPos = target.intendedPos; // Make it so the below code just displays the
							                             // already existing offset
							gotCollision = true;
						}
					}
				}
				else { // Nudging left
					if (target.intendedPos == 0) {
						n = noteRow->notes.getNumElements();
						goto doCompareNote;
					}
					else {
						searchBoundary = target.intendedPos;
						searchDirection = LESS;
						goto doSearch;
					}
				}
			}

			if (!foundOne) {
				foundOne = true;
				xDisplay = numEditPadPresses ? target.xDisplay : getSquareFromPos(target.nudgeBasePos);
				int32_t squareStart = getPosFromSquare(xDisplay);
				resultingTotalOffset = newPos - squareStart;
				if (!offset) {
					break;
				}
			}

			if (!gotCollision) {
				int32_t distanceTilNext = noteRow->getDistanceToNextNote(target.intendedPos, modelStackWithNoteRow);

				Error error = noteRow->nudgeNotesAcrossAllScreens(target.intendedPos, modelStackWithNoteRow, action,
				                                                  currentClip->getWrapEditLevel(), offset);
				if (error != Error::NONE) {
					display->displayError(error);
					return;
				}

				// if you do any nudging, the square info we saved previously will be out of date
				if (inNoteRowEditor) {
					int32_t yDisplay = target.yDisplay;
					noteRow->getRowSquareInfo(modelStackWithNoteRow->getLoopLength(), gridSquareInfo[yDisplay]);
					if (soundEditor.getCurrentMenuItem() != &noteRowEditorRootMenu) {
						int32_t xDisplay = numEditPadPresses ? target.xDisplay : getSquareFromPos(target.nudgeBasePos);
						// if the note is no longer in the square we're pressing,
						// go back up a level to row editor
						if (!gridSquareInfo[yDisplay][xDisplay].firstNote) {
							soundEditor.goUpOneLevel();
						}
					}
				}

				// Nudge automation with notes and MPE when default setting is false
				bool nudgeAutomation = !FlashStorage::automationNudgeNote;

				// MPE always gets nudged with notes when this function is called
				bool nudgeMPE = true;

				// Nudge automation at NoteRow level, while our ModelStack still has a pointer to the NoteRow
				{
					ModelStackWithThreeMainThings* modelStackWithThreeMainThingsForNoteRow =
					    modelStackWithNoteRow->addOtherTwoThingsAutomaticallyGivenNoteRow();
					noteRow->paramManager.nudgeAutomationHorizontallyAtPos(
					    target.intendedPos, offset, modelStackWithThreeMainThingsForNoteRow->getLoopLength(), action,
					    modelStackWithThreeMainThingsForNoteRow, nudgeAutomation, nudgeMPE, distanceTilNext);
				}

				// WARNING! A bit dodgy, but at this stage, we can no longer refer to modelStackWithNoteRow, cos
				// we're going to reuse its parent ModelStackWithTimelineCounter, below.

				// Nudge automation at Clip level
				{
					int32_t lengthBeforeLoop = currentClip->getLoopLength();
					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    modelStackWithTimelineCounter->addOtherTwoThingsButNoNoteRow(
					        currentClip->output->toModControllable(), &currentClip->paramManager);
					currentClip->paramManager.nudgeAutomationHorizontallyAtPos(
					    target.intendedPos, offset, lengthBeforeLoop, action, modelStackWithThreeMainThings,
					    nudgeAutomation, nudgeMPE);
				}

				target.intendedPos = newPos;
				didAnySuccessfulNudging = true;
			}
			else {
				newPos = target.intendedPos;
			}
		}
	}

	if (offset) {
		noteLocks.rearmAll(); // Further lock edits go to the notes where they are now
	}

	// Now, decide what message to display ---------------------------------------------------
	char buffer[display->haveOLED() ? 24 : 5];
	char const* message;
	bool alignRight = false;

	modelStackWithTimelineCounter =
	    modelStack->addTimelineCounter(currentClip); // Can finally do this since we're not going to use the bare
	                                                 // ModelStack for anything else

	if (targetCount > 1 && displayValue) {
		if (!didAnySuccessfulNudging) {
			return; // Don't want to see these "multiple pads moved" messages if in fact none were moved
		}
		if (display->haveOLED()) {
			message = (offset >= 0) ? "Nudged notes right" : "Nudged notes left";
		}
		else {
			message = (offset >= 0) ? "RIGHT" : "LEFT";
		}
	}

	else {
		auto* rowStack = modelStackWithTimelineCounter->addNoteRow(noteRowId, noteRow);
		resultingTotalOffset = deluge::gui::noteNudgeDisplayOffset(
		    resultingTotalOffset, currentClip->loopLength, getSquareWidth(xDisplay, rowStack->getLoopLength()),
		    doneAnyNudgingSinceFirstEditPadPress, offsettingNudgeNumberDisplay);

		if (display->haveOLED()) {
			strcpy(buffer, "Note nudge: ");
			intToString(resultingTotalOffset, buffer + strlen(buffer));
			message = buffer;
		}
		else {
			if (resultingTotalOffset > 9999) {
				message = "RIGHT";
			}
			else if (resultingTotalOffset < -999) {
				message = "LEFT";
			}
			else {
				message = buffer;
				alignRight = true;
				intToString(resultingTotalOffset, buffer);
			}
		}
	}

	if (value) {
		*value = resultingTotalOffset;
	}
	if (displayValue) {
		if (display->haveOLED()) {
			display->popupTextTemporary(message);
		}
		else {
			display->displayPopup(message, 0, alignRight);
		}
	}

	doneAnyNudgingSinceFirstEditPadPress = true; // Even if we didn't actually nudge, we want to record this for the
	                                             // purpose of the offsetting of the number display - see above

	if (!offset) {
		return;
	}

	// If multiple presses, just abandon the mod region
	if (targetCount > 1) {
abandonModRegion:
		view.setModRegion();
	}

	// Otherwise, the knobs edit the held notes where they are now
	else {
		setModRegionForNudgedNotes(modelStackWithTimelineCounter->addNoteRow(noteRowId, noteRow), xDisplay, newPos);
	}

	uiNeedsRendering(this, 0xFFFFFFFF, 0);

	if (playbackHandler.isEitherClockActive() && modelStackWithTimelineCounter->song->isClipActive(currentClip)) {
		currentClip->expectEvent();
		currentClip->reGetParameterAutomation(modelStackWithTimelineCounter);
	}
}
#pragma GCC pop
void InstrumentClipView::graphicsRoutine() {
	if (!currentSong) {
		return; // Briefly, if loading a song fails, during the creation of a new blank one, this could happen.
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return;
	}

	if (PadLEDs::flashCursor == FLASH_CURSOR_OFF) {
		return;
	}

	int32_t newTickSquare;

	bool reallyNoTickSquare = (!playbackHandler.isEitherClockActive() || !currentSong->isClipActive(clip)
	                           || currentUIMode == UI_MODE_EXPLODE_ANIMATION
	                           || currentUIMode == UI_MODE_IMPLODE_ANIMATION || playbackHandler.ticksLeftInCountIn);

	if (reallyNoTickSquare) {
		newTickSquare = 255;
	}
	else {
		newTickSquare = getTickSquare();
		if (newTickSquare < 0 || newTickSquare >= kDisplayWidth) {
			newTickSquare = 255;
		}
	}

	uint8_t tickSquares[kDisplayHeight];
	memset(tickSquares, newTickSquare, kDisplayHeight);

	uint8_t colours[kDisplayHeight];
	uint8_t nonMutedColour = clip->getCurrentlyRecordingLinearly() ? 2 : 0;

	int32_t noteRowIndex;
	NoteRow* noteRow = nullptr;
	bool inNoteEditor = getRootUI() == &automationView && automationView.inNoteEditor();
	// if we're in the automation view note editor, then we're only looking at one note row at a time
	// so we want to render a single note row's playhead across all note rows
	if (inNoteEditor) {
		noteRow = clip->getNoteRowOnScreen(lastAuditionedYDisplay, currentSong, &noteRowIndex);
	}

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		// if you're not in the note editor, iterate through all note row's displayed so we can render independent
		// note row playheads (if required)
		if (!inNoteEditor) {
			noteRow = clip->getNoteRowOnScreen(yDisplay, currentSong, &noteRowIndex);
		}
		colours[yDisplay] = (noteRow && noteRow->muted) ? 1 : nonMutedColour;

		if (!reallyNoTickSquare) {
			if (noteRow && noteRow->hasIndependentPlayPos()) {

				int32_t noteRowId = clip->getNoteRowId(noteRow, noteRowIndex);
				ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, noteRow);

				int32_t rowTickSquare = getSquareFromPos(noteRow->getLivePos(modelStackWithNoteRow));
				if (rowTickSquare < 0 || rowTickSquare >= kDisplayWidth) {
					rowTickSquare = 255;
				}
				tickSquares[yDisplay] = rowTickSquare;
			}
		}
	}
	PadLEDs::setTickSquares(tickSquares, colours);
}

void InstrumentClipView::fillOffScreenImageStores() {

	uint32_t xZoom = currentSong->xZoom[NAVIGATION_CLIP];
	uint32_t xScroll = currentSong->xScroll[NAVIGATION_CLIP];

	// Fill the rows just above and below the visible clip so collapse / expand animations have real source data.

	int32_t noteRowIndexBottom, noteRowIndexTop;
	if (getCurrentOutputType() == OutputType::KIT) {
		noteRowIndexBottom = getCurrentInstrumentClip()->yScroll;
		noteRowIndexTop = getCurrentInstrumentClip()->yScroll + kDisplayHeight;
	}
	else {
		noteRowIndexBottom = getCurrentInstrumentClip()->noteRows.search(
		    getCurrentInstrumentClip()->getYNoteFromYDisplay(0, currentSong), GREATER_OR_EQUAL);
		noteRowIndexTop = getCurrentInstrumentClip()->noteRows.search(
		    getCurrentInstrumentClip()->getYNoteFromYDisplay(kDisplayHeight, currentSong), GREATER_OR_EQUAL);
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	// Render as the clip editor, not as whatever root UI is currently up: this is also called from Session and
	// Arranger while they are still the root UI, and ArrangerView::supportsTriplets() is false, which would place
	// the offscreen notes on different squares than the visible rows.
	getCurrentClip()->renderAsSingleRow(modelStack, this, xScroll, xZoom, PadLEDs::imageStore[0],
	                                    PadLEDs::occupancyMaskStore[0], false, 0, noteRowIndexBottom, 0, kDisplayWidth,
	                                    true, false);
	// Visible rows live in store rows 1..kDisplayHeight during clip transitions, so the top offscreen row is +1.
	getCurrentClip()->renderAsSingleRow(modelStack, this, xScroll, xZoom, PadLEDs::imageStore[kDisplayHeight + 1],
	                                    PadLEDs::occupancyMaskStore[kDisplayHeight + 1], false, noteRowIndexTop,
	                                    2147483647, 0, kDisplayWidth, true, false);

	// Fill in each offscreen row's sidebar the same way an onscreen row's would be, so the sidebar columns have real
	// content to animate from top to bottom.
	auto fillOffScreenSidebar = [this](int32_t yDisplay, int32_t storeRow) {
		RGB* rowImage = PadLEDs::imageStore[storeRow];
		uint8_t* rowOccupancy = PadLEDs::occupancyMaskStore[storeRow];

		rowImage[kDisplayWidth + 1] = colours::black;

		drawMuteSquare(getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong), rowImage, rowOccupancy);
		// The root-note audition pad can sit just offscreen. drawAuditionSquare() can't be reused here: it depends on
		// state that only exists for onscreen rows.
		if (getCurrentOutputType() != OutputType::KIT) {
			int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
			if (isSameNote(yNote, currentSong->key.rootNote)) {
				int32_t colourOffset = 0;
				if (NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong)) {
					colourOffset = noteRow->getColourOffset(getCurrentInstrumentClip());
				}
				rowImage[kDisplayWidth + 1] = getCurrentInstrumentClip()->getMainColourFromY(yNote, colourOffset);
			}
		}

		PadLEDs::refreshSidebarOccupancy(rowImage, rowOccupancy);
	};

	fillOffScreenSidebar(-1, 0);
	fillOffScreenSidebar(kDisplayHeight, kDisplayHeight + 1);
}

uint32_t InstrumentClipView::getSquareWidth(int32_t square, int32_t effectiveLength) {
	int32_t squareRightEdge = getPosFromSquare(square + 1);
	return std::min(effectiveLength, squareRightEdge) - getPosFromSquare(square);
}

void InstrumentClipView::flashDefaultRootNote() {
	flashDefaultRootNoteOn = !flashDefaultRootNoteOn;
	// Automation view can be the root UI while this timer owns the flash state.
	uiNeedsRendering(getRootUI(), 0, 0xFFFFFFFF);
	uiTimerManager.setTimer(TimerName::DEFAULT_ROOT_NOTE, kFlashTime);
}

void InstrumentClipView::noteRowChanged(InstrumentClip* clip, NoteRow* noteRow) {

	if (currentUIMode & UI_MODE_HORIZONTAL_SCROLL) {
		return;
	}

	if (clip == getCurrentInstrumentClip()) {
		// In a scale mode clip that isn't a kit, the changed row may be an accidental, which is drawn on a
		// neighbouring row - one that needn't have a NoteRow of its own. So redraw every row.
		bool mayHaveHiddenRows = AccidentalRows::Layout().mayHaveHiddenRows();
		for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
			if (mayHaveHiddenRows || getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong)) {
				// use getRootUI() in case it is called from automation view
				uiNeedsRendering(getRootUI(), 1 << yDisplay, 0);
			}
		}
	}
}

bool InstrumentClipView::isDrumAuditioned(Drum* drum) {

	if (getCurrentOutputType() != OutputType::KIT) {
		return false;
	}

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (auditionPadIsPressed[yDisplay]) {
			NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong);
			if (noteRow && noteRow->drum == drum) {
				return true;
			}
		}
	}

	return false;
}

bool InstrumentClipView::getAffectEntire() {
	return getCurrentInstrumentClip()->affectEntire;
}

void InstrumentClipView::notifyPlaybackBegun() {
	reassessAllAuditionStatus();
}

bool InstrumentClipView::renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                        uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth],
                                        bool drawUndefinedArea) {
	if (!image) {
		return true;
	}

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return true;
	}

	if (maybeRenderShortcutsOverview(whichRows, image, occupancyMask, drawUndefinedArea)) {
		return true;
	}

	PadLEDs::renderingLock = true;
	performActualRender(whichRows, image[0], occupancyMask, currentSong->xScroll[NAVIGATION_CLIP],
	                    currentSong->xZoom[NAVIGATION_CLIP], kDisplayWidth, kDisplayWidth + kSideBarWidth,
	                    drawUndefinedArea);
	render_selected_note_pulse(whichRows, image);
	deluge::gui::noteClipboard.renderPreview(whichRows, image);
	PadLEDs::renderingLock = false;

	return true;
}

// occupancyMask now optional
void InstrumentClipView::performActualRender(uint32_t whichRows, RGB* image,
                                             uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t xScroll,
                                             uint32_t xZoom, int32_t renderWidth, int32_t imageWidth,
                                             bool drawUndefinedArea) {
	InstrumentClip* clip = getCurrentInstrumentClip();

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	// Worked out once for all the rows
	AccidentalRows::Layout accidentalLayout;

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {

		if (whichRows & (1 << yDisplay)) {

			ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(yDisplay, modelStack);

			NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();

			uint8_t* occupancyMaskOfRow = nullptr;
			if (occupancyMask) {
				occupancyMaskOfRow = occupancyMask[yDisplay];
			}

			// Accidentals are drawn on a neighbouring in-scale row, so we need that row's occupancy
			std::optional<YNoteRange> hiddenYNotes = accidentalLayout.hiddenYNotes(yDisplay);
			uint8_t localMask[kDisplayWidth + kSideBarWidth];
			if (hiddenYNotes && !occupancyMaskOfRow) {
				occupancyMaskOfRow = localMask;
			}

			// If row doesn't have a NoteRow, wipe it empty
			if (!noteRow) {
				std::fill(image, &image[renderWidth], colours::black);
				if (occupancyMaskOfRow) {
					memset(occupancyMaskOfRow, 0, renderWidth);
				}
			}

			// Otherwise render the row
			else {
				noteRow->renderRow(this, rowColour[yDisplay], rowTailColour[yDisplay], rowBlurColour[yDisplay], image,
				                   occupancyMaskOfRow, true, modelStackWithNoteRow->getLoopLength(),
				                   clip->allowNoteTails(modelStackWithNoteRow), renderWidth, xScroll, xZoom, 0,
				                   renderWidth, false, noteRow->locksTakeEffect(clip));
			}

			if (hiddenYNotes) {
				AccidentalRows::render(*hiddenYNotes, rowColour[yDisplay], clip->allowNoteTails(modelStackWithNoteRow),
				                       this, image, occupancyMaskOfRow, renderWidth, xScroll, xZoom);
			}

			if (drawUndefinedArea) {
				int32_t effectiveLength = modelStackWithNoteRow->getLoopLength();

				clip->drawUndefinedArea(xScroll, xZoom, effectiveLength, image, occupancyMaskOfRow, renderWidth, this,
				                        currentSong->tripletsOn); // Sends image pointer for just the one row
			}
		}

		image += imageWidth;
	}
}

void InstrumentClipView::playbackEnded() {

	// Easter egg - if user's holding down a note, we want it to be edit-auditioned again now
	reassessAllAuditionStatus();
}

void InstrumentClipView::scrollFinished() {
	if (currentUIMode == UI_MODE_AUDITIONING) {
		// Needed because sometimes we initiate a scroll before reverting an Action, so we need to
		// properly render again afterwards
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}
	else {
		ClipView::scrollFinished();
	}
}

void InstrumentClipView::clipNeedsReRendering(Clip* clip) {
	if (clip == getCurrentInstrumentClip()) {
		uiNeedsRendering(this); // Re-renders sidebar too. Probably a good idea? Can't hurt?
	}
}

void InstrumentClipView::dontDeleteNotesOnDepress() {
	for (int32_t i = 0; i < kEditPadPressBufferSize; i++) {
		editPadPresses[i].deleteOnDepress = false;
	}
}

void InstrumentClipView::modEncoderAction(int32_t whichModEncoder, int32_t offset) {
	dontDeleteNotesOnDepress();

	InstrumentClip* clip = getCurrentInstrumentClip();

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	Output* output = clip->output;

	if (output->type == OutputType::KIT && isUIModeActive(UI_MODE_AUDITIONING)) {

		Kit* kit = (Kit*)output;

		if (kit->selectedDrum && kit->selectedDrum->type != DrumType::SOUND) {

			// The active Clip gets dereferenced below
			if (!kit->getActiveClip()) {
				FREEZE_WITH_ERROR("E381");
				return;
			}

			ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
			    modelStack->addTimelineCounter(kit->getActiveClip());
			ModelStackWithNoteRow* modelStackWithNoteRow =
			    ((InstrumentClip*)kit->getActiveClip())
			        ->getNoteRowForDrum(modelStackWithTimelineCounter,
			                            kit->selectedDrum); // The NoteRow probably doesn't get referred to...

			NonAudioDrum* drum = (NonAudioDrum*)kit->selectedDrum;

			ParamManagerForTimeline* paramManager = nullptr;
			NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();
			if (noteRow) {
				paramManager = &noteRow->paramManager; // Should be NULL currently, cos it's a NonAudioDrum.
			}
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    modelStackWithNoteRow->addOtherTwoThings(drum->toModControllable(), paramManager);

			drum->modEncoderAction(modelStackWithThreeMainThings, offset, whichModEncoder);
		}
	}

	ClipNavigationTimelineView::modEncoderAction(whichModEncoder, offset);
}

void InstrumentClipView::commandEuclidean(int32_t offset) {
	/*
	if (!Buttons::isShiftButtonPressed()) { // Why'd I mandate that shift not be pressed?
	    // If in kit mode, then we can do it
	    if (getCurrentOutputType() == OutputType::KIT) {

	        if (inCardRoutine)
	            return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;

	        cutAuditionedNotesToOne();
	        return scrollVertical(offset, inCardRoutine, true); // Will delete action log in this case
	    }

	    // Otherwise, remind the user why they can't
	    else {
	        if (getCurrentOutputType() == OutputType::SYNTH) {
	            indicator_leds::indicateAlertOnLed(IndicatorLED::SYNTH);
	            else indicator_leds::indicateAlertOnLed(IndicatorLED::MIDI); // MIDI
	        }
	    }
	}*/

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	ModelStackWithNoteRow* modelStackWithNoteRow = getOrCreateNoteRowForYDisplay(modelStack, lastAuditionedYDisplay);

	editNumEuclideanEvents(modelStackWithNoteRow, offset, lastAuditionedYDisplay);
	shouldIgnoreVerticalScrollKnobActionIfNotAlsoPressedForThisNotePress = true;
	editedAnyPerNoteRowStuffSinceAuditioningBegan = true;
}

// Check UI mode is appropriate before calling this
void InstrumentClipView::editNumEuclideanEvents(ModelStackWithNoteRow* modelStack, int32_t offset, int32_t yDisplay) {

	int32_t newNumNotes = 0;

	int32_t effectiveLength = modelStack->getLoopLength();

	uint32_t squareWidth = getSquareWidth(0, kMaxSequenceLength);
	int32_t numStepsAvailable = (uint32_t)(effectiveLength - 1) / squareWidth + 1; // Round up

	NoteRow* noteRow = modelStack->getNoteRowAllowNull();
	if (!noteRow) {
		if (!offset) {
			goto displayNewNumNotes;
		}
		return;
	}

	{
		InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

		int32_t oldNumNotes = noteRow->notes.getNumElements();
		newNumNotes = oldNumNotes;

		if (offset) { // Or if offset is 0, we'll just display the current number, below, without changing anything
			newNumNotes += offset;
			if (newNumNotes < 0) { // If can't go lower, just display old number
justDisplayOldNumNotes:
				newNumNotes = oldNumNotes;
				goto displayNewNumNotes;
			}

			// If there aren't enough steps...
			if (newNumNotes > numStepsAvailable) {
				// If user was trying to increase num events, well they just can't
				if (offset >= 0) {
					goto justDisplayOldNumNotes;

					// Or if they're decreasing, well decrease further
				}
				else {
					newNumNotes = numStepsAvailable;
				}
			}

			// Do a "partial undo" if we can
			Action* lastAction = actionLogger.firstAction[BEFORE];
			// No need to check that lastAction was for the same Clip or anything - the Action gets "closed"
			// manually when we stop auditioning.
			if (lastAction && lastAction->type == ActionType::EUCLIDEAN_NUM_EVENTS_EDIT && lastAction->openForAdditions
			    && lastAction->offset == -offset) {

				char modelStackMemory2[MODEL_STACK_MAX_SIZE];
				ModelStack* modelStackWithJustSong = setupModelStackWithSong(modelStackMemory2, modelStack->song);

				bool revertedWholeAction = actionLogger.undoJustOneConsequencePerNoteRow(modelStackWithJustSong);
				if (!revertedWholeAction) {
					goto noteRowChanged;
				}
			}

			else {
				{
					// Make new NoteVector for the new Notes, since ActionLogger should be "stealing" the old data
					NoteVector newNotes;
					if (newNumNotes) {
						Error error = newNotes.insertAtIndex(0, newNumNotes); // Pre-allocate, so no errors later
						if (error != Error::NONE) {
							display->displayError(error);
							return;
						}
					}

					// Record Action
					Action* action =
					    actionLogger.getNewAction(ActionType::EUCLIDEAN_NUM_EVENTS_EDIT, ActionAddition::ALLOWED);
					if (action) {
						action->offset = offset;
					}

					// Create the Notes
					for (int32_t n = 0; n < newNumNotes; n++) {
						Note* note = newNotes.getElement(n);
						note->pos = (uint32_t)(n * numStepsAvailable) / (uint32_t)newNumNotes * squareWidth;
						note->length = squareWidth;
						note->probability = noteRow->getDefaultProbability();
						note->velocity = ((Instrument*)clip->output)->defaultVelocity;
						note->lift = kDefaultLiftValue;
						note->iterance = noteRow->getDefaultIterance();
						note->fill = noteRow->getDefaultFill(modelStack);
					}

					// Just make sure final note isn't too long
					if (newNumNotes) {
						Note* note = newNotes.getElement(newNumNotes - 1);
						int32_t maxLength = effectiveLength - note->pos;
						if (note->length > maxLength) {
							note->length = maxLength;
						}
					}

					// Delete / steal / consequence-ize the MPE data first, because in order for partial undos to
					// work, this has to be further down the linked list of Consequences than the note-array-change
					// that we do next, below.
					ParamCollectionSummary* mpeParamsSummary = noteRow->paramManager.getExpressionParamSetSummary();
					ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;
					if (mpeParams) {
						ModelStackWithParamCollection* modelStackWithParamCollection =
						    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(
						        mpeParams, mpeParamsSummary);
						mpeParams->deleteAllAutomation(action, modelStackWithParamCollection);
					}

					// Record change, stealing the old note data
					if (action) {
						// We "definitely" store the change, because unusually, we may want to revert individual
						// Consequences in the Action one by one
						action->recordNoteArrayChangeDefinitely(clip, modelStack->noteRowId, &noteRow->notes, true);
					}

					// Swap the new temporary note data into the permanent place
					noteRow->notes.swapStateWith(&newNotes);

#if ENABLE_SEQUENTIALITY_TESTS
					noteRow->notes.testSequentiality("E376");
#endif
				}

noteRowChanged:
				// Play it
				clip->expectEvent();
			}
		}
	}
displayNewNumNotes:
	// Tell the user about it in text
	if (display->haveOLED()) {
		char buffer[34];
		strcpy(buffer, "Events: ");
		char* pos = strchr(buffer, 0);
		intToString(newNumNotes, pos);
		pos = strchr(buffer, 0);
		strcpy(pos, " of ");
		pos = strchr(buffer, 0);
		intToString(numStepsAvailable, pos);
		display->popupTextTemporary(buffer);
	}
	else {
		char buffer[12];
		intToString(newNumNotes, buffer);
		display->displayPopup(buffer, 0, true);
	}

	// Render it
	if (yDisplay >= 0 && yDisplay < kDisplayHeight) {
		// this could be called from automation view velocity editor
		// or the note row editor
		uiNeedsRendering(getRootUI(), 1 << yDisplay, 0);
	}
}

// Check UI mode is appropriate before calling this
void InstrumentClipView::rotateNoteRowHorizontally(ModelStackWithNoteRow* modelStack, int32_t offset, int32_t yDisplay,
                                                   bool shouldDisplayDirectionEvenIfNoNoteRow) {

	NoteRow* noteRow = modelStack->getNoteRowAllowNull();
	if (!noteRow) {
		if (shouldDisplayDirectionEvenIfNoNoteRow) {
			goto displayMessage;
		}
		return;
	}

	{
		InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

		uint32_t squareWidth = getSquareWidth(0, kMaxSequenceLength);
		int32_t shiftAmount = offset * squareWidth;

		UI* currentUI = getCurrentUI();

		// If you're in Automation View, only shift automation if you're not in the Note Editor
		// or also shift Automation when default setting to only shift automation in Automation View is false
		bool shiftAutomation = ((currentUI == &automationView && !automationView.inNoteEditor())
		                        || (currentUI != &automationView && !FlashStorage::automationShift));

		// If you're in Automation View, only shift Notes and MPE if you're in the Note Editor
		// Always shift Notes and MPE when you're not in Automation View
		bool shiftSequenceAndMPE =
		    ((currentUI != &automationView) || (currentUI == &automationView && automationView.inNoteEditor()));

		clip->shiftOnlyOneNoteRowHorizontally(modelStack, shiftAmount, shiftAutomation, shiftSequenceAndMPE);

		// Render change
		if (yDisplay >= 0 && yDisplay < kDisplayHeight) {
			// this could be called from automation view velocity editor
			uiNeedsRendering(currentUI, 1 << yDisplay, 0);
		}

		// If possible, just modify a previous Action to add this new shift amount to it.
		Action* action = actionLogger.firstAction[BEFORE];
		if (action && action->type == ActionType::NOTEROW_HORIZONTAL_SHIFT && action->openForAdditions
		    && action->currentClip == clip) {

			// If there's no Consequence in the Action, that's probably because we deleted it a previous time with
			// the code just below. Or possibly because the Action was created but there wasn't enough RAM to create
			// the Consequence. Anyway, just go add a consequence now.
			if (!action->firstConsequence) {
				goto addConsequenceToAction;
			}

			ConsequenceNoteRowHorizontalShift* consequence =
			    (ConsequenceNoteRowHorizontalShift*)action->firstConsequence;
			if (consequence->noteRowId != modelStack->noteRowId) {
				goto getNewAction;
			}

			consequence->amount += shiftAmount;
		}

		// Or if no previous Action, go create a new one now.
		else {
getNewAction:
			action = actionLogger.getNewAction(ActionType::NOTEROW_HORIZONTAL_SHIFT, ActionAddition::NOT_ALLOWED);
			if (action) {
addConsequenceToAction:
				void* consMemory =
				    GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceNoteRowHorizontalShift));

				if (consMemory) {
					ConsequenceNoteRowHorizontalShift* newConsequence =
					    new (consMemory) ConsequenceNoteRowHorizontalShift(modelStack->noteRowId, shiftAmount,
					                                                       shiftAutomation, shiftSequenceAndMPE);
					action->addConsequence(newConsequence);
				}
			}
		}
	}

displayMessage:
	if (display->haveOLED()) {
		char const* message = (offset > 0) ? "Rotated right" : "Rotated left";
		display->popupTextTemporary(message);
	}
	else {
		char const* message = (offset > 0) ? "RIGHT" : "LEFT";
		display->displayPopup(message, 0);
	}
}

} // namespace deluge::gui

extern bool shouldResumePlaybackOnNoteRowLengthSet;

namespace deluge::gui {

// Check UI mode is appropriate before calling this.
// Can handle being given a NULL NoteRow, in which case it'll do nothing.
void InstrumentClipView::editNoteRowLength(ModelStackWithNoteRow* modelStack, int32_t offset, int32_t yDisplay) {

	NoteRow* noteRow = modelStack->getNoteRowAllowNull();
	if (!noteRow) {
		return;
	}
	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	int32_t oldLength = modelStack->getLoopLength();

	// If we're not scrolled all the way to the right, go there now. If we were already further right than the end
	// of this NoteRow, it's ok, we'll stay there.
	if (scrollRightToEndOfLengthIfNecessary(oldLength)) {
		return; // ActionResult::DEALT_WITH;
	}

	uint32_t squareWidth = getSquareWidth(0, kMaxSequenceLength);

	int32_t oldNumSteps = (uint32_t)(oldLength - 1) / squareWidth + 1; // Round up
	int32_t newNumSteps = oldNumSteps + offset;
	if (newNumSteps <= 0) {
		return;
	}
	int32_t newLength = newNumSteps * squareWidth;
	if (newLength > kMaxSequenceLength) {
		return;
	}

	int32_t oldPos = modelStack->getLastProcessedPos(); // We have to grab and remember this before an initial revert()
	                                                    // ("secret UNDO") potentially stuffs it up
	bool hadIndependentPlayPosBefore = noteRow->hasIndependentPlayPos();
	bool didSecretUndo = false;

	// See if we can do a secret undo
	Action* prevAction = actionLogger.firstAction[BEFORE];
	if (prevAction && prevAction->openForAdditions && prevAction->type == ActionType::NOTEROW_LENGTH_EDIT
	    && prevAction->currentClip == clip) {

		ConsequenceNoteRowLength* prevCons = (ConsequenceNoteRowLength*)prevAction->firstConsequence;
		if (prevCons->noteRowId != modelStack->noteRowId) {
			goto editLengthWithNewAction;
		}

		// If we're recovering a bit that previously got chopped off, do secret undo to recover any chopped-off
		// notes and automation
		if (offset > 0 && prevCons->backedUpLength > oldLength) {
			shouldResumePlaybackOnNoteRowLengthSet = false; // Ugly hack, kinda
			actionLogger.revert(BEFORE, false, false);
			shouldResumePlaybackOnNoteRowLengthSet = true;
			didSecretUndo = true;

			// If that got us to the intended length, all is good...
			if (noteRow->loopLengthIfIndependent == newLength
			    || (!noteRow->loopLengthIfIndependent && clip->loopLength == newLength)) {
possiblyDoResumePlaybackOnNoteRow:
				// Need to do the resumePlayback that we blocked happening during the revert()
				if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(clip)) {
					noteRow->resumePlayback(modelStack, true);
				}
			}

			// Otherwise, go make a new Action and get to correct length
			else {
				goto editLengthWithNewAction;
			}
		}

		// Otherwise, the Action / Consequence is still fine for doing a future UNDO, so just edit length as needed.
		// But we'll still pass the prevAction in, so that anything which wasn't snapshotted yet (because no Notes
		// happened to get trimmed last time) can get snapshotted now.
		else {
			noteRow->setLength(modelStack, newLength, prevAction, oldPos,
			                   hadIndependentPlayPosBefore); // Might call resumePlayback() too.
		}
	}

	else {
editLengthWithNewAction:
		Action* action = actionLogger.getNewAction(ActionType::NOTEROW_LENGTH_EDIT, ActionAddition::NOT_ALLOWED);
		if (!action) {
ramError:
			display->displayError(Error::INSUFFICIENT_RAM);
			if (didSecretUndo) {
				// Need to do the resumePlayback that we blocked happening during the revert()
				if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(clip)) {
					noteRow->resumePlayback(modelStack, true);
				}
			}
			return;
		}

		void* consMemory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceNoteRowLength));
		if (!consMemory) {
			goto ramError;
		}

		ConsequenceNoteRowLength* newConsequence =
		    new (consMemory) ConsequenceNoteRowLength(modelStack->noteRowId, newLength);
		action->addConsequence(newConsequence);

		// The ConsequenceNoteRowLength does the actual work for us for this function
		newConsequence->performChange(modelStack, action, oldPos, hadIndependentPlayPosBefore);
	}

	bool didScroll;

	// Lengthening
	if (offset > 0) {
		didScroll = scrollRightToEndOfLengthIfNecessary(newLength);
		if (!didScroll) {
			goto tryScrollingLeft;
		}
	}

	// Shortening
	else {
tryScrollingLeft:
		didScroll = scrollLeftIfTooFarRight(newLength);
	}

	if (display->haveOLED()) {
		char buffer[19];
		strcpy(buffer, "Steps: ");
		intToString(newNumSteps, buffer + strlen(buffer));
		display->popupTextTemporary(buffer);
	}
	else {
		char buffer[12];
		intToString(newNumSteps, buffer);
		display->displayPopup(buffer, 0, true);
	}

	// Play it
	clip->expectEvent();

	// Render it
	if (!didScroll && yDisplay >= 0 && yDisplay < kDisplayHeight) {
		// use current UI as this function is shared between Automation and Instrument Clip View
		uiNeedsRendering(getCurrentUI(), 1 << yDisplay, 0);
	}
}

void InstrumentClipView::reportMPEInitialValuesForNoteEditing(ModelStackWithNoteRow* modelStack,
                                                              int16_t const* mpeValues) {

	NoteRow* noteRow = modelStack->getNoteRowAllowNull();

	// MPE stuff - if editing note, we need to take note of the initial values which might have been sent before
	// this note-on.
	if (noteRow && view.modLength && modelStack->noteRowId == view.modNoteRowId
	    && modelStack->getTimelineCounter() == view.activeModControllableModelStack.getTimelineCounterAllowNull()) {

		noteRow->paramManager.ensureExpressionParamSetExists(); // If this fails, we'll detect that below.

		ParamCollectionSummary* mpeParamsSummary = noteRow->paramManager.getExpressionParamSetSummary();
		ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;

		if (mpeParams) {

			ModelStackWithParamCollection* modelStackWithParamCollection =
			    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(mpeParams,
			                                                                                 mpeParamsSummary);

			for (int32_t expressionDimension = 0; expressionDimension < kNumExpressionDimensions;
			     expressionDimension++) {
				mpeValuesAtHighestPressure[0][expressionDimension] = mpeValues[expressionDimension];
			}
		}
	}
}

void InstrumentClipView::reportMPEValueForNoteEditing(int32_t expressionDimension, int32_t value) {

	// If time to move record along...
	uint32_t timeSince = AudioEngine::audioSampleTimer - mpeRecordLastUpdateTime;
	if (timeSince >= MPE_RECORD_INTERVAL_TIME) {
		mpeRecordLastUpdateTime += MPE_RECORD_INTERVAL_TIME;
		memmove(mpeValuesAtHighestPressure[1], mpeValuesAtHighestPressure[0],
		        sizeof(uint16_t) * kNumExpressionDimensions * (MPE_RECORD_LENGTH_FOR_NOTE_EDITING - 1));
		mpeValuesAtHighestPressure[0][2] = 0; // Yes only reset the "pressure" of the new/first record
		mpeMostRecentPressure = 0;
	}

	// Always keep track of the "current" pressure value, so we can decide whether to be recording the other values.
	if (expressionDimension == 2) {
		mpeMostRecentPressure = value >> 16;
	}

	// And if we're still at max pressure, then yeah, record those other values.
	if (mpeMostRecentPressure >= mpeValuesAtHighestPressure[0][2]) {
		mpeValuesAtHighestPressure[0][expressionDimension] = value >> 16;
	}

	dontDeleteNotesOnDepress(); // We know the caller is also manually editing the AutoParam now too - this counts
	                            // as an edit, so we don't want the note deleted on press-release.
}

void InstrumentClipView::reportNoteOffForMPEEditing(ModelStackWithNoteRow* modelStack) {

	NoteRow* noteRow = modelStack->getNoteRow();

	// MPE stuff for note off - if they're still "editing" a note, they'll want the values from half a second ago,
	// or the values from when they pressed hardest.
	if (view.modLength && modelStack->noteRowId == view.modNoteRowId
	    && modelStack->getTimelineCounter() == view.activeModControllableModelStack.getTimelineCounterAllowNull()) {

		ParamCollectionSummary* mpeParamsSummary = noteRow->paramManager.getExpressionParamSetSummary();
		ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;
		if (!mpeParams) {
			return;
		}

		int32_t t = MPE_RECORD_LENGTH_FOR_NOTE_EDITING - 1;
		while (mpeValuesAtHighestPressure[t][2] == -1) {
			if (!t) {
				return; // No data has been recorded
			}
			t--;
		}

		ModelStackWithParamCollection* modelStackWithParamCollection =
		    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(mpeParams, mpeParamsSummary);

		for (int32_t expressionDimension = 0; expressionDimension < kNumExpressionDimensions; expressionDimension++) {
			AutoParam* param = &mpeParams->params[expressionDimension];

			ModelStackWithAutoParam* modelStackWithAutoParam =
			    modelStackWithParamCollection->addAutoParam(expressionDimension, param);

			int32_t newValue = (int32_t)mpeValuesAtHighestPressure[t][expressionDimension] << 16;

			param->setValueForRegion(view.modPos, view.modLength, newValue, modelStackWithAutoParam);
		}

		dontDeleteNotesOnDepress();
	}
}

// used to blink selected noted row when using the note row view or the note row menu
void InstrumentClipView::resetSelectedNoteRowBlinking() {
	uiTimerManager.unsetTimer(TimerName::NOTE_ROW_BLINK);
	noteRowBlinking = false;
	noteRowFlashOn = false;
}

void InstrumentClipView::pulseSelectedNote() {
	auto setup_timer = util::finally([] { uiTimerManager.setTimer(TimerName::SELECTED_NOTE_PULSE, 50); });

	// check if we should stop pulsing
	if (getCurrentUI() != &soundEditor || !soundEditor.inNoteEditor() || numEditPadPresses || !get_remembered_note()) {
		stopSelectedNotePulsing();
		setup_timer.disable();
		return;
	}

	// don't pulse when UI is already rendering or you're in an incompatible UI mode
	if (PadLEDs::renderingLock || isUIModeActive(UI_MODE_HORIZONTAL_SCROLL)
	    || isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)
	    || isUIModeActive(UI_MODE_EXPLODE_ANIMATION)) {
		return;
	}

	// calculate pulse progression, direction and colour for rendering
	constexpr int32_t max_progress = (65535 / 100) * 60;
	note_pulse_progress =
	    std::clamp<int32_t>(note_pulse_progress + (note_pulse_increasing ? 3000 : -3000), 1, max_progress);
	if (note_pulse_progress == 1 || note_pulse_progress == max_progress) {
		note_pulse_increasing = !note_pulse_increasing;
	}
	updating_note_pulse_directly = true;
	render_selected_note_pulse(0xFFFFFFFF, PadLEDs::image);
	deluge::gui::noteClipboard.renderPreview(0xFFFFFFFF, PadLEDs::image);
	updating_note_pulse_directly = false;

	PadLEDs::sendOutMainPadColours();
}

void InstrumentClipView::render_selected_note_pulse(uint32_t which_rows, RGB image[][kDisplayWidth + kSideBarWidth]) {
	// this function also gets called from renderMainPads
	// so make sure we're actually in the note editor
	if (getCurrentUI() != &soundEditor || !soundEditor.inNoteEditor()) {
		return;
	}

	// if we're not updating the note pulse directly, store the current image as the base colours
	if (!updating_note_pulse_directly) {
		for (int32_t row = 0; row < kDisplayHeight; ++row) {
			if (which_rows & (1u << row)) {
				std::copy_n(image[row], kDisplayWidth, note_pulse_base_colours[row]);
			}
		}
	}

	uint32_t pulsed_columns[kDisplayHeight]{};

	// are we pressing any note pads?
	if (numEditPadPresses) {
		// iterate through all pressed pads
		for (const auto& press : editPadPresses) {
			// find the active pressed pads
			if (!press.isActive || press.yDisplay >= kDisplayHeight || press.xDisplay >= kDisplayWidth
			    || !(which_rows & (1u << press.yDisplay))) {
				continue;
			}
			// if we're pressing notes, render them as blurred squares to indicate selection on press
			image[press.yDisplay][press.xDisplay] = rowColour[press.yDisplay].forBlur();
		}
		// when we're pressing notes, we don't pulse, so just return
		return;
	}

	// we're not pressing any notes, so now we'll pulse the previously pressed and remembered
	// selected note squares
	for (int32_t index = 0; index < remembered_note_count; ++index) {
		render_selected_square_pulse(index, which_rows, image, pulsed_columns);
	}
}

void InstrumentClipView::render_selected_square_pulse(int32_t selection_index, uint32_t which_rows,
                                                      RGB image[][kDisplayWidth + kSideBarWidth],
                                                      uint32_t* pulsed_columns) {
	// if we don't have any remembered notes, then we don't pulse
	if (!get_remembered_note(selection_index)) {
		return;
	}

	// get remembered note and note row id
	auto& remembered_note = remembered_notes[selection_index];
	int32_t remembered_note_row_id = remembered_note_row_ids[selection_index];

	// is the remembered note on screen?
	auto* clip = getCurrentInstrumentClip();

	// calculate y display corresponding with current screen
	int32_t y_display =
	    (clip->output->type == OutputType::KIT
	         ? remembered_note_row_id
	         : clip->getYVisualFromYNote(clip->getDisplayAnchorYNote(remembered_note_row_id, currentSong), currentSong))
	    - clip->yScroll;

	// if remembered note is off screen, then we don't pulse
	if (y_display < 0 || y_display >= kDisplayHeight || !(which_rows & (1u << y_display))) {
		return;
	}

	// remembered note is on screen, find it
	NoteRow* row = clip->getNoteRowFromId(remembered_note_row_id);
	int32_t index = row->notes.search(remembered_note.intendedPos, GREATER_OR_EQUAL);
	Note* note = row->notes.getElement(index);
	int32_t previous_column = -1;

	// while we have a valid note on screen, pulse it
	while (note) {
		// if it's a blurred square, check if the note we found is within it
		if (remembered_note.isBlurredSquare) {
			// is the note within our remembered note square?
			if (note->pos - remembered_note.intendedPos >= remembered_note.intendedLength) {
				// note is not in our remembered square, don't pulse, exit
				break;
			}
		}
		// if we're looking for a single note, does it align with our remembered note square?
		else if (note->pos != remembered_note.intendedPos) {
			// note doesn't align, don't pulse, exit
			break;
		}

		// note falls within our remembered square
		// get the square on screen from the note position
		int32_t column = getSquareFromPos(note->pos);

		// is the square on screen and is it a square we haven't already blended for pulsing?
		if (column >= 0 && column < kDisplayWidth && column != previous_column
		    && !(pulsed_columns[y_display] & (1u << column))) {
			pulsed_columns[y_display] |= 1u << column;
			RGB base_colour = note_pulse_base_colours[y_display][column];
			int32_t brightness_adjustment = rowColour[y_display] == colours::red ? 4 : 3;
			image[y_display][column] = RGB::blend(base_colour.adjust(255, brightness_adjustment),
			                                      rowColour[y_display].forBlur(), 65536 - note_pulse_progress);
			previous_column = column;
		}
		// get next note
		note = row->notes.getElement(++index);
	}
}

// used to blink selected note when using the note menu
void InstrumentClipView::stopSelectedNotePulsing() {
	uiTimerManager.unsetTimer(TimerName::SELECTED_NOTE_PULSE);
}

void InstrumentClipView::blinkSelectedNoteRow(int32_t whichMainRows) {
	noteRowBlinking = true;
	noteRowFlashOn = !noteRowFlashOn;
	uiNeedsRendering(getRootUI(), whichMainRows, 0xFFFFFFFF);
	uiTimerManager.setTimer(TimerName::NOTE_ROW_BLINK, 180);
}

// Move notes in grid steps; fine timing is edited separately with Note Nudge.
void InstrumentClipView::moveNotePosition(int32_t offset) {
	moveNotePlacement(offset, false);
}

void InstrumentClipView::moveNotePitch(int32_t offset, bool fine) {
	moveNotePlacement(offset, true, fine);
}

void InstrumentClipView::moveHeldNotesHorizontally(int32_t offset, ModelStackWithTimelineCounter* modelStack) {
	auto* clip = getCurrentInstrumentClip();
	std::array<deluge::gui::NoteMoveRegion, kEditPadPressBufferSize> regions;
	int32_t count = 0;
	for (const auto& press : editPadPresses) {
		if (!press.isActive) {
			continue;
		}
		// Do not move only part of a selection, or a press whose source no longer exists.
		if (press.isBlurredSquare || !press.deleteOnScroll) {
			return;
		}
		auto* rowStack = accidentalRows.noteRowForPress(press, modelStack);
		auto* row = rowStack->getNoteRowAllowNull();
		if (!row) {
			return;
		}
		auto* note = row->notes.getElement(row->notes.search(press.intendedPos, GREATER_OR_EQUAL));
		if (!note || note->pos != press.intendedPos) {
			return;
		}
		regions[count++] = {rowStack->noteRowId, note->pos, note->length, rowStack->getLoopLength()};
	}
	std::span<const deluge::gui::NoteMoveRegion> selected{regions.data(), static_cast<size_t>(count)};
	int64_t displacement =
	    deluge::gui::findNoteGridMove(selected, offset, currentSong->xZoom[NAVIGATION_CLIP], [&](auto visit) {
		    std::array<int32_t, kEditPadPressBufferSize> visitedRows;
		    size_t visitedCount = 0;
		    for (const auto& region : selected) {
			    if (std::find(visitedRows.begin(), visitedRows.begin() + visitedCount, region.row)
			        != visitedRows.begin() + visitedCount) {
				    continue;
			    }
			    visitedRows[visitedCount++] = region.row;
			    auto* row = clip->getNoteRowFromId(region.row);
			    for (int32_t i = 0; i < row->notes.getNumElements(); ++i) {
				    auto* note = row->notes.getElement(i);
				    bool moving = std::any_of(selected.begin(), selected.end(), [&](const auto& source) {
					    return source.row == region.row && source.position == note->pos;
				    });
				    if (!moving) {
					    visit(deluge::gui::NoteMoveRegion{region.row, note->pos, note->length, region.loopLength});
				    }
			    }
		    }
	    });
	if (!displacement) {
		return; // No deletion, MPE changes or undo action until the whole shape fits.
	}

	// Every destination is clear for the complete note length. Reuse the held-note
	// move path for MPE and undo, removing all sources before placing destinations.
	for (auto& press : editPadPresses) {
		if (press.isActive) {
			auto* row = accidentalRows.noteRowForPress(press);
			auto* note = row->notes.getElement(row->notes.search(press.intendedPos, GREATER_OR_EQUAL));
			press.intendedLength = note->length;
		}
	}
	scrollVertical_grabNotesPressed(modelStack, clip);
	for (auto& press : editPadPresses) {
		if (press.isActive) {
			auto* rowStack = accidentalRows.noteRowForPress(press, modelStack);
			press.intendedPos =
			    deluge::gui::wrapNotePosition(press.intendedPos, displacement, rowStack->getLoopLength());
		}
	}
	scrollVertical_placeNotesPressed(modelStack, clip, clip->output->type == OutputType::KIT);
	clip->expectEvent();
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
}

void InstrumentClipView::moveNotePlacement(int32_t offset, bool pitch, bool fine) {
	if (!offset) {
		return;
	}
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	auto* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	const bool chromatic = pitch && fine && getCurrentOutputType() != OutputType::KIT;
	if (numEditPadPresses) {
		if (chromatic) {
			nudgeHeldNotesBySemitone(offset);
		}
		else if (pitch) {
			scrollVertical(offset, false, false, modelStack);
		}
		else {
			moveHeldNotesHorizontally(offset, modelStack);
		}
		return;
	}

	// Rehydrate released selections as presses so pitch uses the exact same note,
	// scale, kit, collision and MPE handling as holding pads and turning vertical.
	auto targets = get_note_edit_targets();
	if (!pitch && std::any_of(targets.begin(), targets.end(), [](const auto& target) {
		    return target.isActive && target.isBlurredSquare;
	    })) {
		return;
	}
	auto* clip = getCurrentInstrumentClip();
	int32_t lowest = INT32_MAX;
	int32_t highest = INT32_MIN;
	for (int32_t i = 0; i < remembered_note_count; ++i) {
		if ((!targets[i].isActive && !(pitch && remembered_note_floating[i])) || targets[i].isBlurredSquare) {
			continue; // The vertical shortcut also cannot drag blurred squares.
		}
		int32_t visual = clip->output->type == OutputType::KIT
		                     ? remembered_note_row_ids[i]
		                     : clip->getYVisualFromYNote(
		                           clip->getDisplayAnchorYNote(remembered_note_row_ids[i], currentSong), currentSong);
		lowest = std::min(lowest, visual);
		highest = std::max(highest, visual);
	}
	if (lowest == INT32_MAX || highest - lowest >= kDisplayHeight) {
		return;
	}
	clip->yScroll = std::clamp<int32_t>(clip->yScroll, highest - kDisplayHeight + 1, lowest);
	bool rehydrated[kEditPadPressBufferSize]{};
	for (int32_t i = 0; i < remembered_note_count; ++i) {
		if ((!targets[i].isActive && !(pitch && remembered_note_floating[i])) || targets[i].isBlurredSquare) {
			continue;
		}
		auto& press = editPadPresses[i];
		rehydrated[i] = true;
		press = targets[i];
		press.isActive = true;
		// Transfer ownership back to the temporary press, without copying freed MPE pointers.
		for (auto& nodes : remembered_notes[i].stolenMPE) {
			nodes = {};
		}
		press.yDisplay = (clip->output->type == OutputType::KIT
		                      ? remembered_note_row_ids[i]
		                      : clip->getYVisualFromYNote(
		                            clip->getDisplayAnchorYNote(remembered_note_row_ids[i], currentSong), currentSong))
		                 - clip->yScroll;
		if (clip->output->type != OutputType::KIT) {
			const int32_t pitchUnderPad = clip->getYNoteFromYDisplay(press.yDisplay, currentSong);
			press.yNoteOverride = remembered_note_row_ids[i] == pitchUnderPad
			                          ? std::nullopt
			                          : std::optional(static_cast<int16_t>(remembered_note_row_ids[i]));
		}
		press.xDisplay = std::clamp<int32_t>(getSquareFromPos(press.intendedPos), 0, kDisplayWidth - 1);
		press.deleteOnScroll = !remembered_note_floating[i];
		press.deleteOnDepress = false;
		++numEditPadPresses;
		++numEditPadPressesPerNoteRowOnScreen[press.yDisplay];
	}
	if (chromatic) {
		nudgeHeldNotesBySemitone(offset);
	}
	else if (pitch) {
		scrollVertical(offset, false, false, modelStack);
	}
	else {
		moveHeldNotesHorizontally(offset, modelStack);
	}
	for (int32_t i = 0; i < remembered_note_count; ++i) {
		if (!rehydrated[i]) {
			continue;
		}
		auto& press = editPadPresses[i];
		if (!press.isActive) {
			remembered_note_floating[i] = false;
			remembered_notes[i].mpeCachedYet = false;
			continue;
		}
		auto* rowStack = accidentalRows.noteRowForPress(press, modelStack);
		if (rowStack->getNoteRowAllowNull()) {
			remembered_note_row_ids[i] = rowStack->noteRowId;
			remembered_notes[i].yNoteOverride = press.yNoteOverride;
			remembered_notes[i].intendedPos = press.intendedPos;
			remembered_notes[i].intendedLength = press.intendedLength;
			if (!pitch) {
				remembered_notes[i].nudgeBasePos = getPosFromSquare(getSquareFromPos(press.intendedPos));
			}
		}
		remembered_note_floating[i] = !press.deleteOnScroll;
		if (remembered_note_floating[i]) {
			// A failed placement must keep carrying the original note, never adopt the obstacle.
			// Other menu items ignore it until it lands; Pitch can continue the drag.
			remembered_notes[i] = press;
			remembered_notes[i].isActive = false;
			for (auto& nodes : press.stolenMPE) {
				nodes = {};
			}
		}
		else {
			remembered_notes[i].mpeCachedYet = false;
		}
		endEditPadPress(i);
	}
	reassessAllAuditionStatus();
	recalculateColours();
	uiNeedsRendering(this, 0xFFFFFFFF, 0xFFFFFFFF);
}

// Resize the actual selected notes, retaining blurred-square selection bounds.
void InstrumentClipView::adjustNoteLength(int32_t offset) {
	if (!offset) {
		return;
	}
	auto targets = get_note_edit_targets();
	auto* clip = getCurrentInstrumentClip();
	char memory[MODEL_STACK_MAX_SIZE];
	auto* stack = currentSong->setupModelStackWithCurrentClip(memory);
	Action* action = nullptr;
	bool tailsAllowed = false;
	for (auto& target : targets) {
		if (!target.isActive) {
			continue;
		}
		auto* rowStack = get_note_edit_row(stack, target);
		auto* row = rowStack->getNoteRowAllowNull();
		if (!row || !clip->allowNoteTails(rowStack)) {
			continue;
		}
		tailsAllowed = true;
		for (int32_t i = row->notes.search(target.intendedPos, GREATER_OR_EQUAL); i < row->notes.getNumElements();
		     ++i) {
			auto* note = row->notes.getElement(i);
			if (target.isBlurredSquare ? note->pos - target.intendedPos >= target.intendedLength
			                           : note->pos != target.intendedPos) {
				break;
			}
			int32_t length = deluge::gui::resizeNoteLength(note->length, offset, currentSong->xZoom[NAVIGATION_CLIP],
			                                               row->getDistanceToNextNote(note->pos, rowStack));
			if (length != note->length) {
				if (!action) {
					action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
					if (!action) {
						return;
					}
				}
				Error error =
				    action->recordNoteArrayChangeIfNotAlreadySnapshotted(clip, rowStack->noteRowId, &row->notes, false);
				if (error != Error::NONE) {
					display->displayError(error);
					return;
				}
				note->setLength(length);
			}
			if (!target.isBlurredSquare) {
				target.intendedLength = note->length;
			}
		}
		target.deleteOnDepress = false;
	}
	if (!tailsAllowed) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_EDIT_LENGTH));
	}
	if (action) {
		clip->expectEvent();
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}
}

} // namespace deluge::gui
