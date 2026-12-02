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

#include "gui/views/session_view.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/colour/colour.h"
#include "gui/colour/palette.h"
#include "gui/context_menu/audio_input_selector.h"
#include "gui/context_menu/clip_settings/clip_settings.h"
#include "gui/context_menu/clip_settings/new_clip_type.h"
#include "gui/context_menu/context_menu.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/load/preset_acquirer.h"
#include "gui/ui/load/song_loader.h"
#include "gui/ui/load_browsers.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/view.h"
#include "gui/waveform/waveform_renderer.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "io/debug/log.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/midi_follow.h"
#include "libdeluge/system.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/edits/audio_input_for.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/set_clip_colour.h"
#include "model/edits/set_clip_section.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/instrument.h"
#include "model/instrument/melodic_instrument.h"
#include "model/note/note_row.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/sample/sample.h"
#include "model/sample/sample_recorder.h"
#include "model/sample/waveform_scan.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/topology/render_instances.h"
#include "model/topology/track_table.h"
#include "modulation/params/param_manager.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/stem_export/stem_export.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/storage_manager.h"
#include "util/c_string.h"
#include "util/cfunctions.h"
#include "util/etl_string.h"
#include "util/finally.h"
#include "util/functions.h"
#include "util/menu_entry.h"
#include "util/try.h"
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <libdeluge/scheduler.h>
#include <new>

using namespace deluge;
using namespace gui;
using deluge::project::SessionMacroKind;

PLACE_SDRAM_BSS SessionView sessionView{};

namespace {
// Keyboard view's sidebar columns morph to/from the Session colours of the clip's row. The mute colour PadLEDs
// already has; hand it the section colour, unless the clip's row is off-screen and there is nothing to morph to.
void setUpKeyboardSidebarMorph(int32_t clipRow) {
	if (clipRow < 0 || clipRow >= kDisplayHeight) {
		return;
	}
	RGB sidebarRow[kDisplayWidth + kSideBarWidth]{};
	sessionView.drawSectionSquare(clipRow, sidebarRow);
	PadLEDs::enableKeyboardSidebarMorph(sidebarRow[kDisplayWidth + 1]);
}
} // namespace

SessionView::SessionView() {
	xScrollBeforeFollowingAutoExtendingLinearRecording = -1;
	createClip = false;
}

bool SessionView::getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) {
	if (currentUIMode == UI_MODE_VIEWING_RECORD_ARMING) {
		switch (currentSong->persistentView.sessionLayout) {
		case SessionLayoutType::SessionLayoutTypeRows: {
			*cols = 0xFFFFFFFD;
			*rows = 0;
			for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
				Clip* clip = getClipOnScreen(yDisplay);
				if (clip && !clip->armedForRecording) {
					*rows |= (1 << yDisplay);
				}
			}
			break;
		}
		case SessionLayoutType::SessionLayoutTypeGrid: {
			*cols = 0x03; // Only sidebar
			*rows = 0x0;
			break;
		}
		// explicit fallthrough cases
		case SessionLayoutType::SessionLayoutTypeMaxElement:;
		}

		return true;
	}
	else if (playbackHandler.playbackState && currentPlaybackMode == &arrangement) {
		*cols = 0b11;
		return true;
	}
	else {
		return false;
	}
}

bool SessionView::opened() {
	if (playbackHandler.playbackState && currentPlaybackMode == &arrangement) {
		PadLEDs::skipGreyoutFade();
	}

	indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, false);
	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);

	focusRegained();

	return true;
}

void SessionView::focusRegained() {
	viewingRecordArmingActive = false;
	horizontalEncoderPressed = false;
	selectLayout(0); // Make sure we get a valid layout from the loaded file

	bool doingRender = (currentUIMode != UI_MODE_ANIMATION_FADE);
	redrawClipsOnScreen(doingRender); // We want this here, not just in opened(), because after coming back from
	                                  // the preset load browser, need to at least redraw, and also really need to
	                                  // re-render stuff in case note-tails-being-allowed has changed

	// needs to be set before setActiveModControllableTimelineCounter so that midi follow mode can get
	// the right model stack with param (otherwise midi follow mode will think you're still in a clip)
	selectedClipYDisplay = 255;

	ClipNavigationTimelineView::focusRegained();
	view.focusRegained();
	// this could happen if you've just converted an instrument clip to an audio clip
	// using the clip settings menu in grid view and it sent you back to song view
	// and the mod controllable was set to the newly converted audio clip
	// if you're still holding that clip, don't change the active mod controllable
	if (currentUIMode != UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
		view.setActiveModControllableTimelineCounter(currentSong);
	}

	setCentralLEDStates();

	indicator_leds::setLedState(IndicatorLED::BACK, false);

	setLedStates();

	currentSong->persistentView.lastClipInstanceEnteredStartPos = -1;

	// initiate pulsing of selected clip if you're in grid view
	// but only if it's not already running (which is the case when coming back from clip settings menus)
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		if (!gridSelectedClipPulsing) {
			gridPulseSelectedClip();
		}
	}
}

ActionResult SessionView::buttonAction(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;

	// when stem export process has started,
	// do not action anybutton presses except BACK to cancel the process
	if (b != BACK && stemExport.processStarted) {
		return ActionResult::DEALT_WITH;
	}

	OutputType newOutputType;

	if (currentUIMode == UI_MODE_CREATING_CLIP) {
		return clipCreationButtonPressed(b, on);
	}

	// Clip-view button
	if (b == CLIP_VIEW) {
		bool isGridView = currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid;
		if (on
		    && ((currentUIMode == UI_MODE_NONE) || (currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW && isGridView))
		    && playbackHandler.recording != RecordingMode::ARRANGEMENT) {
			transitionToViewForClip(); // May fail if no currentClip
		}
	}

// Song-view button without shift

// Arranger view button, or if there isn't one then song view button
#ifdef arrangerViewButtonX
	else if (b == arrangerView) {
#else
	else if (b == SESSION_VIEW && !Buttons::isShiftButtonPressed()) {
#endif
		bool lastSessionButtonActiveState = sessionButtonActive;
		sessionButtonActive = on;

		// Press with special modes
		if (on) {
			sessionButtonUsed = false;

			// If holding record button...
			if (Buttons::isButtonPressed(deluge::hid::button::RECORD)) {
				Buttons::recordButtonPressUsedUp = true;

				// Make sure we weren't already playing...
				if (!playbackHandler.playbackState) {

					Action* action =
					    actionLogger.getNewAction(ActionType::ARRANGEMENT_RECORD, ActionAddition::NOT_ALLOWED);

					arrangerView.xScrollWhenPlaybackStarted =
					    currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];

					currentSong->clearArrangementBeyondPos(
					    arrangerView.xScrollWhenPlaybackStarted,
					    action); // Want to do this before setting up playback or place new instances
					Error error =
					    currentSong->placeFirstInstancesOfActiveClips(arrangerView.xScrollWhenPlaybackStarted);

					if (error != Error::NONE) {
						display->displayError(error);
						return ActionResult::DEALT_WITH;
					}
					playbackHandler.recording = RecordingMode::ARRANGEMENT;
					playbackHandler.setupPlaybackUsingInternalClock();

					arrangement.playbackStartedAtPos =
					    arrangerView.xScrollWhenPlaybackStarted; // Have to do this after setting up playback

					indicator_leds::blinkLed(IndicatorLED::RECORD, 255, 1);
					indicator_leds::blinkLed(IndicatorLED::SESSION_VIEW, 255, 1);
					sessionButtonUsed = true;
				}
			}

			else if (currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
				if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
					display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
					return ActionResult::DEALT_WITH;
				}

				// Rows are not aligned in grid so we disabled this function, the code below also would need to be
				// aligned
				if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
					display->displayPopup(l10n::get(l10n::String::STRING_FOR_IMPOSSIBLE_FROM_GRID));
					return ActionResult::DEALT_WITH;
				}

				actionLogger.deleteAllLogs();

				Clip* clip = getClipOnScreen(selectedClipYDisplay);
				Output* output = clip->output;
				int32_t instrumentIndex = currentSong->getOutputIndex(output);
				currentSong->persistentView.arrangementYScroll = instrumentIndex - selectedClipPressYDisplay;

				int32_t posPressed = arrangerView.getPosFromSquare(selectedClipPressXDisplay);
				int32_t proposedStartPos = posPressed;

				const deluge::model::InstanceList instances = deluge::model::instances_of(*currentSong, *output);
				int32_t i = instances.first_at_or_after(proposedStartPos) - 1;
				std::optional<deluge::model::InstanceView> otherInstance =
				    i >= 0 && i < instances.size() ? std::optional{instances[i]} : std::nullopt;
				if (otherInstance) {
					if (otherInstance->pos + otherInstance->length > proposedStartPos) {
moveAfterClipInstance:
						proposedStartPos = ((otherInstance->pos + otherInstance->length - 1)
						                        / currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT]
						                    + 1)
						                   * currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];
					}
				}

				// Look at the next instance
				i++;
				otherInstance = i >= 0 && i < instances.size() ? std::optional{instances[i]} : std::nullopt;
				if (otherInstance) {
					if (otherInstance->pos < proposedStartPos + clip->loopLength()) {
						goto moveAfterClipInstance;
					}
				}

				// Make sure it won't be extending beyond numerical limit
				if (proposedStartPos > kMaxSequenceLength - clip->loopLength()) {
					display->displayPopup(
					    deluge::l10n::get(deluge::l10n::String::STRING_FOR_CLIP_WOULD_BREACH_MAX_ARRANGEMENT_LENGTH));
					return ActionResult::DEALT_WITH;
				}

				// If we're here, we're ok! The instance goes in whole, the table republished before the render resumes
				deluge::edits::Context ctx{*currentSong, currentSong->project};
				const std::optional<deluge::project::InstanceId> placed =
				    deluge::edits::writes::insert(ctx, *output, clip, proposedStartPos, clip->loopLength());
				if (!placed) {
					display->displayError(Error::INSUFFICIENT_RAM);
					return ActionResult::DEALT_WITH;
				}
				const std::optional<deluge::model::InstanceView> newInstance =
				    deluge::model::instance_view(*currentSong, *output, *placed);
				arrangement.rowEdited(output, proposedStartPos, proposedStartPos + clip->loopLength(), nullptr,
				                      newInstance ? &*newInstance : nullptr);

				int32_t howMuchLater = proposedStartPos - posPressed;

				arrangerView.xPressed = selectedClipPressXDisplay;
				arrangerView.yPressedEffective = selectedClipPressYDisplay;
				arrangerView.yPressedActual = selectedClipPressYDisplay;
				arrangerView.actionOnDepress = false;
				arrangerView.desiredLength = clip->loopLength();
				arrangerView.originallyPressedClipActualLength = clip->loopLength();
				arrangerView.press_instance(*clip->output, *placed);
				arrangerView.pressedClipInstanceXScrollWhenLastInValidPosition =
				    currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] + howMuchLater;
				arrangerView.pressedClipInstanceOutput = clip->output;
				arrangerView.pressedClipInstanceIsInValidPosition = true;

				currentUIMode = UI_MODE_HOLDING_ARRANGEMENT_ROW;

				arrangerView.repopulateOutputsOnScreen(false);
				arrangerView.putDraggedClipInstanceInNewPosition(output);
				sessionButtonActive = false;
				goToArrangementEditor();
			}
		}
		// Release without special mode
		else if (!on && currentUIMode == UI_MODE_NONE) {
			if (lastSessionButtonActiveState && !sessionButtonActive && !sessionButtonUsed && !gridFirstPadActive()) {
				if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
					currentSong->endInstancesOfActiveClips(playbackHandler.getActualArrangementRecordPos());
					// Must call before calling getArrangementRecordPos(), cos that detaches the cloned Clip
					currentSong->resumeClipsClonedForArrangementRecording();
					playbackHandler.recording = RecordingMode::OFF;
					view.setModLedStates();
					playbackHandler.setLedStates();
				}
				else {
					goToArrangementEditor();
				}

				sessionButtonUsed = false;
			}
		}
	}

	// Affect-entire button
	else if (b == AFFECT_ENTIRE) {
		if (on && currentUIMode == UI_MODE_NONE) {
			currentSong->persistentView.affectEntire = !currentSong->persistentView.affectEntire;
			view.setActiveModControllableTimelineCounter(currentSong);
		}
	}

	// Record button - adds to what MatrixDriver does with it
	else if (b == RECORD) {
		if (on) {
			if (isNoUIModeActive()) {
				uiTimerManager.setTimer(TimerName::UI_SPECIFIC, 500);
				view.blinkOn = true;
			}
			// trigger stem export when pressing record while holding save
			else if (isUIModeActive(UI_MODE_HOLDING_SAVE_BUTTON)) {
				if (playbackHandler.isEitherClockActive() || playbackHandler.recording != RecordingMode::OFF) {
					display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_EXPORT_STEMS));
				}
				else {
					stemExport.startStemExportProcess(StemExportType::CLIP);
					return ActionResult::DEALT_WITH;
				}
			}
			else {
				goto notDealtWith;
			}
		}
		else {
			viewingRecordArmingActive = false;
			if (isUIModeActive(UI_MODE_VIEWING_RECORD_ARMING)) {
				exitUIMode(UI_MODE_VIEWING_RECORD_ARMING);
				PadLEDs::reassessGreyout(false);
				requestRendering(this, 0, 0xFFFFFFFF);
			}
			else {
				goto notDealtWith;
			}
		}
		return ActionResult::NOT_DEALT_WITH; // Make the MatrixDriver do its normal thing with it too
	}

	// cancel stem export process
	else if (b == BACK && isUIModeActive(UI_MODE_STEM_EXPORT)) {
		if (on) {
			(void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::CancelStemExport);
		}
	}

	// Overwrite to allow not showing zoom level in grid
	else if (b == X_ENC) {
		horizontalEncoderPressed = on;
		if (on) {
			// Show current zoom level
			if (isNoUIModeActive()
			    && (currentSong->persistentView.sessionLayout != SessionLayoutType::SessionLayoutTypeGrid)) {
				displayZoomLevel();
			}

			enterUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON);
		}

		else {
			if (isUIModeActive(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)) {
				if (currentSong->persistentView.sessionLayout != SessionLayoutType::SessionLayoutTypeGrid) {
					display->cancelPopup();
				}
				exitUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON);
			}
		}
	}

	// If save / delete button pressed, delete the Clip!
	else if (b == SAVE && (currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW || gridFirstPadActive())) {
		if (on) {

			if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
				display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
				performActionOnPadRelease = false;
				return ActionResult::DEALT_WITH;
			}

			Clip* clip = getClipForLayout();

			if (clip != nullptr) {
				clipPressEnded();
				removeClip(clip, true);
			}
		}
	}

	// Select encoder button
	else if (b == SELECT_ENC && !Buttons::isShiftButtonPressed()) {
		if (on) {
			if (currentUIMode == UI_MODE_HOLDING_SECTION_PAD) {
				if (performActionOnSectionPadRelease) {
					beginEditingSectionRepeatsNum();
				}
				else {
					currentSong->project.arrangement.sections[sectionPressed].num_repetitions = 0;
					drawSectionRepeatNumber();
				}
			}
			else if (currentUIMode == UI_MODE_HOLDING_STATUS_PAD) {
				context_menu::clip_settings::clipSettings.setupAndCheckAvailability();
				openUI(&context_menu::clip_settings::clipSettings);
			}
			else if (currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
				actionLogger.deleteAllLogs();
				performActionOnPadRelease = false;

				Clip* clip = getClipForLayout();
				if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
					requestRendering(this, 0xFFFFFFFF, 0xFFFFFFFF);
					if (clip != nullptr) {
						context_menu::clip_settings::clipSettings.clip = clip;
						context_menu::clip_settings::clipSettings.setupAndCheckAvailability();
						openUI(&context_menu::clip_settings::clipSettings);
					}
				}
				else if (clip != nullptr) {
					replaceInstrumentClipWithAudioClip(clip);
				}
			}
			else if (currentUIMode == UI_MODE_NONE) {
				if (session.hasPlaybackActive()) {
					if (session.launchEventAtSwungTickCount) {
						session.cancelAllArming();
						session.cancelAllLaunchScheduling();
						session.lastSectionArmed = 255;
						renderUIsForOled();
						requestRendering(this, 0, 0xFFFFFFFF);
					}
				}
				// open Song FX menu
				//
				// Site 2 of `gui/ui/menu_entry.cpp`'s table.
				// No shift (this arm's `!Buttons::isShiftButtonPressed()` test) and the session view is the root, so
				// main's `SoundEditor::setup` picks `soundEditorRootMenuSongView`
				// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) and
				// `!rootUIIsClipMinderScreen()` is true -- the two legacy expressions
				// `sessionOrArrangerRoot` fuses agree here by construction. `sessionViewRoot` is
				// the narrower fact, and it is what the two `getRootUI() == &sessionView` items
				// in that root read (`MenuContext::is_session_view`).
				(void)deluge::gui::ui::openMenu(/*clip=*/nullptr, /*sourceIndex=*/0,
				                                /*performanceView=*/false,
				                                /*sessionOrArrangerRoot=*/true,
				                                /*sessionViewRoot=*/true, /*kitGlobalFx=*/false);
			}
		}
	}

	// Which-instrument-type buttons
	else if (b == SYNTH) {
		newOutputType = OutputType::SYNTH;

changeOutputType:
		if (on && currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW && !Buttons::isShiftButtonPressed()) {

			performActionOnPadRelease = false;

			if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
				display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
				return ActionResult::DEALT_WITH;
			}

			Clip* clip = getClipForLayout();

			if (clip != nullptr) {
				// Don't allow converting audio clip to instrument clip
				if (clip->type == ClipType::AUDIO) {
					display->displayPopup(l10n::get(l10n::String::STRING_FOR_CANT_CONVERT_TYPE));
					requestRendering(this, 1 << selectedClipYDisplay, 0);
				}
				else {

					InstrumentClip* instrumentClip = (InstrumentClip*)clip;
					Instrument* instrument = (Instrument*)instrumentClip->output;

					// don't allow clip type change if clip is not empty
					// only impose this restriction if switching to/from kit clip
					if (((instrument->type == OutputType::KIT) || (newOutputType == OutputType::KIT))
					    && (!clip->isEmpty() || !clip->output->isEmpty())) {
						return ActionResult::DEALT_WITH;
					}

					// If load button held, open the preset load browser
					if (Buttons::isButtonPressed(deluge::hid::button::LOAD)) {

						// Can't do that for MIDI or CV Clips though
						if (newOutputType == OutputType::MIDI_OUT || newOutputType == OutputType::CV) {
							goto doActualSimpleChange;
						}

						actionLogger.deleteAllLogs();

						currentUIMode = UI_MODE_NONE;
						selectedClipYDisplay = 255;

						(void)deluge::gui::ui::openPresetLoadBrowser(newOutputType, *instrument, nullptr);
						// No requestRendering() here, deliberately: the open hands the screen to the
						// preset load browser, which masks this view's rows while it's up, and
						// selectedClipYDisplay was JUST set to 255 above -- the old unconditional
						// requestRendering(this, 1 << selectedClipYDisplay, 0) after this whole if/else
						// would have shifted by 255, undefined behaviour on a 32-bit value, so this
						// branch never usefully redrew anything through that call either.
					}

					// Otherwise, just change the instrument type
					else {
doActualSimpleChange:

						switch (currentSong->persistentView.sessionLayout) {
						case SessionLayoutType::SessionLayoutTypeRows: {
							alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
							ModelStackWithTimelineCounter* modelStack =
							    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, instrumentClip);

							// The redraw cannot run right here: for Synth/Kit, PresetAcquirer::dispatch()
							// only just enqueued the swap, so redrawing now would show the OLD instrument.
							// completeChangeOutputTypeRows() runs it instead, once the swap (if any) has
							// actually happened.
							view.changeOutputType(newOutputType, modelStack, true,
							                      deluge::storage::PresetConsumer::SessionRowsChangeType);
							break;
						}
						case SessionLayoutType::SessionLayoutTypeGrid: {
							if (instrument->type == newOutputType) {
								// Nothing to swap, so nothing to defer, but the row still needs redrawing here.
								requestRendering(this, 1 << selectedClipYDisplay, 0);
							}
							// MIDI and CV allocate a non-audio instrument and read no card, so they stay
							// synchronous -- dispatching them would defer this gesture behind a storage
							// round-trip for nothing. Only Synth/Kit reaches the directory.
							else if (newOutputType == OutputType::MIDI_OUT || newOutputType == OutputType::CV) {
								completeChangeOutputType(newOutputType, instrument);
							}
							else {
								deluge::storage::PresetRequest request{
								    .consumer = deluge::storage::PresetConsumer::SessionChangeType,
								    .outputType = newOutputType,
								    .availability = Availability::INSTRUMENT_UNUSED,
								    .oldInstrument = instrument,
								};
								// A dropped gesture leaves the clip on its existing Instrument and the row
								// showing it; the next button press dispatches again. See
								// PresetAcquirer::dispatch()'s doc.
								(void)deluge::gui::presetAcquirer.dispatch(request);
							}
							break;
						}
						// explicit fallthrough cases
						case SessionLayoutType::SessionLayoutTypeMaxElement:;
						}
					}
				}
			}
		}
	}
	else if (b == KIT) {
		newOutputType = OutputType::KIT;
		goto changeOutputType;
	}
	else if (b == MIDI) {
		newOutputType = OutputType::MIDI_OUT;
		goto changeOutputType;
	}
	else if (b == CV) {
		newOutputType = OutputType::CV;
		goto changeOutputType;
	}
	else if (b == KEYBOARD) {
		if (on && (currentUIMode == UI_MODE_NONE)) {
			performanceViewOpenedByKeyboard();
			changeRootUI(&performanceView);
		}
	}
	else if (b == Y_ENC) {
		if (on && !Buttons::isShiftButtonPressed()) {
			UI* currentUI = getCurrentUI();
			bool isOLEDSessionView = (currentUI == &sessionView || currentUI == &arrangerView);
			// only display pop-up if we're using 7SEG or we're not currently in Song / Arranger View
			if (!isOLEDSessionView) {
				currentSong->displayCurrentRootNoteAndScaleName();
			}
		}
	}
	else {
notDealtWith:
		return TimelineView::buttonAction(b, on);
	}

	return ActionResult::DEALT_WITH;
}

bool SessionView::completeChangeOutputTypeRows(OutputType newOutputType, InstrumentClip* clip, bool doBlink,
                                               const deluge::storage::AcquireResult* acquired) {
	bool success = view.completeChangeOutputType(newOutputType, clip, doBlink, acquired);
	// selectedClipYDisplay is read live, not carried from dispatch time: it names WHICH ROW to
	// invalidate, not anything the acquisition itself depends on, so redrawing wherever the clip
	// actually is now is more correct than redrawing wherever it was when the gesture was made.
	requestRendering(this, 1 << selectedClipYDisplay, 0);
	return success;
}

void SessionView::completeChangeOutputType(OutputType newOutputType, Instrument* oldInstrument,
                                           const deluge::storage::AcquireResult* acquired) {
	Instrument* newInstrument = (acquired != nullptr) ? currentSong->applyChangeOutputType(oldInstrument, *acquired)
	                                                  : currentSong->changeOutputType(oldInstrument, newOutputType);
	if (newInstrument) {
		// The held clip has the new instrument now, so its section name is drawn with it
		view.displayOutputName(newInstrument, true, newInstrument->getActiveClip());
		view.setActiveModControllableTimelineCounter(newInstrument->getActiveClip());
	}
	// Read live rather than snapshotted, for the same reason completeChangeOutputTypeRows() does:
	// this only names WHICH ROW to invalidate.
	requestRendering(this, 1 << selectedClipYDisplay, 0);
}

void SessionView::goToArrangementEditor() {
	currentSong->persistentView.xZoomForReturnToSongView = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
	currentSong->persistentView.xScrollForReturnToSongView = currentSong->persistentView.xScroll[NAVIGATION_CLIP];
	changeRootUI(&arrangerView);
}

void SessionView::beginEditingSectionRepeatsNum() {
	performActionOnSectionPadRelease = false;
	drawSectionRepeatNumber();
	uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
}

ActionResult SessionView::padAction(int32_t xDisplay, int32_t yDisplay, int32_t on) {
	// don't interact with sidebar if VU Meter is displayed
	// and you're in the volume/pan mod knob mode (0)
	if (xDisplay >= kDisplayWidth && view.knobFocus().vu_meter && (view.knobMode() == 0)) {
		return ActionResult::DEALT_WITH;
	}

	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		return gridHandlePads(xDisplay, yDisplay, on);
	}

	Clip* clip = getClipOnScreen(yDisplay);
	int32_t clipIndex = yDisplay + currentSong->persistentView.songViewYScroll;

	// If we tapped on a Clip's main pads...
	if (xDisplay < kDisplayWidth) {

		// Press down
		if (on) {

			Buttons::recordButtonPressUsedUp = true;

			if (currentUIMode == UI_MODE_VIEWING_RECORD_ARMING) {
				goto holdingRecord;
			}

			// If no Clip previously pressed...
			if (currentUIMode == UI_MODE_NONE) {

				// If they're holding down the record button...
				if (Buttons::isButtonPressed(deluge::hid::button::RECORD)) {

holdingRecord:
					// If doing recording stuff, create a "pending overdub".
					// We may or may not be doing a tempoless record and need to finish that up.
					if (playbackHandler.playbackState && currentPlaybackMode == &session) {

						Clip* sourceClip = getClipOnScreen(yDisplay + 1);

						if (!sourceClip) {
							return ActionResult::DEALT_WITH;
						}

						// If already has a pending overdub, get out
						if (currentSong->getPendingOverdubWithOutput(sourceClip->output)) {
							return ActionResult::DEALT_WITH;
						}

						if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
							display->displayPopup(
							    deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
							return ActionResult::DEALT_WITH;
						}

						int32_t clipIndex = yDisplay + currentSong->persistentView.songViewYScroll + 1;

						// If source clip currently recording, arm it to stop (but not if tempoless recording)
						if (playbackHandler.isEitherClockActive() && sourceClip->getCurrentlyRecordingLinearly()
						    && sourceClip->armState == ArmState::OFF) {
							session.toggleClipStatus(sourceClip, &clipIndex, false, kInternalButtonPressLatency);
						}

						OverDubType newOverdubNature =
						    (xDisplay < kDisplayWidth) ? OverDubType::Normal : OverDubType::ContinuousLayering;
						Clip* overdub =
						    currentSong->createPendingNextOverdubBelowClip(sourceClip, clipIndex, newOverdubNature);
						if (overdub) {

							session.scheduleOverdubToStartRecording(overdub, sourceClip);

							if (playbackHandler.recording == RecordingMode::OFF) {
								playbackHandler.recording = RecordingMode::NORMAL;
								playbackHandler.setLedStates();
							}

							// Since that was all effective, let's exit out of UI_MODE_VIEWING_RECORD_ARMING too
							if (currentUIMode == UI_MODE_VIEWING_RECORD_ARMING) {
								uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
								currentUIMode = UI_MODE_NONE;
								PadLEDs::reassessGreyout(false);
								requestRendering(this, 0, 0xFFFFFFFF);
							}

							// If we were doing a tempoless record, now's the time to stop that and restart playback
							if (!playbackHandler.isEitherClockActive()) {
								playbackHandler.finishTempolessRecording(true, kInternalButtonPressLatency, false);
							}
						}
						else if (currentSong->anyClipsSoloing) {
							display->displayPopup(deluge::l10n::get(
							    deluge::l10n::String::STRING_FOR_CANT_CREATE_OVERDUB_WHILE_CLIPS_SOLOING));
						}
					}
				}

				// If Clip present here...
				else if (clip) {

					// If holding down tempo knob...
					if (Buttons::isButtonPressed(deluge::hid::button::TEMPO_ENC)) {
						playbackHandler.grabTempoFromClip(clip);
					}

					// If it's a pending overdub, delete it
					else if (clip->isPendingOverdub) {
removePendingOverdub:

						removeClip(getClipOnScreen(yDisplay));
						session.justAbortedSomeLinearRecording();
					}

					// Or, normal action - select the pressed Clip
					else {

						selectedClipYDisplay = yDisplay;
						// This is only interresting for changing colour
						clipWasSelectedWithShift = Buttons::isShiftButtonPressed();
						beginHoldingClipPress(clip, xDisplay, yDisplay);
					}
				}

				// Otherwise, try and create one
				else {

					if (Buttons::isButtonPressed(deluge::hid::button::RECORD)) {
						return ActionResult::DEALT_WITH;
					}

					// if (possiblyCreatePendingNextOverdub(clipIndex, OverdubType::EXTENDING)) return
					// ActionResult::DEALT_WITH;

					OutputType toCreate;
					if (FlashStorage::defaultUseLastClipType && lastTypeCreated != OutputType::NONE) {
						toCreate = lastTypeCreated;
					}
					else {
						toCreate = FlashStorage::defaultNewClipType;
					}

					// we can't create CV or Audio Clip's first because audio clips can't be subsequently converted
					// to other clip types (yet) and CV clips will block creating any other clips after two CV clips are
					// created
					if (toCreate == OutputType::NONE || toCreate == OutputType::CV || toCreate == OutputType::AUDIO) {
						toCreate = OutputType::SYNTH;
					}

					// Synth/Kit need a preset off the card (what setPresetOrNextUnlaunchedOne() takes), so
					// InstrumentLoad acquires it and completeNewTrack() runs the whole create-and-hold
					// sequence once it lands. MIDI allocates a non-audio instrument and reads no card, so
					// it stays synchronous.
					// The dispatch itself carries no answer, so this returns ActionResult::DEALT_WITH
					// regardless.
					//
					// The pad is down right now on BOTH paths, so the press is marked held for both: the
					// synchronous one cannot see a release in between, so it always finds it held and
					// enters the held mode. What it replaces is kept, for a refused dispatch to put back.
					const NewTrackPress pressBefore = newTrackPress_;
					const int32_t pressXBefore = newTrackPressX_;
					const int32_t pressYBefore = newTrackPressY_;
					const uint32_t pressTimeBefore = newTrackPressTime_;
					newTrackPress_ = NewTrackPress::Held;
					newTrackPressX_ = xDisplay;
					newTrackPressY_ = yDisplay;
					newTrackPressTime_ = AudioEngine::audioSampleTimer;
					if (toCreate == OutputType::SYNTH || toCreate == OutputType::KIT) {
						deluge::storage::PresetRequest request{
						    .consumer = deluge::storage::PresetConsumer::SessionNewTrack,
						    .outputType = toCreate,
						    .availability = Availability::INSTRUMENT_UNUSED,
						    .yPressed = yDisplay,
						    .xPressed = xDisplay,
						    .clipIndex = clipIndex,
						    // Snapshotted here rather than read live in the completion, which runs
						    // after a card read.
						    .shiftHeld = Buttons::isShiftButtonPressed(),
						};
						// A refused gesture creates nothing, which is what the pad already showed, and its press
						// must not stand in for the one still waiting on its own completion. See
						// PresetAcquirer::dispatch()'s doc.
						if (!deluge::gui::presetAcquirer.dispatch(request)) {
							newTrackPress_ = pressBefore;
							newTrackPressX_ = pressXBefore;
							newTrackPressY_ = pressYBefore;
							newTrackPressTime_ = pressTimeBefore;
						}
						return ActionResult::DEALT_WITH;
					}
					completeNewTrack(toCreate, xDisplay, yDisplay, clipIndex, Buttons::isShiftButtonPressed());
					return ActionResult::DEALT_WITH;
				}
			}

			// If Clip previously already pressed, clone it to newly-pressed row
			else if (currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
				if (selectedClipYDisplay != yDisplay && performActionOnPadRelease) {

					if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
						display->displayPopup(
						    deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
						return ActionResult::DEALT_WITH;
					}

					cloneClip(selectedClipYDisplay, yDisplay);
					goto justEndClipPress;
				}
			}

			else if (currentUIMode == UI_MODE_MIDI_LEARN) {
				if (clip) {

					// AudioClip
					if (clip->type == ClipType::AUDIO) {
						if (!learningFromMenu_) {
							view.endMIDILearn();
						}
						gui::context_menu::audioInputSelector.audioOutput = (AudioOutput*)clip->output;
						gui::context_menu::audioInputSelector.setupAndCheckAvailability();
						openUI(&gui::context_menu::audioInputSelector);
					}

					// InstrumentClip
					else {
midiLearnMelodicInstrumentAction:

						view.instrumentMidiLearnPadPressed(on, (Instrument*)clip->output);
					}
				}
			}
		}

		// Release
		else {
			// If Clip was pressed before...
			if (isUIModeActive(UI_MODE_CLIP_PRESSED_IN_SONG_VIEW)) {

				// Stop stuttering if we are
				if (isUIModeActive(UI_MODE_STUTTERING)) {
					view.endKnobsStutter();
				}

				// A song load releases held pads before it takes the UIs down; the tap must not enter a clip then.
				if (performActionOnPadRelease && xDisplay == selectedClipPressXDisplay
				    && AudioEngine::audioSampleTimer - selectedClipTimePressed < kShortPressTime
				    && !songLoader.isLoadingSong()) {

					// Not allowed if recording arrangement
					if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
						display->displayPopup(
						    deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
						goto justEndClipPress;
					}

					// Enter Clip
					Clip* clip = getClipOnScreen(selectedClipYDisplay);
					transitionToViewForClip(clip);
					createClip = false;
				}

				// If doing nothing, at least exit the submode - if this was that initial press
				else {
					if (yDisplay == selectedClipPressYDisplay && xDisplay == selectedClipPressXDisplay) {
justEndClipPress:
						// check if we just created a clip and whether we changed the clip type before releasing the
						// press
						if (createClip) {
							OutputType thisType = getClipForLayout()->output->type;
							if (thisType != lastTypeCreated) {
								lastTypeCreated = thisType;
							}
							createClip = false;
						}

						// and we don't want the loading animation or anything to get stuck onscreen
						clipPressEnded();
					}
				}
			}

			else if (isUIModeActive(UI_MODE_MIDI_LEARN)) {
				if (clip && clip->type == ClipType::INSTRUMENT) {
					requestRendering(this, 1 << yDisplay, 0);
					goto midiLearnMelodicInstrumentAction;
				}
			}

			// Any other release.
			else {
				// The pad that may have started a deferred new-track acquisition is up, so completeNewTrack()
				// must not enter the held-clip mode when it eventually runs -- nothing would ever leave it (see
				// newTrackPress_'s doc). Let go within a tap's length, it is kept as the tap it would have
				// been on an existing clip, timed the same way as the branch above. Only that pad's own
				// release counts: another pad's leaves it held.
				//
				// Not touched in the two branches above either: reaching them means either the
				// completion has already run (it resets the state itself on every path) or another
				// gesture owns the UI mode.
				if (newTrackPress_ == NewTrackPress::Held && xDisplay == newTrackPressX_
				    && yDisplay == newTrackPressY_) {
					const bool tap = AudioEngine::audioSampleTimer - newTrackPressTime_ < kShortPressTime;
					newTrackPress_ = tap ? NewTrackPress::Tapped : NewTrackPress::None;
				}
			}
		}
	}

	// Or, status or section (aka audition) pads
	else {

		if (playbackHandler.playbackState && currentPlaybackMode == &arrangement) {
			if (currentUIMode == UI_MODE_NONE) {
				playbackHandler.switchToSession();
			}
		}

		else {

			if (clip && clip->isPendingOverdub) {
				if (on && !currentUIMode) {
					goto removePendingOverdub;
				}
			}

			// Status pad
			if (xDisplay == kDisplayWidth) {

				// If Clip is present here
				if (clip) {

					return view.clipStatusPadAction(clip, on, yDisplay);
				}
			}

			// Section pad
			else if (xDisplay == kDisplayWidth + 1) {

				if (on && Buttons::isButtonPressed(deluge::hid::button::RECORD)
				    && (!currentUIMode || currentUIMode == UI_MODE_VIEWING_RECORD_ARMING)) {
					Buttons::recordButtonPressUsedUp = true;
					goto holdingRecord;
				}

				// If Clip is present here
				if (clip) {

					switch (currentUIMode) {
					case UI_MODE_MIDI_LEARN:
						view.sectionMidiLearnPadPressed(on, clip->section());
						break;

					case UI_MODE_NONE:
					case UI_MODE_CLIP_PRESSED_IN_SONG_VIEW:
					case UI_MODE_STUTTERING:
						performActionOnPadRelease = false;
						// No break
					case UI_MODE_HOLDING_SECTION_PAD:
						sectionPadAction(yDisplay, on);
						break;
					}
				}
			}
		}
	}

	return ActionResult::DEALT_WITH;
}

void SessionView::clipPressEnded() {
	// End stuttering since this can also end selection
	if (isUIModeActive(UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) && isUIModeActive(UI_MODE_STUTTERING)) {
		view.endKnobsStutter();
	}

	if (isUIModeActive(UI_MODE_HOLDING_SECTION_PAD)) {
		exitUIMode(UI_MODE_HOLDING_SECTION_PAD);
		deluge::hid::display::OLED::removePopup();
	}

	if (currentUIMode == UI_MODE_EXPLODE_ANIMATION) {
		return;
	}
	// needs to be set before setActiveModControllableTimelineCounter so that midi follow mode can get
	// the right model stack with param (otherwise midi follow mode will think you're still in a clip)
	selectedClipYDisplay = 255;
	clipWasSelectedWithShift = false;
	// Cancel copying clip
	if (gridFirstPressedX != -1 && gridFirstPressedY != -1 && gridSecondPressedX != -1 && gridSecondPressedY != -1) {
		display->popupTextTemporary("COPY CANCELED");
	}
	gridResetPresses();

	currentUIMode = UI_MODE_NONE;
	view.setActiveModControllableTimelineCounter(currentSong);
	renderUIsForOled();
	// check UI in case this code is called from performance view
	if (getCurrentUI() == &sessionView) {
		setCentralLEDStates();
	}
}

void SessionView::sectionPadAction(uint8_t y, bool on) {

	Clip* clip = getClipOnScreen(y);

	if (!clip) {
		return;
	}

	if (on) {

		if (isNoUIModeActive()) {
			// If user wanting to change Clip's section
			if (Buttons::isShiftButtonPressed()) {

				// Not allowed if recording arrangement
				if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
					display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
					return;
				}

				actionLogger.deleteAllLogs();

				uint8_t oldSection = clip->section();

				clip->setSection(255);

				bool sectionUsed[kMaxNumSections];
				memset(sectionUsed, 0, sizeof(sectionUsed));

				for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
					Clip* thisClip = currentSong->live.clips.session_clips[c];

					if (thisClip->section() < kMaxNumSections) {
						sectionUsed[thisClip->section()] = true;
					}
				}

				// Mark first unused section as available
				for (int32_t i = 0; i < kMaxNumSections; i++) {
					if (!sectionUsed[i]) {
						sectionUsed[i] = true;
						break;
					}
				}

				do {
					oldSection = (oldSection + 1) % kMaxNumSections;
				} while (!sectionUsed[oldSection]);

				// Persistent section write (the view keeps the next-available-section computation above).
				deluge::edits::Context sectionCtx{*currentSong, currentSong->project};
				deluge::edits::SetClipSection sectionEdit{clip, oldSection};
				deluge::edits::apply(sectionCtx, sectionEdit);

				// use root UI in case this is called from performanceView
				requestRendering(getRootUI(), 0, 1 << y);
			}

			else {
				enterUIMode(UI_MODE_HOLDING_SECTION_PAD);
				performActionOnSectionPadRelease = true;
				sectionPressed = clip->section();
				uiTimerManager.setTimer(TimerName::UI_SPECIFIC, 300);
			}
		}
	}

	// Or, triggering actual section play, with de-press
	else {

		if (isUIModeActive(UI_MODE_HOLDING_SECTION_PAD)) {
			if (!Buttons::isShiftButtonPressed() && performActionOnSectionPadRelease) {
				session.armSection(sectionPressed, kInternalButtonPressLatency);
			}
			exitUIMode(UI_MODE_HOLDING_SECTION_PAD);
			deluge::hid::display::OLED::removePopup();
			uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		}

		else if (isUIModeActive(UI_MODE_CLIP_PRESSED_IN_SONG_VIEW)) {
			session.armSection(clip->section(), kInternalButtonPressLatency);
		}
	}
}

ActionResult SessionView::timerCallback() {
	switch (currentUIMode) {

	case UI_MODE_HOLDING_SECTION_PAD:
		beginEditingSectionRepeatsNum();
		break;

	case UI_MODE_NONE:
		if (Buttons::isButtonPressed(deluge::hid::button::RECORD)) {
			if (currentSong->persistentView.sessionLayout != SessionLayoutType::SessionLayoutTypeGrid
			    || (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid
			        && gridModeActive == SessionGridModeLaunch)) {
				enterUIMode(UI_MODE_VIEWING_RECORD_ARMING);
				viewingRecordArmingActive = true;
				PadLEDs::reassessGreyout(false);
			}
		}
		break;
	}

	if (currentUIMode == UI_MODE_VIEWING_RECORD_ARMING || viewingRecordArmingActive) {
		requestRendering(this, 0, 0xFFFFFFFF);
		view.blinkOn = !view.blinkOn;
		uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kFastFlashTime);
	}

	return ActionResult::DEALT_WITH;
}

void SessionView::drawSectionRepeatNumber() {
	int32_t number = currentSong->project.arrangement.sections[sectionPressed].num_repetitions;
	char const* outputText;
	{
		char buffer[21];
		if (number == -2) {
			outputText = "Launch \nexclusively"; // Need line break to match format of next label.
		}
		else if (number == -1) {
			outputText = "Launch non-\nexclusively"; // Need line break cos line splitter doesn't deal with hyphens.
		}
		else {
			outputText = buffer;
			strcpy(buffer, "Repeats: ");
			if (number == 0) {
				strcpy(&buffer[9], "infinite");
			}
			else {
				intToString(number, &buffer[9]);
			}
		}

		if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
			display->popupText(outputText);
		}
		else {
			display->popupTextTemporary(outputText);
		}
	}
}

void SessionView::commandChangeSectionRepeats(int8_t offset) {
	if (performActionOnSectionPadRelease) {
		beginEditingSectionRepeatsNum();
	}
	else {
		int16_t* numRepetitions = &currentSong->project.arrangement.sections[sectionPressed].num_repetitions;
		*numRepetitions += offset;
		if (*numRepetitions > 9999) {
			*numRepetitions = 9999;
		}
		else if (*numRepetitions < -2) {
			*numRepetitions = -2;
		}
		drawSectionRepeatNumber();
	}
}

void SessionView::commandChangeClipPreset(int8_t offset) {
	performActionOnPadRelease = false;

	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
		return;
	}

	Clip* clip = getClipForLayout();

	if (clip == nullptr) {
		return;
	}

	if (clip->type == ClipType::INSTRUMENT) {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);

		switch (currentSong->persistentView.sessionLayout) {
		case SessionLayoutType::SessionLayoutTypeRows: {
			view.navigateThroughPresetsForInstrumentClip(offset, modelStack, true);
			break;
		}
		case SessionLayoutType::SessionLayoutTypeGrid: {
			Output* oldOutput = clip->output;
			// Song::navigateThroughPresetsForInstrument() branches internally: MIDI/CV just re-channels
			// the existing Instrument and reads no card, so it stays synchronous.
			if (oldOutput->type == OutputType::MIDI_OUT || oldOutput->type == OutputType::CV) {
				completeNavigate(offset, oldOutput);
				break;
			}
			deluge::storage::PresetRequest request{
			    .consumer = deluge::storage::PresetConsumer::SessionNavigate,
			    .outputType = oldOutput->type,
			    .availability = Availability::INSTRUMENT_UNUSED,
			    .offset = offset,
			    .doBlink = true,
			    .oldInstrument = (Instrument*)oldOutput,
			};
			// A dropped gesture leaves the clip on the preset it already had; nothing to undo, and the
			// next encoder tick dispatches again. See PresetAcquirer::dispatch()'s doc.
			(void)deluge::gui::presetAcquirer.dispatch(request);
			break;
		}
		// explicit fallthrough cases
		case SessionLayoutType::SessionLayoutTypeMaxElement:;
		}
	}
	else {
		auto ao = (AudioOutput*)clip->output;
		deluge::edits::scrollAudioModeFor(*ao, offset);
	}
}

void SessionView::completeNavigate(int32_t offset, Output* oldOutput, const deluge::storage::AcquireResult* acquired) {
	Output* newOutput = (acquired != nullptr)
	                        ? currentSong->applyNavigateThroughPresets(static_cast<Instrument*>(oldOutput), *acquired)
	                        : currentSong->navigateThroughPresetsForInstrument(oldOutput, offset, getClipForLayout());
	if (oldOutput != newOutput) {
		view.setActiveModControllableTimelineCounter(newOutput->getActiveClip());
		requestRendering(this, 0xFFFFFFFF, 0xFFFFFFFF);
	}
}

void SessionView::commandChangeCurrentSectionRepeats(int8_t offset) {
	if (session.hasPlaybackActive()) {
		if (session.launchEventAtSwungTickCount) {
			editNumRepeatsTilLaunch(offset);
		}
		else if (offset > 0) {
			session.userWantsToArmNextSection(1);
		}
	}
}

void SessionView::commandChangeLayout(int8_t offset) {
	return selectLayout(offset);
}

void SessionView::selectEncoderAction(int8_t offset) {
	switch (currentUIMode) {
	case UI_MODE_HOLDING_SECTION_PAD:
		return commandChangeSectionRepeats(offset);
	case UI_MODE_CLIP_PRESSED_IN_SONG_VIEW:
		return commandChangeClipPreset(offset);
	case UI_MODE_NONE:
		if (sessionButtonActive) {
			// TODO: this "held button consumed so no action on release" -logic really needs
			// to be abstracted somehow. Maybe something like Button::consumeButtonPress() which
			// removes it from buttonState[] and causes the button-up not to trigger an action?
			sessionButtonUsed = true;
			return commandChangeLayout(offset);
		}
		else {
			return commandChangeCurrentSectionRepeats(offset);
		}
	}
}

void SessionView::editNumRepeatsTilLaunch(int32_t offset) {
	session.numRepeatsTilLaunch += offset;
	if (session.numRepeatsTilLaunch < 1) {
		session.numRepeatsTilLaunch = 1;
	}
	else if (session.numRepeatsTilLaunch > 9999) {
		session.numRepeatsTilLaunch = 9999;
	}
	else {
		renderUIsForOled();
	}
}

ActionResult SessionView::horizontalEncoderAction(int32_t offset) {
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		return gridHandleScroll(offset, 0);
	}

	// So long as we're not in a submode...
	if (isNoUIModeActive()) {

		// Or, if the shift key is pressed
		if (Buttons::isShiftButtonPressed()) {
			// Tell the user why they can't resize
			indicator_leds::indicateAlertOnLed(IndicatorLED::CLIP_VIEW);
			return ActionResult::DEALT_WITH;
		}
	}

	return ClipNavigationTimelineView::horizontalEncoderAction(offset);
}

ActionResult SessionView::verticalEncoderAction(int32_t offset) {

	if (currentUIMode == UI_MODE_NONE && Buttons::isButtonPressed(deluge::hid::button::Y_ENC)) {
		currentSong->commandTranspose(offset);
	}
	else if (currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW
	         || currentUIMode == UI_MODE_VIEWING_RECORD_ARMING || learningFromMenu_) {

		// Change row colour by pressing row & shift - same shortcut as in clip view.
		if (currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW
		    && (Buttons::isShiftButtonPressed() || clipWasSelectedWithShift)) {

			Clip* clip = getClipOnScreen(selectedClipYDisplay);
			if (!clip)
				return ActionResult::NOT_DEALT_WITH;

			deluge::edits::Context colourCtx{*currentSong, currentSong->project};
			deluge::edits::SetClipColour colourEdit{*deluge::edits::clipAddressFor(*clip), offset};
			deluge::edits::apply(colourCtx, colourEdit);

			requestRendering(this, 1 << selectedClipYDisplay, 0);

			return ActionResult::DEALT_WITH;
		}

		if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
			// For safety, is used in verticalScrollOneSquare on clip copy

			return gridHandleScroll(0, offset);
		}

		return verticalScrollOneSquare(offset);
	}

	return ActionResult::DEALT_WITH;
}

ActionResult SessionView::verticalScrollOneSquare(int32_t direction) {

	if (direction == 1) {
		if (currentSong->persistentView.songViewYScroll >= std::ssize(currentSong->live.clips.session_clips) - 1) {
			return ActionResult::DEALT_WITH;
		}
	}
	else {
		if (currentSong->persistentView.songViewYScroll <= 1 - kDisplayHeight) {
			return ActionResult::DEALT_WITH;
		}
	}

	// Drag Clip along with scroll if one is selected
	if (isUIModeActive(UI_MODE_CLIP_PRESSED_IN_SONG_VIEW)) {

		performActionOnPadRelease = false;

		// Not allowed if recording arrangement
		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
			return ActionResult::DEALT_WITH;
		}

		int32_t oldIndex = selectedClipYDisplay + currentSong->persistentView.songViewYScroll;

		if (direction == 1) {
			if (oldIndex >= std::ssize(currentSong->live.clips.session_clips) - 1) {
				return ActionResult::DEALT_WITH;
			}
		}
		else {
			if (oldIndex <= 0) {
				return ActionResult::DEALT_WITH;
			}
		}

		int32_t newIndex = oldIndex + direction;
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::MoveClip move{deluge::project::ClipId{currentSong->live.clips.session_clips[oldIndex]->id()},
		                             newIndex};
		(void)deluge::edits::apply(ctx, move,
		                           deluge::edits::StepOpening{.type = ActionType::CLIP_EDIT,
		                                                      .addition = ActionAddition::NOT_ALLOWED,
		                                                      .break_history_without_step = true});
	}

	currentSong->persistentView.songViewYScroll += direction;
	redrawClipsOnScreen();

	if (isUIModeActive(UI_MODE_VIEWING_RECORD_ARMING)) {
		PadLEDs::reassessGreyout(true);
	}

	return ActionResult::DEALT_WITH;
}

bool SessionView::renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (!image) {
		return true;
	}

	if (view.potentiallyRenderVUMeter(image)) {
		return true;
	}

	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		return gridRenderSidebar(whichRows, image, occupancyMask);
	}

	for (int32_t i = 0; i < kDisplayHeight; i++) {
		if (whichRows & (1 << i)) {
			drawStatusSquare(i, image[i]);
			drawSectionSquare(i, image[i]);
		}
	}

	return true;
}

void SessionView::drawStatusSquare(uint8_t yDisplay, RGB thisImage[]) {
	RGB& thisColour = thisImage[kDisplayWidth];

	Clip* clip = getClipOnScreen(yDisplay);

	// If no Clip, black
	if (!clip) {
		thisColour = colours::black;
	}
	else {
		thisColour = view.getClipMuteSquareColour(clip, thisColour);
	}
}

void SessionView::drawSectionSquare(uint8_t yDisplay, RGB thisImage[]) {
	RGB& thisColour = thisImage[kDisplayWidth + 1];

	Clip* clip = getClipOnScreen(yDisplay);

	// If no Clip, black
	if (!clip) {
		thisColour = colours::black;
	}
	else {
		if (view.midiLearnFlashOn
		    && currentSong->project.mappings.find(deluge::project::SectionLaunchTarget{clip->section()}) != nullptr) {
			thisColour = colours::midi_command;
		}

		else {
			thisColour = defaultClipSectionColours[clip->section()];

			// If user assigning MIDI controls and has this section selected, flash to half brightness
			if (view.midiLearnFlashOn && currentSong && view.isLearningSection(clip->section())) {
				thisColour = thisColour.dim();
			}
		}
	}
}

// @p acquired is what InstrumentLoad acquired for this gesture, or what a scenario's own fixture loader did: this
// reads no card of its own.
Error setPresetOrNextUnlaunchedOne(InstrumentClip* clip, OutputType outputType, bool* instrumentAlreadyInSong,
                                   bool copyDrumsFromClip, const deluge::storage::AcquireResult& acquired) {
	if (acquired.error != Error::NONE) {
		return acquired.error;
	}
	Instrument* newInstrument = acquired.instrument;
	const bool isHibernating = acquired.wasHibernating;
	*instrumentAlreadyInSong = acquired.alreadyInSong;
	if (isHibernating) {
		currentSong->removeInstrumentFromHibernationList(newInstrument);
	}

	if (copyDrumsFromClip) {
		Error error = clip->setAudioInstrument(newInstrument, currentSong, true, nullptr); // Does a setupPatching()
		if (error != Error::NONE) {
			// setAudioInstrument failed (most likely INSUFFICIENT_RAM while loading the kit's samples). Release the
			// Instrument we just brought in so it doesn't leak - delete it, or return it to the hibernation list if
			// it's been edited. One that was already an active Output in the song is left untouched, and a preset
			// InstrumentLoad parsed is released by its delivery.
			if (!*instrumentAlreadyInSong && !acquired.loadedFromFile) {
				currentSong->deleteOrAddToHibernationListOutput(newInstrument);
			}
			return error;
		}

		if (outputType == OutputType::KIT) {

			alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStack =
			    setupModelStackWithSong(modelStackMemory, currentSong)->addTimelineCounter(clip);

			clip->setupAsNewKitClipIfNecessary(modelStack);
		}
	}
	else {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithSong(modelStackMemory, currentSong)->addTimelineCounter(clip);
		Error error = clip->changeInstrument(modelStack, newInstrument, nullptr, InstrumentRemoval::NONE);
		if (error != Error::NONE) {
			display->displayPopup(l10n::get(l10n::String::STRING_FOR_SWITCHING_TO_TRACK_FAILED));
		}

		if (newInstrument->type == OutputType::KIT) {
			clip->yScroll = 0;
		}
	}

	return Error::NONE;
}

constexpr float colourStep = 22.5882352941;
static float lastColour = 192 - colourStep + 1;

Clip* SessionView::createNewClip(OutputType outputType, int32_t yDisplay,
                                 const deluge::storage::AcquireResult* acquired) {
	Clip* clip = nullptr;
	switch (outputType) {
	case OutputType::AUDIO:
		if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
			clip = gridCreateAudioClipWithNewTrack();
		}
		else {
			clip = createNewAudioClip(yDisplay);
		}
		break;
	default:
		if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
			clip = gridCreateInstrumentClipWithNewTrack(outputType, acquired);
		}
		else {
			clip = createNewInstrumentClip(outputType, yDisplay, acquired);
		}
		break;
	}

	return clip;
}

Clip* SessionView::createNewAudioClip(int32_t yDisplay) {
	actionLogger.deleteAllLogs();

	// Allocate memory for audio clip
	void* clipMemory = deluge::memory::alloc_fast(sizeof(AudioClip));
	if (clipMemory == nullptr) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return nullptr;
	}

	// Create the audio clip and ParamManager
	AudioClip* newClip = new (clipMemory) AudioClip(*currentSong);

	// suss output
	if (!createNewTrackForAudioClip(newClip)) {
		newClip->~AudioClip();
		delugeDealloc(clipMemory);
		display->displayError(Error::INSUFFICIENT_RAM);
		return nullptr;
	}

	// Give the new clip its stuff
	setupNewClip(newClip);

	// Insert and Resync New Clip
	if (!insertAndResyncNewClip(newClip, yDisplay)) {
		newClip->~AudioClip();
		delugeDealloc(clipMemory);
		display->displayError(Error::INSUFFICIENT_RAM);
		return nullptr;
	}

	return newClip;
}

void SessionView::beginHoldingClipPress(Clip* clip, int32_t xDisplay, int32_t yDisplay) {
	selectedClipPressYDisplay = yDisplay;
	// we've either created or selected a clip, so set it to be current
	currentSong->setCurrentClip(clip);
	currentUIMode = UI_MODE_CLIP_PRESSED_IN_SONG_VIEW;
	selectedClipPressXDisplay = xDisplay;
	performActionOnPadRelease = true;
	selectedClipTimePressed = AudioEngine::audioSampleTimer;
	view.setActiveModControllableTimelineCounter(clip);
	view.displayOutputName(clip->output, true, clip);
}

// Synth/Kit arrive here from InstrumentLoad once the acquisition has landed, with `acquired` set; MIDI
// is called inline. createNewInstrumentClip() takes what was acquired and reads no card of its own.
void SessionView::completeNewTrack(OutputType type, int32_t xDisplay, int32_t yDisplay, int32_t clipIndex,
                                   bool shiftHeld, const deluge::storage::AcquireResult* acquired) {
	Clip* clip = createNewInstrumentClip(type, yDisplay, acquired);
	// The press state is this gesture's only if it was made on this gesture's pad: a later new-track press, queued
	// behind this one, overwrites it, and is left for its own completion. Ours is over whatever happens below.
	NewTrackPress press = NewTrackPress::None;
	if (xDisplay == newTrackPressX_ && yDisplay == newTrackPressY_) {
		press = newTrackPress_;
		newTrackPress_ = NewTrackPress::None;
	}
	if (!clip) {
		return;
	}

	lastTypeCreated = clip->output->type;
	createClip = true;

	int32_t numClips = std::ssize(currentSong->live.clips.session_clips);
	if (clipIndex < 0) {
		clipIndex = 0;
	}
	else if (clipIndex >= numClips) {
		clipIndex = numClips - 1;
	}

	// This is only interresting for changing colour. Taken from the dispatch-time snapshot, not read
	// live: the synchronous path read it a few instructions after the press, and the dispatched one
	// gets here a whole card read later, by which time SHIFT may have been pressed or released.
	clipWasSelectedWithShift = shiftHeld;
	selectedClipYDisplay = clipIndex - currentSong->persistentView.songViewYScroll;
	requestRendering(this, 0, 1 << selectedClipYDisplay);

	if (currentSong->persistentView.sessionLayout != SessionLayoutType::SessionLayoutTypeRows) {
		return;
	}
	// Only enter the held mode if the pad is still down. On the dispatched path the release can already have been
	// consumed while the acquisition was in flight, and nothing would ever leave a held mode entered after it (see
	// newTrackPress_'s doc). The synchronous path always finds it held, so it always enters the held mode too.
	switch (press) {
	case NewTrackPress::None:
		return;
	case NewTrackPress::Held:
		beginHoldingClipPress(clip, xDisplay, yDisplay);
		return;
	case NewTrackPress::Tapped:
		// Only onto an idle song view: a gesture made since the release owns the UI now, and the clip is just made.
		if (getCurrentUI() != this || currentUIMode != UI_MODE_NONE) {
			return;
		}
		// What the press and its quick release would have done had the clip been there: hold it, then the
		// quick-release branch of padAction().
		beginHoldingClipPress(clip, xDisplay, yDisplay);
		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
			createClip = false;
			clipPressEnded();
			return;
		}
		transitionToViewForClip(clip);
		createClip = false;
		return;
	}
}

Clip* SessionView::createNewInstrumentClip(OutputType outputType, int32_t yDisplay,
                                           const deluge::storage::AcquireResult* acquired) {
	actionLogger.deleteAllLogs();

	// Allocate memory for instrument clip
	void* clipMemory = deluge::memory::alloc_fast(sizeof(InstrumentClip));
	if (clipMemory == nullptr) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return nullptr;
	}

	// create the instrument clip and param manager
	InstrumentClip* newClip = new (clipMemory) InstrumentClip(*currentSong);

	// suss output
	if (!createNewTrackForInstrumentClip(outputType, newClip, true, acquired)) {
		newClip->~InstrumentClip();
		delugeDealloc(clipMemory);
		return nullptr;
	}

	// Give the new clip its stuff
	setupNewClip(newClip);

	// Insert and Resync New Clip
	if (!insertAndResyncNewClip(newClip, yDisplay)) {
		newClip->~InstrumentClip();
		delugeDealloc(clipMemory);
		display->displayError(Error::INSUFFICIENT_RAM);
		return nullptr;
	}

	return newClip;
}

bool SessionView::insertAndResyncNewClip(Clip* newClip, int32_t yDisplay) {
	// insert clip at index
	int32_t index = yDisplay + currentSong->persistentView.songViewYScroll;
	if (std::ssize(currentSong->live.clips.session_clips) == 0) {
		// Shouldn't happen (removeClip keeps one), but there's no neighbouring Clip to take a section from
		index = 0;
		newClip->setSection(0);
	}
	else if (index <= 0) {
		index = 0;
		newClip->setSection(currentSong->live.clips.session_clips[0]->section());
		currentSong->persistentView.songViewYScroll++;
	}
	else if (index >= std::ssize(currentSong->live.clips.session_clips)) {
		index = std::ssize(currentSong->live.clips.session_clips);
		newClip->setSection(
		    currentSong->live.clips.session_clips[std::ssize(currentSong->live.clips.session_clips) - 1]->section());
	}
	if (!currentSong->live.clips.session_clips.insertClipAt(newClip, index)) {
		return false;
	}
	deluge::model::clip_writes::adopt(*currentSong, *newClip);

	// resync new clip play pos
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(newClip);

	resyncNewClip(newClip, modelStackWithTimelineCounter);

	return true;
}

void SessionView::resyncNewClip(Clip* newClip, ModelStackWithTimelineCounter* modelStackWithTimelineCounter) {
	// Figure out the play pos for the new Clip if we're currently playing
	if (session.hasPlaybackActive() && playbackHandler.isEitherClockActive() && currentSong->isClipActive(newClip)) {
		session.reSyncClip(modelStackWithTimelineCounter, true);
	}
}

void SessionView::replaceInstrumentClipWithAudioClip(Clip* clip) {
	if (!clip || clip->type != ClipType::INSTRUMENT) {
		return;
	}

	// don't convert a track to audio if it has clip instances in arranger or more than one clip in session view
	if (clip->output->clipHasInstance(*currentSong, clip)
	    || currentSong->getClipWithOutput(clip->output, false, clip)) {
		display->displayPopup(deluge::l10n::get(
		    deluge::l10n::String::STRING_FOR_INSTRUMENTS_WITH_CLIPS_CANT_BE_TURNED_INTO_AUDIO_TRACKS));
		return;
	}

	// don't allow clip type change if clip is not empty
	InstrumentClip* instrumentClip = (InstrumentClip*)clip;
	if (!instrumentClip->isEmpty()) {
		return;
	}

	int32_t clipIndex = currentSong->live.clips.session_clips.getIndexForClip(clip);
	Clip* newClip = currentSong->replaceInstrumentClipWithAudioClip(clip, clipIndex);

	if (!newClip) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return;
	}

	currentSong->persistentView
	    .arrangementYScroll--; // Is our best bet to avoid the scroll appearing to change visually

	view.setActiveModControllableTimelineCounter(newClip);
	view.displayOutputName(newClip->output, true, newClip);

	// If Clip was in keyboard view, need to redraw that
	requestRendering(this, 1 << selectedClipYDisplay, 1 << selectedClipYDisplay);
}

void SessionView::removeClip(Clip* clip, bool gesture) {
	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager(
	    "E373", "H373"); // Trying to narrow down H067 that Leo got, below.

	if (!clip) {
		return;
	}

	int32_t clipIndex = currentSong->live.clips.session_clips.getIndexForClip(clip);

	// If last session Clip left, just don't allow. Easiest. Pending overdubs don't count towards what's left: they're
	// deleted when playback stops, which would leave the song with no session Clips at all.
	bool anotherRealClipRemains = false;
	for (Clip* other : currentSong->live.clips.session_clips) {
		if (other != clip && !other->isPendingOverdub) {
			anotherRealClipRemains = true;
			break;
		}
	}
	if (std::ssize(currentSong->live.clips.session_clips) == 1
	    || (!clip->isPendingOverdub && !anotherRealClipRemains)) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_REMOVE_FINAL_CLIP));
		return;
	}

	// If this Clip is the inputTickScaleClip
	if (clip == currentSong->getSyncScalingClip()) {
		// Don't let the user do it
		indicator_leds::indicateAlertOnLed(IndicatorLED::SYNC_SCALING);
		return;
	}

	clip->stopAllNotesPlaying(currentSong); // Stops any MIDI-controlled auditioning / stuck notes

	midiFollow.removeClip(clip);
	currentSong->removeSessionClip(clip, clipIndex, false, gesture);

	if (playbackHandler.isEitherClockActive() && currentPlaybackMode == &session) {
		session.launchSchedulingMightNeedCancelling();
	}

	redrawClipsOnScreen();

	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E067", "H067"); // Leo got a H067!!!!
}

Clip* SessionView::getClipOnScreen(int32_t yDisplay) {
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		if (gridFirstPadActive()) {
			return gridClipFromCoords(gridFirstPressedX, gridFirstPressedY);
		}

		return nullptr;
	}

	int32_t index = yDisplay + currentSong->persistentView.songViewYScroll;

	if (index < 0 || index >= std::ssize(currentSong->live.clips.session_clips)) {
		return nullptr;
	}

	return currentSong->live.clips.session_clips[index];
}

void SessionView::redrawClipsOnScreen(bool doRender) {
	if (doRender) {
		// use root UI in case this is called from performance view
		requestRendering(getRootUI());
	}
	view.flashPlayEnable();
}

void SessionView::setLedStates() {

	indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);

	view.setLedStates();

#ifdef currentClipStatusButtonX
	view.switchOffCurrentClipPad();
#endif
}

extern char loopsRemainingText[];

void SessionView::renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	if (stemExport.processStarted) {
		stemExport.displayStemExportProgress(StemExportType::CLIP);
		return;
	}

	UI* currentUI = getCurrentUI();
	if (currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
		view.displayOutputName(getCurrentClip()->output, true, getCurrentClip());
	}
	else if (currentUI != &performanceView) {
		renderViewDisplay();
	}

	if (playbackHandler.isEitherClockActive()) {
		// Session playback
		if (currentPlaybackMode == &session) {
			if (session.launchEventAtSwungTickCount) {
				if (isNoUIModeActive()) {
					// Use the same countdown as graphicsRoutine from the first frame. Rendering
					// "Loops remaining" here first causes a second OLED transfer as soon as the
					// graphics routine replaces it with bars/beats, blocking CV on the shared bus.
					displayLoopsRemainingPopup();
				}
				else {
					intToString(session.numRepeatsTilLaunch, &loopsRemainingText[17]);
					deluge::hid::display::OLED::clearMainImage();
					deluge::hid::display::OLED::drawPermanentPopupLookingText(loopsRemainingText);
				}
			}
		}

		else { // Arrangement playback
			if (playbackHandler.stopOutputRecordingAtLoopEnd) {
				deluge::hid::display::OLED::clearMainImage();
				deluge::hid::display::OLED::drawPermanentPopupLookingText("Resampling will end...");
			}
		}
	}
}

/// render session view display on opening
void SessionView::renderViewDisplay() {
	deluge::hid::display::oled_canvas::Canvas& canvas = hid::display::OLED::main;
	hid::display::OLED::clearMainImage();

#if OLED_MAIN_HEIGHT_PIXELS == 64
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 12;
#else
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 3;
#endif

	etl::string<10> tempoBPM;
	lastDisplayedTempo = playbackHandler.calculateBPM(playbackHandler.getTimePerInternalTickFloat());
	playbackHandler.getTempoStringForOLED(lastDisplayedTempo, tempoBPM);
	displayTempoBPM(canvas, tempoBPM, false);

#if OLED_MAIN_HEIGHT_PIXELS == 64
	yPos = OLED_MAIN_TOPMOST_PIXEL + 30;
#else
	yPos = OLED_MAIN_TOPMOST_PIXEL + 17;
#endif

	char const* name;
	if (currentSong->project.metadata.name.empty()) {
		name = "UNSAVED";
	}
	else {
		name = currentSong->project.metadata.name.c_str();
	}

	int32_t stringLengthPixels = canvas.getStringWidthInPixels(name, kTextTitleSizeY);

	if (stringLengthPixels <= OLED_MAIN_WIDTH_PIXELS) {
		canvas.drawStringCentred(name, yPos, kTextTitleSpacingX, kTextTitleSizeY);
	}
	else {
		canvas.drawString(name, 0, yPos, kTextTitleSpacingX, kTextTitleSizeY);
		deluge::hid::display::OLED::setupSideScroller(0, name, 0, OLED_MAIN_WIDTH_PIXELS, yPos, yPos + kTextTitleSizeY,
		                                              kTextTitleSpacingX, kTextTitleSizeY, false);
	}

	yPos = OLED_MAIN_TOPMOST_PIXEL + 32;

	etl::string<40> rootNoteAndScaleName;
	currentSong->getCurrentRootNoteAndScaleName(rootNoteAndScaleName);
	displayCurrentRootNoteAndScaleName(canvas, rootNoteAndScaleName, false);

	deluge::hid::display::OLED::markChanged();
}

void SessionView::displayTempoBPM(deluge::hid::display::oled_canvas::Canvas& canvas, etl::istring& tempoBPM,
                                  bool clearArea) {
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 3;

	int32_t metronomeIconSpacingX = 7 + 3;

	if (clearArea) {
		canvas.clearAreaExact(OLED_MAIN_WIDTH_PIXELS - (kTextSpacingX * 6) - metronomeIconSpacingX,
		                      OLED_MAIN_TOPMOST_PIXEL, OLED_MAIN_WIDTH_PIXELS - 1, yPos + kTextSpacingY);
	}

	canvas.drawStringAlignRight(tempoBPM.c_str(), yPos, kTextSpacingX, kTextSpacingY);

	int32_t stringLength = tempoBPM.size();
	int32_t metronomeIconStartX = OLED_MAIN_WIDTH_PIXELS - (kTextSpacingX * stringLength) - metronomeIconSpacingX;
	canvas.drawGraphicMultiLine(deluge::hid::display::OLED::metronomeIcon, metronomeIconStartX, yPos, 7);
}

void SessionView::displayCurrentRootNoteAndScaleName(deluge::hid::display::oled_canvas::Canvas& canvas,
                                                     etl::istring& rootNoteAndScaleName, bool clearArea) {

	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 32;

	if (clearArea) {
		canvas.clearAreaExact(0, yPos, OLED_MAIN_WIDTH_PIXELS - 1, yPos + kTextSpacingY);
	}

	canvas.drawString(rootNoteAndScaleName.c_str(), 0, yPos, kTextSpacingX, kTextSpacingY);
}

void SessionView::setCentralLEDStates() {
	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);
	indicator_leds::setLedState(IndicatorLED::CV, false);
	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);
	indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);

	if (getCurrentUI() == this) {
		indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, false);
	}
}

uint32_t SessionView::getMaxZoom() {
	return currentSong->getLongestClip(true, false)->getMaxZoom();
}

void SessionView::cloneClip(uint8_t yDisplayFrom, uint8_t yDisplayTo) {
	Clip* clipToClone = getClipOnScreen(yDisplayFrom);
	if (!clipToClone) {
		return;
	}

	// Just don't allow cloning of Clips which are linearly recording
	if (clipToClone->getCurrentlyRecordingLinearly()) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_IN_PROGRESS));
		return;
	}

	int32_t newIndex = yDisplayTo + currentSong->persistentView.songViewYScroll;
	if (yDisplayTo < yDisplayFrom) {
		newIndex++;
	}
	newIndex = std::clamp<int32_t>(newIndex, 0, std::ssize(currentSong->live.clips.session_clips));

	// One undo step; the clips stage makes the clone, under the id the Edit minted
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::AddClip clone{deluge::project::TrackId{clipToClone->output->id().value_or(0)},
	                             deluge::model::ClipList::SESSION, newIndex,
	                             deluge::project::ClipId{clipToClone->id()}};
	const Error error = deluge::edits::apply(
	    ctx, clone, deluge::edits::StepOpening{ActionType::CLIP_EDIT, ActionAddition::NOT_ALLOWED});
	Clip* newClip =
	    error == Error::NONE && clone.id() ? currentSong->clipForId(std::to_underlying(*clone.id())) : nullptr;
	if (newClip == nullptr) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return;
	}
	if (yDisplayTo < yDisplayFrom) {
		currentSong->persistentView.songViewYScroll++;
	}

	newClip->setSection((uint8_t)(newClip->section() + 1) % kMaxNumSections);
	copyClipName(clipToClone, newClip, clipToClone->output);

	redrawClipsOnScreen();
}

void SessionView::graphicsRoutine() {
	potentiallyUpdateCompressorLEDs();

	view.potentiallyRenderAndSendVUMeter();

	displayPotentialTempoChange(this);

	bool reallyNoTickSquare = (!playbackHandler.isEitherClockActive() || currentUIMode == UI_MODE_EXPLODE_ANIMATION
	                           || currentUIMode == UI_MODE_IMPLODE_ANIMATION || !session.launchEventAtSwungTickCount);

	int32_t sixteenthNotesRemaining = 0;

	// display bars / notes remaining until launch event
	if (!reallyNoTickSquare) {
		sixteenthNotesRemaining = displayLoopsRemainingPopup();
	}

	// in grid view, the only playhead we potentially render a playhead that displays
	// when the next clip launch event is expected occur (e.g. when clips will start or end)
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		potentiallyRenderClipLaunchPlayhead(reallyNoTickSquare, sixteenthNotesRemaining);

		return;
	}

	uint8_t tickSquares[kDisplayHeight];
	// Only set for rows that are recording; the rest must still index PadLEDs' flash colours (main #5385)
	uint8_t colours[kDisplayHeight] = {};
	int32_t newTickSquare;

	bool anyLinearRecordingOnThisScreen = false;
	bool anyLinearRecordingOnNextScreen = false;

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		int32_t newTickSquare;

		Clip* clip = getClipOnScreen(yDisplay);

		if (!playbackHandler.playbackState || !clip || !currentSong->isClipActive(clip)
		    || playbackHandler.ticksLeftInCountIn || currentUIMode == UI_MODE_HORIZONTAL_ZOOM
		    || (currentUIMode == UI_MODE_HORIZONTAL_SCROLL && PadLEDs::transitionTakingPlaceOnRow[yDisplay])) {
			newTickSquare = 255;
		}

		// Tempoless recording
		else if (!playbackHandler.isEitherClockActive()) {
			newTickSquare = kDisplayWidth - 1;

			if (clip->getCurrentlyRecordingLinearly()) { // This would have to be true if we got here, I think?
				if (clip->type == ClipType::AUDIO) {
					rowNeedsRenderingDependingOnSubMode(yDisplay);
				}
				colours[yDisplay] = 2;
			}
		}
		else {
			int32_t localScroll = getClipLocalScroll(clip, currentSong->persistentView.xScroll[NAVIGATION_CLIP],
			                                         currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
			Clip* clipToRecordTo = clip->getClipToRecordTo();
			int32_t livePos = clipToRecordTo->getLivePos();

			// If we are recording to another Clip, we have to use its position.
			if (clipToRecordTo != clip) {
				int32_t whichRepeat = (uint32_t)livePos / (uint32_t)clip->loopLength();
				livePos -= whichRepeat * clip->loopLength();

				// But if it's currently reversing, we have to re-apply that here.
				if (clip->sequenceDirectionMode == SequenceDirection::REVERSE
				    || (clip->sequenceDirectionMode == SequenceDirection::PINGPONG && (whichRepeat & 1))) {
					livePos = -livePos;
					if (livePos < 0) {
						livePos += clip->loopLength();
					}
				}
			}

			newTickSquare = getSquareFromPos(livePos, nullptr, localScroll);

			// Linearly recording
			if (clip->getCurrentlyRecordingLinearly()) {
				if (clip->type == ClipType::AUDIO) {
					if (currentUIMode != UI_MODE_HORIZONTAL_SCROLL && currentUIMode != UI_MODE_HORIZONTAL_ZOOM) {
						rowNeedsRenderingDependingOnSubMode(yDisplay);
					}
				}

				if (newTickSquare >= 0
				    && (clip->armState == ArmState::OFF
				        || xScrollBeforeFollowingAutoExtendingLinearRecording
				               != -1)) { // Only if it's auto extending, or it was before
					if (newTickSquare < kDisplayWidth) {
						anyLinearRecordingOnThisScreen = true;
					}
					else if (newTickSquare == kDisplayWidth) {
						anyLinearRecordingOnNextScreen = true;
					}
				}

				colours[yDisplay] = 2;
			}

			// Not linearly recording
			else {
				colours[yDisplay] = 0;
			}

			if (newTickSquare < 0 || newTickSquare >= kDisplayWidth) {
				newTickSquare = 255;
			}
		}

		tickSquares[yDisplay] = newTickSquare;
	}

	// Auto scrolling for linear recording --------

	// If no linear recording onscreen now...
	if (!anyLinearRecordingOnThisScreen && currentUIMode != UI_MODE_HORIZONTAL_SCROLL) {

		// If there's some on the next screen to the right, go there
		if (anyLinearRecordingOnNextScreen) {

			if (!currentUIMode && getCurrentUI() == this) {

				if (xScrollBeforeFollowingAutoExtendingLinearRecording == -1) {
					xScrollBeforeFollowingAutoExtendingLinearRecording =
					    currentSong->persistentView.xScroll[NAVIGATION_CLIP];
				}

				int32_t newXScroll = currentSong->persistentView.xScroll[NAVIGATION_CLIP]
				                     + currentSong->persistentView.xZoom[NAVIGATION_CLIP] * kDisplayWidth;
				horizontalScrollForLinearRecording(newXScroll);
			}
		}

		// Or if not, cancel following scrolling along, and go back to where we started
		else {
			if (xScrollBeforeFollowingAutoExtendingLinearRecording != -1) {
				int32_t newXScroll = xScrollBeforeFollowingAutoExtendingLinearRecording;
				xScrollBeforeFollowingAutoExtendingLinearRecording = -1;

				if (newXScroll != currentSong->persistentView.xZoom[NAVIGATION_CLIP]) {
					horizontalScrollForLinearRecording(newXScroll);
				}
			}
		}
	}

	PadLEDs::setTickSquares(tickSquares, colours);
}

void SessionView::potentiallyUpdateCompressorLEDs() {
	static int counter = 0;
	if (currentUIMode == UI_MODE_NONE) {
		const int32_t modKnobMode = view.knobMode();
		// The compressor view is the song's: the meter is the master compressor's.
		const bool editingComp = view.knobComp().editing;
		if (modKnobMode == 4 && editingComp) { // upper
			counter = (counter + 1) % 5;
			if (counter == 0) {
				uint8_t gr = currentSong->live.master_channel.core().compressor().dsp().gain_reduction();

				indicator_leds::setMeterLevel(1, gr); // Gain Reduction LED
			}
		}
	}
}

// checks if tempo has changed since it was last rendered on the display and updates it if required
void SessionView::displayPotentialTempoChange(UI* ui) {
	// don't refresh tempo display if we're holding an arrangement pad or clip in session view
	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW || currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
		return;
	}

	// Do not paint tempo over a visible permanent popup. A pending launch alone
	// should not suppress tempo updates when no popup is displayed.
	// Also check the current UI in case the graphics routine runs while in a menu.
	if (getCurrentUI() == ui && !deluge::hid::display::OLED::isPermanentPopupPresent()) {
		float tempo = playbackHandler.calculateBPMForDisplay();
		float diff = std::abs(tempo - lastDisplayedTempo);
		// always catch manual adjustments, limit rate of others
		if (diff > 0.5) {
			etl::string<10> tempoBPM;
			playbackHandler.getTempoStringForOLED(tempo, tempoBPM);
			displayTempoBPM(deluge::hid::display::OLED::main, tempoBPM, true);
			deluge::hid::display::OLED::markChanged();
			lastDisplayedTempo = tempo;
		}
	}
}

/// display number of bars or quarter notes remaining until a launch event
int32_t SessionView::displayLoopsRemainingPopup(bool ephemeral) {
	int32_t sixteenthNotesRemaining = session.getNumSixteenthNotesRemainingTilLaunch();
	// only show pop-up if you're not in any other UI mode
	if (currentUIMode == UI_MODE_NONE) {
		if (sixteenthNotesRemaining > 0) {
			// Cache the displayed unit and value, rather than sixteenth notes: most
			// graphics updates do not change the countdown. A cleared main image
			// invalidates the cache when another view or full render replaces it.
			using deluge::hid::display::OLED;
			int32_t countdown = sixteenthNotesRemaining > 16 ? ((sixteenthNotesRemaining - 1) / 16) + 1
			                                                 : -(((sixteenthNotesRemaining - 1) / 4) + 1);
			if (!ephemeral && countdown == lastLaunchCountdown
			    && launchCountdownImageGeneration == OLED::getMainImageGeneration()) {
				return sixteenthNotesRemaining;
			}
			etl::string<40> popupMsg;
			if (sixteenthNotesRemaining > 16) {
				int32_t barsRemaining = ((sixteenthNotesRemaining - 1) / 16) + 1;
				popupMsg.append("Bars Remaining: ");
				deluge::string::appendInt(popupMsg, barsRemaining);
			}
			else {
				int32_t quarterNotesRemaining = ((sixteenthNotesRemaining - 1) / 4) + 1;
				popupMsg.append("Beats Remaining: ");
				deluge::string::appendInt(popupMsg, quarterNotesRemaining);
			}
			if (!ephemeral) {
				deluge::hid::display::OLED::clearMainImage();
				deluge::hid::display::OLED::drawPermanentPopupLookingText(popupMsg.c_str());
				lastLaunchCountdown = countdown;
				launchCountdownImageGeneration = OLED::getMainImageGeneration();
				// clearMainImage marks the frame dirty; the UI loop sends it.
			}
			else {
				display->displayPopup(popupMsg.c_str(), 1, true);
			}
		}
	}
	return sixteenthNotesRemaining;
}

uint8_t launchTickSquares[kDisplayHeight] = {255, 255, 255, 255, 255, 255, 255, 255};
const uint8_t launchTickColours[kDisplayHeight] = {0, 0, 0, 0, 0, 0, 0, 0};

// potentially render a playhead in top row of main grid that displays
// when the next clip launch event is expected occur (e.g. when clips will start or end)
void SessionView::potentiallyRenderClipLaunchPlayhead(bool reallyNoTickSquare, int32_t sixteenthNotesRemaining) {
	int32_t newTickSquare;
	const uint8_t* colours = launchTickColours;

	bool renderPlayhead = !reallyNoTickSquare
	                      && runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnableLaunchEventPlayhead)
	                             == RuntimeFeatureStateToggle::On;

	// render last 16 notes
	if (renderPlayhead && (sixteenthNotesRemaining > 0 && sixteenthNotesRemaining <= kDisplayWidth)) {
		newTickSquare = kDisplayWidth - sixteenthNotesRemaining;

		launchTickSquares[kDisplayHeight - 1] = newTickSquare;
	}
	// don't render playhead
	else {
		launchTickSquares[kDisplayHeight - 1] = 255;
	}

	PadLEDs::setTickSquares(launchTickSquares, launchTickColours);
}

void SessionView::requestRendering(UI* ui, uint32_t whichMainRows, uint32_t whichSideRows) {
	if (ui == &performanceView) {
		// don't re-render main pads in performance view
		uiNeedsRendering(ui, 0, whichSideRows);
	}
	else if (ui == &sessionView) {
		if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
			// Just redrawing should be faster than evaluating every cell in every row
			uiNeedsRendering(ui, 0xFFFFFFFF, 0xFFFFFFFF);
		}
		else {
			uiNeedsRendering(ui, whichMainRows, whichSideRows);
		}
	}
}

void SessionView::rowNeedsRenderingDependingOnSubMode(int32_t yDisplay) {

	switch (currentUIMode) {
	case UI_MODE_HORIZONTAL_SCROLL:
	case UI_MODE_HORIZONTAL_ZOOM:
	case UI_MODE_AUDIO_CLIP_EXPANDING:
	case UI_MODE_AUDIO_CLIP_COLLAPSING:
	case UI_MODE_INSTRUMENT_CLIP_EXPANDING:
	case UI_MODE_INSTRUMENT_CLIP_COLLAPSING:
	case UI_MODE_ANIMATION_FADE:
	case UI_MODE_EXPLODE_ANIMATION:
	case UI_MODE_IMPLODE_ANIMATION:
		break;

	default:
		requestRendering(this, 1 << yDisplay, 0);
	}
}

bool SessionView::calculateZoomPinSquares(uint32_t oldScroll, uint32_t newScroll, uint32_t newZoom, uint32_t oldZoom) {

	bool anyToDo = false;

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {

		Clip* clip = getClipOnScreen(yDisplay);

		if (clip && clip->currentlyScrollableAndZoomable()) {
			int32_t oldLocal = getClipLocalScroll(clip, oldScroll, oldZoom);
			int32_t newLocal = getClipLocalScroll(clip, newScroll, newZoom);

			PadLEDs::zoomPinSquare[yDisplay] =
			    ((int64_t)(int32_t)(oldLocal - newLocal) << 16) / (int32_t)(newZoom - oldZoom);
			PadLEDs::transitionTakingPlaceOnRow[yDisplay] = true;
			anyToDo = true;
		}
		else {
			PadLEDs::transitionTakingPlaceOnRow[yDisplay] = false;
		}
	}

	return anyToDo;
}

int32_t SessionView::getClipPlaceOnScreen(Clip* clip) {
	return currentSong->live.clips.session_clips.getIndexForClip(clip) - currentSong->persistentView.songViewYScroll;
}

uint32_t SessionView::getMaxLength() {
	return currentSong->getLongestClip(true, false)->loopLength();
}

bool SessionView::setupScroll(uint32_t oldScroll) {
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		return false;
	}
	// The lock is a flag, not a count: holding it here assumes no render already holds it.
	ReentryLockHold hold{pendingUIRenderingLock};

	uint32_t xZoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];

	bool anyMoved = false;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {

		Clip* clip = getClipOnScreen(yDisplay);

		if (clip && clip->currentlyScrollableAndZoomable()) {

			uint32_t newLocalPos =
			    getClipLocalScroll(clip, currentSong->persistentView.xScroll[NAVIGATION_CLIP], xZoom);
			uint32_t oldLocalPos = getClipLocalScroll(clip, oldScroll, xZoom);
			bool moved = (newLocalPos != oldLocalPos);
			if (moved) {
				ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

				bool complete =
				    clip->renderAsSingleRow(modelStackWithTimelineCounter, this, newLocalPos, xZoom,
				                            PadLEDs::imageStore[yDisplay], PadLEDs::occupancyMaskStore[yDisplay]);
				if (!complete) {
					// Some of its waveform is still loading. Pending renders wait out the scroll, so this redraws
					// the row once that finishes.
					requestRendering(this, 1 << yDisplay, 0);
				}
				anyMoved = true;
			}
			PadLEDs::transitionTakingPlaceOnRow[yDisplay] = moved;
		}
		else {
noTransition:
			PadLEDs::transitionTakingPlaceOnRow[yDisplay] = false;
		}
	}

	return anyMoved;
}

uint32_t SessionView::getClipLocalScroll(Clip* clip, uint32_t overviewScroll, uint32_t xZoom) {
	return std::min((clip->loopLength() - 1) / (xZoom * kDisplayWidth) * xZoom * kDisplayWidth, overviewScroll);
}

void SessionView::flashPlayRoutine() {
	switch (currentSong->persistentView.sessionLayout) {
	case SessionLayoutType::SessionLayoutTypeRows: {
		uint32_t whichRowsNeedReRendering = 0;
		bool any = false;
		for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
			Clip* clip = getClipOnScreen(yDisplay);
			if ((clip != nullptr) && clip->armState != ArmState::OFF) {
				whichRowsNeedReRendering |= (1 << yDisplay);
			}
		}

		if (whichRowsNeedReRendering) {
			view.flashPlayEnable();
			// use root UI in case this is called from performanceView
			requestRendering(getRootUI(), 0, whichRowsNeedReRendering);
		}
		break;
	}
	case SessionLayoutType::SessionLayoutTypeGrid: {
		bool renderFlashing = false;
		for (int32_t idxClip = 0; idxClip < std::ssize(currentSong->live.clips.session_clips); ++idxClip) {
			Clip* clip = currentSong->live.clips.session_clips[idxClip];
			if (clip->armState != ArmState::OFF) {
				renderFlashing = true;
				break;
			}
		}

		// view.clipArmFlashOn needs to be off so the pad is finally rendered after flashing
		if (renderFlashing || view.clipArmFlashOn) {
			if (currentUIMode != UI_MODE_EXPLODE_ANIMATION && currentUIMode != UI_MODE_IMPLODE_ANIMATION) {
				requestRendering(this, 0xFFFFFFFF, 0xFFFFFFFF);
				view.flashPlayEnable();
			}
		}
		break;
	}
	// explicit fallthrough cases
	case SessionLayoutType::SessionLayoutTypeMaxElement:;
	}
}

void SessionView::modEncoderButtonAction(uint8_t whichModEncoder, bool on) {
	UI::modEncoderButtonAction(whichModEncoder, on);
	performActionOnPadRelease = false;
}

void SessionView::modButtonAction(uint8_t whichButton, bool on) {
	UI::modButtonAction(whichButton, on);
	performActionOnPadRelease = false;
}

void SessionView::noteRowChanged(InstrumentClip* instrumentClip, NoteRow* noteRow) {

	if (currentUIMode == UI_MODE_HORIZONTAL_SCROLL) {
		return; // Is this 100% correct? What if that one Clip isn't visually scrolling?
	}

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		Clip* clip = getClipOnScreen(yDisplay);
		if (clip == instrumentClip) {
			requestRendering(this, 1 << yDisplay, 0);
			return;
		}
	}
}

uint32_t SessionView::getGreyedOutRowsNotRepresentingOutput(Output* output) {
	uint32_t rows = 0xFFFFFFFF;
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		Clip* clip = getClipOnScreen(yDisplay);
		if (clip && clip->output == output) {
			rows &= ~(1 << yDisplay);
		}
	}
	return rows;
}

bool SessionView::renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                 uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) {
	if (!image) {
		return true;
	}

	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		return gridRenderMainPads(whichRows, image, occupancyMask, drawUndefinedArea);
	}

	uint32_t whichRowsCouldntBeRendered = 0;
	uint32_t whichRowsNeedRefinement = 0;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	PadLEDs::renderingLock = true;

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (whichRows & (1 << yDisplay)) {
			bool success = renderRow(modelStack, yDisplay, image[yDisplay], occupancyMask[yDisplay], drawUndefinedArea);
			if (!success) {
				Clip* clip = getClipOnScreen(yDisplay);
				if (clip && clip->type == ClipType::AUDIO) {
					// Audio rows draw available peaks/placeholders even when sample data is still loading.
					whichRowsNeedRefinement |= (1 << yDisplay);
				}
				else {
					whichRowsCouldntBeRendered |= (1 << yDisplay);
				}
			}
		}
	}
	PadLEDs::renderingLock = false;

	if (whichRowsCouldntBeRendered && image == PadLEDs::image) {
		requestRendering(this, whichRowsCouldntBeRendered, 0);
	}
	if (whichRowsNeedRefinement && image == PadLEDs::image) {
		retryMainPadRendering(whichRowsNeedRefinement);
	}

	return true;
}

// Returns false if the clip's row could not be fully rendered.
bool SessionView::renderRow(ModelStack* modelStack, uint8_t yDisplay, RGB thisImage[kDisplayWidth + kSideBarWidth],
                            uint8_t thisOccupancyMask[kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) {
	Clip* clip = getClipOnScreen(yDisplay);

	if (clip) {

		// If user assigning MIDI controls and this Clip has a command assigned, flash pink
		// An audio track's output is no Instrument, so has no MIDI input to learn (main #5385)
		if (view.midiLearnFlashOn && clip->output->type != OutputType::AUDIO
		    && ((Instrument*)clip->output)->midiInput.containsSomething()) {

			for (int32_t xDisplay = 0; xDisplay < kDisplayWidth; xDisplay++) {
				// We halve the intensity of the brightness in this case, because a lot of pads will be lit, it
				// looks mental, and I think one user was having it cause his Deluge to freeze due to underpowering.
				thisImage[xDisplay] = colours::midi_command.dim();
			}
		}

		else {

			bool success = true;

			if (clip->isPendingOverdub) {
				for (int32_t xDisplay = 0; xDisplay < kDisplayWidth; xDisplay++) {
					thisImage[xDisplay][0] = 30;
					thisImage[xDisplay][1] = 0;
					thisImage[xDisplay][2] = 0;
				}
			}
			else {
				ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

				success = clip->renderAsSingleRow(
				    modelStackWithTimelineCounter, this,
				    getClipLocalScroll(clip, currentSong->persistentView.xScroll[NAVIGATION_CLIP],
				                       currentSong->persistentView.xZoom[NAVIGATION_CLIP]),
				    currentSong->persistentView.xZoom[NAVIGATION_CLIP], thisImage, thisOccupancyMask,
				    drawUndefinedArea);
			}

			if (view.thingPressedForMidiLearn == MidiLearn::INSTRUMENT_INPUT
			    && view.midiLearnFlashOn
			    // fine even if output isn't an Instrument - will just compare as false
			    && view.learnedThing == &((Instrument*)clip->output)->midiInput) {

				for (int32_t xDisplay = 0; xDisplay < kDisplayWidth; xDisplay++) {
					thisImage[xDisplay] = thisImage[xDisplay].dim();
				}
			}

			return success;
		}
	}
	else {
		memset(thisImage, 0, kDisplayWidth * sizeof(RGB));
		// Occupancy mask doesn't need to be cleared in this case
	}

	return true;
}

void SessionView::transitionToViewForClip(Clip* clip) {
	// If no Clip, just go back into the previous one we were in
	if (!clip) {
		clip = getCurrentClip();

		// If there was no previous one (e.g. because we just loaded the Song), do nothing.
		if (!clip || clip->section() == 255) {
			return;
		}
	}
	// it should already be this clip, but if it ever isn't it would be a disaster
	currentSong->setCurrentClip(clip);

	int32_t clipPlaceOnScreen = std::clamp(getClipPlaceOnScreen(clip), -1_i32, kDisplayHeight);

	currentSong->persistentView.xScroll[NAVIGATION_CLIP] = getClipLocalScroll(
	    clip, currentSong->persistentView.xScroll[NAVIGATION_CLIP], currentSong->persistentView.xZoom[NAVIGATION_CLIP]);

	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		gridTransitionToViewForClip(clip);
		return;
	}

	bool onKeyboardScreen = ((clip->type == ClipType::INSTRUMENT) && ((InstrumentClip*)clip)->onKeyboardScreen);

	// when transitioning back to clip, if keyboard view is enabled, it takes precedent
	// over automation and instrument clip views.
	if (clip->onAutomationClipView && !onKeyboardScreen) {
		currentUIMode = UI_MODE_INSTRUMENT_CLIP_EXPANDING;

		// Transition pre-render can happen before AutomationView::opened(). Force clip context so we don't
		// accidentally render stale arranger automation state into the animation store.
		automationView.onArrangerView = false;
		automationView.navSysId = automationView.getNavSysId();
		automationView.setAutomationParamType();

		// Store rows 1..kDisplayHeight hold the visible clip rows; rows 0 and kDisplayHeight + 1 are reserved for
		// offscreen rows so sidebar pads can animate the full height.
		automationView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1], false);
		clip->renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1]);
		if (clip->type == ClipType::INSTRUMENT) {
			instrumentClipView.fillOffScreenImageStores();
		}
		else {
			PadLEDs::clearTransitionStoreOffScreenRows();
		}

		PadLEDs::numAnimatedRows = kDisplayHeight + 2;
		for (int32_t y = 0; y < PadLEDs::numAnimatedRows; y++) {
			PadLEDs::animatedRowGoingTo[y] = clipPlaceOnScreen;
			PadLEDs::animatedRowGoingFrom[y] = y - 1;
		}

		PadLEDs::setupInstrumentClipCollapseAnimation(true);

		// Preparing the stores can take a while (fillOffScreenImageStores loads clusters), so only start the clock
		// once we're ready to draw the first frame.
		PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
		PadLEDs::renderClipExpandOrCollapse();

		if (clip->type == ClipType::INSTRUMENT) {
			// Hook point for specificMidiDevice
			iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
		}
	}

	// InstrumentClips
	else if (clip->type == ClipType::INSTRUMENT) {

		currentUIMode = UI_MODE_INSTRUMENT_CLIP_EXPANDING;

		if (onKeyboardScreen) {

			// Keyboard view uses only its visible rows for this animation, so it starts at store row 0.
			keyboardTransitionPads(PadLEDs::imageStore, PadLEDs::occupancyMaskStore, true);

			PadLEDs::numAnimatedRows = kDisplayHeight;
			for (int32_t y = 0; y < PadLEDs::numAnimatedRows; y++) {
				PadLEDs::animatedRowGoingTo[y] = clipPlaceOnScreen;
				PadLEDs::animatedRowGoingFrom[y] = y;
			}
		}

		else {

			// Won't have happened automatically because we haven't begun the "session"
			instrumentClipView.recalculateColours();

			// Non-keyboard clip views include one offscreen row above and below the visible rows.
			instrumentClipView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1],
			                                  false);
			instrumentClipView.renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1]);

			// Important that this is done after currentSong->xScroll is changed, above
			instrumentClipView.fillOffScreenImageStores();

			PadLEDs::numAnimatedRows = kDisplayHeight + 2;
			for (int32_t y = 0; y < PadLEDs::numAnimatedRows; y++) {
				PadLEDs::animatedRowGoingTo[y] = clipPlaceOnScreen;
				PadLEDs::animatedRowGoingFrom[y] = y - 1;
			}
		}

		PadLEDs::setupInstrumentClipCollapseAnimation(true);
		if (onKeyboardScreen) {
			setUpKeyboardSidebarMorph(clipPlaceOnScreen);
		}

		// As above: don't let the store setup eat into the animation's 200ms.
		PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
		PadLEDs::renderClipExpandOrCollapse();

		// Hook point for specificMidiDevice
		iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
	}

	// AudioClips
	else {
		AudioClip* clip = getCurrentAudioClip();

		Sample* sample = (Sample*)clip->sampleHolder.audioFile;

		if (sample) {

			currentUIMode = UI_MODE_AUDIO_CLIP_EXPANDING;

			waveformRenderer.collapseAnimationToWhichRow = clipPlaceOnScreen;

			PadLEDs::setupAudioClipCollapseOrExplodeAnimation(clip);

			PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
			PadLEDs::renderAudioClipExpandOrCollapse();

			PadLEDs::clearSideBar(); // Sends "now"
		}

		// If no sample, just skip directly there
		else {
			currentUIMode = UI_MODE_NONE;
			changeRootUI(&audioClipView);
		}
	}
}

void SessionView::transitionToSessionView() {
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		gridTransitionToSessionView();
		return;
	}

	if (getCurrentClip()->type == ClipType::AUDIO && getCurrentUI() != &automationView) {
		AudioClip* clip = getCurrentAudioClip();
		// !clip probably couldn't happen, but just in case...
		if (!clip || !clip->sampleHolder.audioFile) {
			memcpy(PadLEDs::imageStore, PadLEDs::image, sizeof(PadLEDs::image));
			finishedTransitioningHere();
		}
		else {
			currentUIMode = UI_MODE_AUDIO_CLIP_COLLAPSING;
			waveformRenderer.collapseAnimationToWhichRow = getClipPlaceOnScreen(getCurrentClip());

			PadLEDs::setupAudioClipCollapseOrExplodeAnimation(clip);

			PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
			PadLEDs::renderAudioClipExpandOrCollapse();
		}
	}
	else {
		int32_t transitioningToRow = getClipPlaceOnScreen(getCurrentClip());
		bool transitioningFromKeyboardScreen = false;
		if (getCurrentUI() == &automationView) {
			// Automation collapse follows the same store layout as instrument clip view: offscreen row, visible rows,
			// offscreen row.
			automationView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1], false);
			getCurrentClip()->renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1]);
			if (getCurrentClip()->type == ClipType::INSTRUMENT) {
				instrumentClipView.fillOffScreenImageStores();
			}
			else {
				PadLEDs::clearTransitionStoreOffScreenRows();
			}

			// I didn't see a difference but the + 2 seems intentional
			PadLEDs::numAnimatedRows = kDisplayHeight + 2;
			for (int32_t y = 0; y < PadLEDs::numAnimatedRows; y++) {
				PadLEDs::animatedRowGoingTo[y] = transitioningToRow;
				PadLEDs::animatedRowGoingFrom[y] = y - 1;
			}
		}
		else {
			InstrumentClip* instrumentClip = getCurrentInstrumentClip();
			if (instrumentClip->onKeyboardScreen) {
				transitioningFromKeyboardScreen = true;
				// Start keyboard collapse from the exact frame currently on the LEDs. Re-rendering here can change
				// transient sidebar colours before the first animation frame and reads as a blink.
				memcpy(PadLEDs::imageStore, PadLEDs::image, sizeof(PadLEDs::image));
				memcpy(PadLEDs::occupancyMaskStore, PadLEDs::occupancyMask, sizeof(PadLEDs::occupancyMask));

				PadLEDs::numAnimatedRows = kDisplayHeight;
				for (int32_t y = 0; y < kDisplayHeight; y++) {
					PadLEDs::animatedRowGoingTo[y] = transitioningToRow;
					PadLEDs::animatedRowGoingFrom[y] = y;
				}
			}
			else {
				// Instrument clip collapse renders visible rows into the middle of the transition store.
				instrumentClipView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1],
				                                  false);
				instrumentClipView.renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1]);

				// I didn't see a difference but the + 2 seems intentional
				PadLEDs::numAnimatedRows = kDisplayHeight + 2;
				for (int32_t y = 0; y < PadLEDs::numAnimatedRows; y++) {
					PadLEDs::animatedRowGoingTo[y] = transitioningToRow;
					PadLEDs::animatedRowGoingFrom[y] = y - 1;
				}
			}
		}

		// Must set this after above render calls, or else they'll see it and not render
		currentUIMode = UI_MODE_INSTRUMENT_CLIP_COLLAPSING;

		// The sidebar occupancy the renderSidebar() calls above produced is authoritative: a black sidebar pad is
		// empty, and forcing it to occupied would make drawSquare() marginalise the destination pad it collapses into.

		PadLEDs::setupInstrumentClipCollapseAnimation(true);
		if (transitioningFromKeyboardScreen) {
			setUpKeyboardSidebarMorph(transitioningToRow);
		}

		if (getCurrentUI() == &instrumentClipView) {
			instrumentClipView.fillOffScreenImageStores();
		}
		PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
		PadLEDs::renderClipExpandOrCollapse();
	}

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
}

void SessionView::finishedTransitioningHere() {
	currentUIMode = UI_MODE_ANIMATION_FADE;
	PadLEDs::recordTransitionBegin(kFadeSpeed);
	changeRootUI(this);
	renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[kDisplayHeight], &PadLEDs::occupancyMaskStore[kDisplayHeight],
	               true);
	renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[kDisplayHeight], &PadLEDs::occupancyMaskStore[kDisplayHeight]);
	PadLEDs::timerRoutine(); // What... why? This would normally get called from that...
}

void SessionView::playbackEnded() {
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		requestRendering(this, 0xFFFFFFFF, 0xFFFFFFFF);
		return;
	}

	uint32_t whichRowsToReRender = 0;

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		Clip* clip = getClipOnScreen(yDisplay);
		if (clip && clip->type == ClipType::AUDIO) {
			AudioClip* audioClip = (AudioClip*)clip;

			if (!audioClip->sampleHolder.audioFile) {
				whichRowsToReRender |= (1 << yDisplay);
			}
		}
	}

	if (whichRowsToReRender) {
		requestRendering(this, whichRowsToReRender, 0);
	}
}

void SessionView::clipNeedsReRendering(Clip* clip) {
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		requestRendering(this, 0xFFFFFFFF, 0xFFFFFFFF);
		return;
	}

	int32_t bottomIndex = currentSong->persistentView.songViewYScroll;
	int32_t topIndex = bottomIndex + kDisplayHeight;

	bottomIndex = std::max(bottomIndex, 0_i32);
	topIndex = std::min<int32_t>(topIndex, std::ssize(currentSong->live.clips.session_clips));

	for (int32_t c = bottomIndex; c < topIndex; c++) {
		Clip* thisClip = currentSong->live.clips.session_clips[c];
		if (thisClip == clip) {
			int32_t yDisplay = c - currentSong->persistentView.songViewYScroll;
			requestRendering(this, (1 << yDisplay), 0);
			break;
		}
	}
}

void SessionView::sampleNeedsReRendering(Sample* sample) {
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		requestRendering(this, 0xFFFFFFFF, 0xFFFFFFFF);
		return;
	}

	int32_t bottomIndex = currentSong->persistentView.songViewYScroll;
	int32_t topIndex = bottomIndex + kDisplayHeight;

	bottomIndex = std::max(bottomIndex, 0_i32);
	topIndex = std::min<int32_t>(topIndex, std::ssize(currentSong->live.clips.session_clips));

	for (int32_t c = bottomIndex; c < topIndex; c++) {
		Clip* thisClip = currentSong->live.clips.session_clips[c];
		if (thisClip->type == ClipType::AUDIO && ((AudioClip*)thisClip)->sampleHolder.audioFile == sample) {
			int32_t yDisplay = c - currentSong->persistentView.songViewYScroll;
			requestRendering(this, (1 << yDisplay), 0);
		}
	}
}

void SessionView::midiLearnFlash() {
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		requestRendering(this, 0xFFFFFFFF, 0xFFFFFFFF);
		return;
	}

	uint32_t mainRowsToRender = 0;
	uint32_t sideRowsToRender = 0;

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		Clip* clip = getClipOnScreen(yDisplay);
		if (clip) {

			if (clip->muteMIDICommand.containsSomething()
			    || (view.thingPressedForMidiLearn == MidiLearn::CLIP && &clip->muteMIDICommand == view.learnedThing)
			    || currentSong->project.mappings.find(deluge::project::SectionLaunchTarget{clip->section()}) != nullptr
			    || view.isLearningSection(clip->section())) {
				sideRowsToRender |= (1 << yDisplay);
			}

			if (clip->output->type != OutputType::AUDIO && clip->output->type != OutputType::NONE) {

				if (((Instrument*)clip->output)->midiInput.containsSomething()
				    || (view.thingPressedForMidiLearn == MidiLearn::INSTRUMENT_INPUT
				        && view.learnedThing
				               == &((MelodicInstrument*)clip->output)
				                       ->midiInput)) { // Should be fine even if output isn't a MelodicInstrument

					mainRowsToRender |= (1 << yDisplay);
				}
			}
		}
	}

	requestRendering(this, mainRowsToRender, sideRowsToRender);
}

void SessionView::modEncoderAction(int32_t whichModEncoder, int32_t offset) {
	performActionOnPadRelease = false;

	if (getCurrentUI() == this) { // This routine may also be called from the Arranger view
		ClipNavigationTimelineView::modEncoderAction(whichModEncoder, offset);
	}
}

Clip* SessionView::getClipForLayout() {
	switch (currentSong->persistentView.sessionLayout) {
	case SessionLayoutType::SessionLayoutTypeGrid: {
		return gridClipFromCoords(gridFirstPressedX, gridFirstPressedY);
		break;
	}
	case SessionLayoutType::SessionLayoutTypeRows:
	default: {
		return getClipOnScreen(selectedClipYDisplay);
	}
	}
}

int32_t SessionView::getClipIndexForLayout() {
	switch (currentSong->persistentView.sessionLayout) {
	case SessionLayoutType::SessionLayoutTypeGrid: {
		return gridClipIndexFromCoords(gridFirstPressedX, gridFirstPressedY);
		break;
	}
	case SessionLayoutType::SessionLayoutTypeRows:
	default: {
		// The row the clip is on, as getClipForLayout() reads it. The row under the finger can differ: a clip created
		// by pressing an empty row lands at the nearest end of the list, not on the row pressed.
		return (sessionView.selectedClipYDisplay + currentSong->persistentView.songViewYScroll);
	}
	}
}

void SessionView::selectLayout(int8_t offset) {
	gridSetDefaultMode();
	// only reset first pad if it's not still held
	bool keepFirst = matrixDriver.isPadPressed(gridFirstPressedX, gridFirstPressedY);
	gridResetPresses(!keepFirst);
	gridModeActive = gridModeSelected;
	if (matrixDriver.isPadPressed(kDisplayWidth + 1, GREEN)) {
		gridModeActive = SessionGridMode::SessionGridModeLaunch;
	}
	else if (matrixDriver.isPadPressed(kDisplayWidth + 1, BLUE)) {
		gridModeActive = SessionGridMode::SessionGridModeEdit;
	}
	// Layout change
	if (offset != 0) {
		switch (currentSong->persistentView.sessionLayout) {
		case SessionLayoutType::SessionLayoutTypeRows: {
			currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
			break;
		}
		case SessionLayoutType::SessionLayoutTypeGrid: {
			currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
			break;
		}
		// explicit fallthrough cases
		case SessionLayoutType::SessionLayoutTypeMaxElement:;
		}
		renderLayoutChange();
	}
}

void SessionView::renderLayoutChange(bool displayPopup) {
	// After change
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeRows) {
		if (displayPopup) {
			display->displayPopup("Rows");
		}
		selectedClipYDisplay = 255;
		currentSong->persistentView.songViewYScroll =
		    (std::ssize(currentSong->live.clips.session_clips) - kDisplayHeight);
	}
	else if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		if (displayPopup) {
			display->displayPopup("Grid");
		}
		currentSong->persistentView.songGridScrollX = 0;
		currentSong->persistentView.songGridScrollY = 0;
	}

	requestRendering(&sessionView, 0xFFFFFFFF, 0xFFFFFFFF);
	view.flashPlayEnable();
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		if (!gridSelectedClipPulsing) {
			gridPulseSelectedClip();
		}
	}
}

void SessionView::selectSpecificLayout(SessionLayoutType layout) {
	gridSetDefaultMode();
	gridResetPresses();
	gridModeActive = gridModeSelected;

	if (currentSong->persistentView.sessionLayout != layout) {
		currentSong->persistentView.sessionLayout = layout;
		renderLayoutChange(false);
	}
	else {
		requestRendering(&sessionView, 0xFFFFFFFF, 0xFFFFFFFF);
		view.flashPlayEnable();
	}
}

void SessionView::enterMacrosConfigMode() {
	previousLayout = currentSong->persistentView.sessionLayout;
	currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
	gridModeActive = SessionGridModeMacros;
	requestRendering(&sessionView, 0xFFFFFFFF, 0xFFFFFFFF);
	view.flashPlayEnable();
}

void SessionView::exitMacrosConfigMode() {
	selectSpecificLayout(previousLayout);
}

ActionResult SessionView::padPassedBeneath(int32_t x, int32_t y, int32_t velocity) {
	// The song macros window hands its pads straight to the grid's macro handling; the MIDI learn window to the view's
	// own pad action.
	if (gridModeActive == SessionGridModeMacros) {
		return gridHandlePads(x, y, velocity);
	}
	return padAction(x, y, velocity);
}

ActionResult SessionView::scrollPassedBeneath(bool horizontal, int32_t offset) {
	if (gridModeActive == SessionGridModeMacros) {
		return horizontal ? gridHandleScroll(offset, 0) : gridHandleScroll(0, offset);
	}
	return horizontal ? horizontalEncoderAction(offset) : verticalEncoderAction(offset);
}

bool SessionView::enterMidiLearnMode() {
	// `View::startMIDILearn` arms only from these two; anything else leaves the grid mode as it was.
	if (currentUIMode != UI_MODE_NONE && currentUIMode != UI_MODE_MIDI_LEARN) {
		return false;
	}
	learningFromMenu_ = true;
	previousGridModeActive = gridModeActive;
	gridModeActive = SessionGridModeLaunch;
	requestRendering(&sessionView, 0xFFFFFFFF, 0xFFFFFFFF);
	view.startMIDILearn();
	return true;
}

void SessionView::exitMidiLearnMode() {
	learningFromMenu_ = false;
	view.endMIDILearn();
	gridModeActive = previousGridModeActive;
	requestRendering(&sessionView, 0xFFFFFFFF, 0xFFFFFFFF);
}

bool SessionView::gridRenderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {

	// Section column
	uint32_t sectionColumnIndex = kDisplayWidth;
	for (int32_t y = (kGridHeight - 1); y >= 0; --y) {
		if (gridModeActive == SessionGridModeMacros) {
			view.renderMacros(sectionColumnIndex, y, selectedMacro, image, occupancyMask);
		}
		else {
			occupancyMask[y][sectionColumnIndex] = 64;

			auto section = gridSectionFromY(y);
			RGB& ptrSectionColour = image[y][sectionColumnIndex];

			ptrSectionColour = defaultClipSectionColours[gridSectionFromY(y)];

			if (view.midiLearnFlashOn && gridModeActive == SessionGridModeLaunch) {
				// MIDI colour if necessary
				if (currentSong->project.mappings.find(
				        deluge::project::SectionLaunchTarget{static_cast<uint8_t>(section)})
				    != nullptr) {
					ptrSectionColour = colours::midi_command;
				}

				else {
					// If user assigning MIDI controls and has this section selected, flash to half brightness
					if (currentSong && view.isLearningSection(section)) {
						ptrSectionColour = ptrSectionColour.dim();
					}
				}
			}
		}

		gridRenderActionModes(y, image, occupancyMask);
	}

	return true;
}

void SessionView::gridRenderActionModes(int32_t y, RGB image[][kDisplayWidth + kSideBarWidth],
                                        uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	// Action modes column
	uint32_t actionModeColumnIndex = kDisplayWidth + 1;
	bool modeExists = true;
	bool modeActive = false;
	RGB modeColour = colours::black;

	bool enableLoopPads =
	    runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnableGridViewLoopPads) == RuntimeFeatureStateToggle::On;

	switch (y) {
	case GridMode::GREEN: {
		modeActive = (gridModeActive == SessionGridModeLaunch);
		modeColour = colours::green; // Green
		break;
	}
	case GridMode::BLUE: {
		modeActive = (gridModeActive == SessionGridModeEdit);
		modeColour = colours::blue; // Blue
		break;
	}
	case GridMode::RED: {
		if (enableLoopPads) {
			modeActive = matrixDriver.isPadPressed(kDisplayWidth + 1, RED);
			modeColour = colours::red; // Red
		}
		break;
	}
	case GridMode::MAGENTA: {
		if (enableLoopPads) {
			modeActive = matrixDriver.isPadPressed(kDisplayWidth + 1, MAGENTA);
			modeColour = colours::magenta; // Magenta
		}
		break;
	}

	default: {
		modeExists = false;
		break;
	}
	}
	occupancyMask[y][actionModeColumnIndex] = (modeExists ? 1 : 0);
	image[y][actionModeColumnIndex] = modeColour.adjust(255, (modeActive ? 1 : 8));
}

bool SessionView::gridRenderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                     uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) {

	// Clear just the main pads
	for (int32_t xDisplay = 0; xDisplay < kDisplayWidth; xDisplay++) {
		for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
			image[yDisplay][xDisplay] = {0, 0, 0};
			occupancyMask[yDisplay][xDisplay] = 0;
		}
	}

	// Iterate over all clips and render them where they are
	auto trackCount = gridTrackCount();

	PadLEDs::renderingLock = true;

	for (int32_t idxClip = 0; idxClip < std::ssize(currentSong->live.clips.session_clips); ++idxClip) {
		Clip* clip = currentSong->live.clips.session_clips[idxClip];
		auto trackIndex = gridTrackIndexFromTrack(clip->output, trackCount);
		if (trackIndex < 0) {
			D_PRINTLN("Global output list mismatch");
			continue; // Should never happen but theoretically global output list can diverge from clip pointers
		}

		auto x = gridXFromTrack(trackIndex);
		auto y = gridYFromSection(clip->section());

		// Render colour for every valid clip
		// make sure the square hasn't already been written to - otherwise multiple clips in the same section will
		// overwrite each other. getClipFromPads uses the first in the list (grows from start, so furthest down in rows
		// mode), using the first clip here keeps it consistent
		if (x >= 0 && y >= 0 && occupancyMask[y][x] == 0) {
			occupancyMask[y][x] = 64;
			image[y][x] = gridRenderClipColor(clip, x, y);
		}
	}

	PadLEDs::renderingLock = false;

	return true;
}

RGB SessionView::gridRenderClipColor(Clip* clip, int32_t x, int32_t y, bool renderPulse) {
	// Greyout all clips during record button pressed or soloing, overwrite for clips that shouldn't be greyed out
	bool greyout = (viewingRecordArmingActive || currentSong->getAnyClipsSoloing());

	// Handle record button pressed
	if (viewingRecordArmingActive && clip->armedForRecording) {
		if (view.blinkOn) {
			bool shouldGoPurple = (clip->type == ClipType::AUDIO && ((AudioClip*)clip)->overdubsShouldCloneOutput);

			// Bright colour
			if (clip->wantsToBeginLinearRecording(currentSong)) {
				if (shouldGoPurple) {
					return colours::magenta;
				}
				return colours::red;
			}

			// Dull colour, cos can't actually begin linear recording despite being armed
			if (shouldGoPurple) {
				return colours::magenta_dull;
			}
			return colours::red_dull;
		}
	}

	// MIDI Learning
	if (view.midiLearnFlashOn) {
		if (learningFromMenu_) {
			// Clip arm learned
			if (clip->muteMIDICommand.containsSomething()) {
				return colours::midi_command;
			}
			// Selected but unlearned
			if (view.learnedThing == &clip->muteMIDICommand) {
				return colours::black; // Flash black
			}
		}
		else {
			// Instrument learned
			OutputType type = clip->output->type;
			bool canLearn = (type != OutputType::AUDIO && type != OutputType::NONE);
			if (canLearn && ((MelodicInstrument*)clip->output)->midiInput.containsSomething()) {
				return colours::midi_command;
			}

			// Selected but unlearned
			if (view.thingPressedForMidiLearn == MidiLearn::INSTRUMENT_INPUT
			    && view.learnedThing == &((MelodicInstrument*)clip->output)->midiInput) {
				return colours::black; // Flash black
			}
		}
	}

	// Set a random colour if unset and convert to result colour
	if (clip->output->colour == 0) {
		lastColour = std::fmod(lastColour + colourStep + 192, 192);
		clip->output->setColour(static_cast<int16_t>(lastColour));
	}

	RGB resultColour = RGB::fromHue(clip->output->colour);

	// Black phase of arm flashing
	if (view.clipArmFlashOn && clip->armState != ArmState::OFF) {
		return colours::black;
	}

	// If we're currently pulsing this clip and we have the current pulse colour, use that instead
	if (!viewingRecordArmingActive && renderPulse && (clip == selectedClipForPulsing)) {
		return gridSelectedClipRenderedColour;
	}

	bool macroActive = false;
	if (gridModeActive == SessionGridModeMacros && selectedMacro >= 0) {
		auto& macro = currentSong->project.arrangement.session_macros[selectedMacro];
		if (macro.kind == SessionMacroKind::CLIP_LAUNCH) {
			macroActive = (macro.clip_id == clip->id());
		}
		else if (macro.kind == SessionMacroKind::OUTPUT_CYCLE) {
			macroActive = (macro.output_id.has_value() && macro.output_id == clip->output->id());
		}
		else if (macro.kind == SessionMacroKind::SECTION) {
			macroActive = (macro.section == clip->section());
		}

		if (macroActive) {
			resultColour = RGB(255, 255, 255);
		}
		else {
			resultColour = RGB::fromHue(clip->output->colour);
		}
	}

	// If we are not in record arming mode make this clip full colour for being soloed
	if ((clip->soloingInSessionMode || clip->armState == ArmState::ON_TO_SOLO) && !viewingRecordArmingActive) {
		greyout = false;
	}

	// If clip is not active or grayed out - dim it
	else if (!clip->activeIfNoSolo) {
		resultColour =
		    resultColour.transform([macroActive](auto chan) { return ((float)chan / 255) * (macroActive ? 64 : 10); });
	}

	if (greyout) {
		return resultColour.greyOut(6500000);
	}

	return resultColour;
}

Clip* SessionView::gridCloneClip(Clip* sourceClip) {
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithSong(modelStackMemory, currentSong)->addTimelineCounter(sourceClip);

	Error error = sourceClip->clone(modelStack, false);
	if (error != Error::NONE) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return nullptr;
	}

	return (Clip*)modelStack->getTimelineCounter();
}

Clip* SessionView::gridCreateClipInTrack(Output* targetOutput) {
	Clip* sourceClip = nullptr;
	for (int32_t idxClip = 0; idxClip < std::ssize(currentSong->live.clips.session_clips); ++idxClip) {
		Clip* clip = currentSong->live.clips.session_clips[idxClip];
		if (clip->output == targetOutput) {
			sourceClip = clip;
			break;
		}
	}

	if (sourceClip == nullptr && targetOutput->getActiveClip() != nullptr) {
		sourceClip = targetOutput->getActiveClip();
	}

	if (sourceClip == nullptr) {
		return nullptr;
	}

	// New method is cloning full clip and emptying it
	Clip* newClip = gridCloneClip(sourceClip);
	if (newClip == nullptr) {
		return nullptr; // Out of memory: gridCloneClip() has shown the error, and gridPlaceNewClip() takes the null
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, newClip);
	// Cleared of everything, recording nothing: the clear is the new clip's recipe, before it reaches the model
	bool clearAutomation = true;
	bool clearSequenceAndMPE = true;
	newClip->clear(nullptr, modelStack, clearAutomation, clearSequenceAndMPE);

	// For safety we set it up exactly as we want it
	setupNewClip(newClip);

	return newClip;
}

bool SessionView::createNewTrackForAudioClip(AudioClip* newClip) {
	// Suss output
	AudioOutput* newOutput = currentSong->createNewAudioOutput();
	if (!newOutput) {
		return false;
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
	newClip->setOutput(modelStack->addTimelineCounter(newClip), newOutput);

	return true;
}

bool SessionView::createNewTrackForInstrumentClip(OutputType type, InstrumentClip* clip, bool copyDrumsFromClip,
                                                  const deluge::storage::AcquireResult* acquired) {
	bool instrumentAlreadyInSong = false;
	if (type == OutputType::SYNTH || type == OutputType::KIT) {
		if (acquired == nullptr) {
			// A Synth or Kit track is made from a preset something else acquired: InstrumentLoad for a gesture, the
			// fixture loader for a scenario. Nothing walks the card from here.
			return false;
		}
		Error error = setPresetOrNextUnlaunchedOne(clip, type, &instrumentAlreadyInSong, copyDrumsFromClip, *acquired);
		if (error != Error::NONE || instrumentAlreadyInSong) {
			if (error != Error::NONE) {
				display->displayError(error);
			}
			return false;
		}
	}
	else if (type == OutputType::MIDI_OUT || type == OutputType::CV) {
		clip->output = currentSong->getNonAudioInstrumentToSwitchTo(type, Availability::INSTRUMENT_UNUSED, 0, -1,
		                                                            &instrumentAlreadyInSong);
		deluge::bridge::mark_topology_dirty();
		if (clip->output == nullptr) {
			return false;
		}

		auto error = clip->setNonAudioInstrument((Instrument*)(clip->output), currentSong);
		if (error != Error::NONE) {
			display->displayError(error);
			return false;
		}
	}
	else {
		return false;
	}

	if (!instrumentAlreadyInSong) {
		currentSong->addOutput(clip->output);
	}

	if (!clip->output->getActiveClip()) {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

		clip->output->setActiveClip(modelStackWithTimelineCounter);
	}

	return true;
}

AudioClip* SessionView::gridCreateAudioClipWithNewTrack() {
	// Allocate new clip
	void* memory = deluge::memory::alloc_fast(sizeof(AudioClip));
	if (!memory) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return nullptr;
	}

	AudioClip* newClip = new (memory) AudioClip(*currentSong);
	if (!createNewTrackForAudioClip(newClip)) {
		newClip->~AudioClip();
		delugeDealloc(memory);
		display->displayError(Error::INSUFFICIENT_RAM);
		return nullptr;
	}

	// For safety we set it up exactly as we want it
	setupNewClip(newClip);

	return newClip;
}

InstrumentClip* SessionView::gridCreateInstrumentClipWithNewTrack(OutputType type,
                                                                  const deluge::storage::AcquireResult* acquired) {
	// Allocate new clip
	void* memory = deluge::memory::alloc_fast(sizeof(InstrumentClip));
	if (!memory) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return nullptr;
	}

	InstrumentClip* newClip = new (memory) InstrumentClip(*currentSong);
	if (!createNewTrackForInstrumentClip(type, newClip, true, acquired)) {
		newClip->~InstrumentClip();
		delugeDealloc(memory);
		return nullptr;
	}

	// For safety we set it up exactly as we want it
	setupNewClip(newClip);

	return newClip;
}

// For safety we set it up the new clip exactly as we want it
void SessionView::setupNewClip(Clip* newClip) {
	newClip->setColourOffset(random(72));
	newClip->soloingInSessionMode = false;
	newClip->wasActiveBefore = false;
	newClip->isPendingOverdub = false;
	newClip->isUnfinishedAutoOverdub = false;
	newClip->armState = ArmState::OFF;

	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		newClip->setLoopLength(currentSong->getBarLength());
		newClip->activeIfNoSolo = false;
	}
	else {
		uint32_t currentDisplayLength = currentSong->persistentView.xZoom[NAVIGATION_CLIP] * kDisplayWidth;
		uint32_t oneBar = currentSong->getBarLength();

		// Default Clip length. Default to current zoom, minimum 1 bar
		int32_t newClipLength = std::max(currentDisplayLength, oneBar);

		newClip->setLoopLength(newClipLength);

		if (playbackHandler.playbackState
		    && (currentPlaybackMode == &arrangement || !playbackHandler.isEitherClockActive())) {
			newClip->activeIfNoSolo = false;
		}
	}

	if (newClip->type == ClipType::AUDIO) {
		if (currentSong->defaultAudioClipOverdubOutputCloning == -1) {
			currentSong->defaultAudioClipOverdubOutputCloning = 1;
			// For each Clip in session
			for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
				Clip* clip = currentSong->live.clips.session_clips[c];

				if (clip->type == ClipType::AUDIO && clip->armedForRecording) {
					currentSong->defaultAudioClipOverdubOutputCloning = ((AudioClip*)clip)->overdubsShouldCloneOutput;
					break;
				}
			}
		}
		deluge::edits::audioClipSettingFor(
		    *static_cast<AudioClip*>(newClip), "overdubsShouldCloneAudioTrack",
		    deluge::serialization::Value::makeNumber(currentSong->defaultAudioClipOverdubOutputCloning ? 1 : 0));
	}
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstack-usage="
void SessionView::copyClipName(Clip* source, Clip* target, Output* targetOutput) {
	if (source->name.empty()) {
		return;
	}
	// Start from the original clip name. We have max 12 sections, so being able to append
	// a two digit number is enough.
	std::string newName;
	newName.append(source->name.c_str());
	// If the name already exists on the target output, we'll append a number. We start from 2,
	// because "BRIDGE" & "BRIDGE2" make more sense than "BRIDGE" & "BRIDGE1".
	int32_t counter = 2;
	// If the original ends in a number, grab it instead.
	int32_t sourceEnd = newName.size();
	int32_t end = sourceEnd;
	while (end > 0 && isdigit(newName.data()[end - 1])) {
		end--;
	}
	if (end < sourceEnd) {
		counter = atoi(newName.data() + end);
	}
	// Keep trying until we have a name that's unique on the output.
	std::string newNameString;
	newNameString = newName.data();
	while (targetOutput->getClipFromName(newNameString.c_str()) != nullptr) {
		newName.resize(end);
		newName += deluge::string::fromInt(counter++);
		newNameString = newName.data();
	}
	deluge::edits::clipSettingFor(*target, "name",
	                              deluge::serialization::Value::makeScalar(std::string{newName.data()}));
}
#pragma GCC diagnostic pop

Clip* SessionView::gridCreateClip(uint32_t targetSection, Output* targetOutput, Clip* sourceClip,
                                  const deluge::storage::AcquireResult* acquired) {
	// A clip that stays on a track is one undo step (gridPlaceNewClip); one that moves to another track or makes one
	// has no undo yet, so the history goes
	if (targetOutput == nullptr || (sourceClip != nullptr && targetOutput != sourceClip->output)) {
		actionLogger.deleteAllLogs();
	}

	Clip* newClip = nullptr;

	// From source
	if (sourceClip != nullptr) {
		// Can't convert between audio and non audio tracks
		if (targetOutput) {
			bool sourceIsAudio = (sourceClip->output->type == OutputType::AUDIO);
			bool targetIsAudio = (targetOutput->type == OutputType::AUDIO);
			if (sourceIsAudio != targetIsAudio) {
				display->displayPopup(l10n::get(l10n::String::STRING_FOR_CANT_CONVERT_TYPE));
				return nullptr;
			}
		}

		// First we make an identical copy
		newClip = gridCloneClip(sourceClip);
		if (newClip == nullptr) {
			return nullptr;
		}
		// ...with a derived name
		copyClipName(sourceClip, newClip, targetOutput);
	}

	// Create new clip in existing track
	else if (targetOutput != nullptr) {
		newClip = gridCreateClipInTrack(targetOutput);
	}

	// Create new clip in new track -- not reachable here. That path has to wait for the user to pick a
	// clip type, which is a later tick, so it is split across beginGridNewTrackClip() and
	// finishGridNewTrackClip() instead. Callers go to the former; this function only ever completes the
	// paths that can finish synchronously.
	else {
		return nullptr;
	}

	return gridPlaceNewClip(newClip, targetSection, targetOutput, sourceClip, acquired);
}

Clip* SessionView::gridPlaceNewClip(Clip* newClip, uint32_t targetSection, Output* targetOutput, Clip* sourceClip,
                                    const deluge::storage::AcquireResult* acquired) {
	if (newClip == nullptr) {
		return nullptr;
	}

	// Set new clip section and add it to the list
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithSong(modelStackMemory, currentSong)->addTimelineCounter(newClip);

	newClip->setSection(targetSection);
	if (newClip->type == ClipType::INSTRUMENT) {
		((InstrumentClip*)newClip)->onKeyboardScreen = false;
	}

	// A clip that stays on its track reaches the model by id, one undo step; one moving to another track or making
	// one still goes in directly (a clip changing track, and track Edits, come later)
	if (targetOutput != nullptr && (sourceClip == nullptr || targetOutput == sourceClip->output)) {
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		const std::expected<deluge::project::ClipId, Error> handed =
		    deluge::edits::hand_in(ctx, *newClip, deluge::model::ClipList::SESSION, 0,
		                           deluge::edits::StepOpening{.type = ActionType::CLIP_EDIT,
		                                                      .addition = ActionAddition::NOT_ALLOWED,
		                                                      .break_history_without_step = true},
		                           nullptr);
		if (!handed) {
			display->displayError(handed.error()); // the hand-in let go of the clip
			return nullptr;
		}
	}
	else if (!currentSong->live.clips.session_clips.insertClipAt(newClip, 0)) {
		newClip->~Clip();
		delugeDealloc(newClip);
		display->displayError(Error::INSUFFICIENT_RAM);
		return nullptr;
	}
	else {
		deluge::model::clip_writes::adopt(*currentSong, *newClip);
	}

	// If we copied from source and the clip should go in another track we need to move it after putting it in the
	// session Remember this assumes a non Audio clip
	if (sourceClip != nullptr) {
		if (sourceClip->type == ClipType::INSTRUMENT) {
			InstrumentClip* newInstrumentClip = (InstrumentClip*)newClip;
			// Create a new track for the clip
			if (targetOutput == nullptr) {
				if (!createNewTrackForInstrumentClip(sourceClip->output->type, newInstrumentClip, false, acquired)) {
					currentSong->live.clips.session_clips.erase(currentSong->live.clips.session_clips.begin() + 0);
					deluge::model::clip_writes::adopt(*currentSong, *newClip);
					newClip->~Clip();
					delugeDealloc(newClip);
					return nullptr;
				}

				targetOutput = newInstrumentClip->output;
			}

			// Different instrument, switch the cloned clip to it
			else if (targetOutput != sourceClip->output) {
				Error error = newInstrumentClip->changeInstrument(modelStack, (Instrument*)targetOutput, nullptr,
				                                                  InstrumentRemoval::NONE);
				if (error != Error::NONE) {
					display->displayPopup(l10n::get(l10n::String::STRING_FOR_SWITCHING_TO_TRACK_FAILED));
				}

				if (targetOutput->type == OutputType::KIT) {
					newInstrumentClip->yScroll = 0;
				}
			}
		}

		else if (sourceClip->type == ClipType::AUDIO) {
			AudioClip* newAudioClip = (AudioClip*)newClip;

			if (targetOutput == nullptr) {
				AudioOutput* newOutput = currentSong->createNewAudioOutput();
				if (!newOutput) {
					display->displayPopup(l10n::get(l10n::String::STRING_FOR_SWITCHING_TO_TRACK_FAILED));
				}
				else {
					targetOutput = newOutput;
				}
			}

			if (targetOutput && targetOutput != sourceClip->output && targetOutput->type == OutputType::AUDIO) {
				((AudioOutput*)targetOutput)->cloneFrom((AudioOutput*)(sourceClip->output));
				deluge::bridge::cloneOutputMappings(*sourceClip->output, *targetOutput,
				                                    *currentSong); // the learned knobs it cloned
				newAudioClip->setOutput(modelStack, targetOutput);
			}
		}
	}

	// Figure out the play pos for the new Clip if we're currently playing
	resyncNewClip(newClip, modelStack);

	// Set to active for new tracks
	if (targetOutput == nullptr && !newClip->output->getActiveClip()) {
		newClip->output->setActiveClip(modelStack);
	}
	// set it active in the song
	gridSelectClipForPulsing(*newClip);
	currentSong->setCurrentClip(newClip);
	return newClip;
}

void SessionView::gridClonePad(uint32_t sourceX, uint32_t sourceY, uint32_t targetX, uint32_t targetY) {
	Clip* sourceClip = gridClipFromCoords(sourceX, sourceY);
	if (sourceClip == nullptr) {
		return;
	}

	// Don't allow copying recording clips
	if (sourceClip->getCurrentlyRecordingLinearly()) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_CANT_CLONE_AUDIO_IN_OTHER_TRACK));
		return;
	}

	Clip* targetClip = gridClipFromCoords(targetX, targetY);
	if (targetClip != nullptr) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_TARGET_FULL));
		return;
	}

	Output* targetOutput = gridTrackFromX(targetX, gridTrackCount());
	const uint32_t targetSection = gridSectionFromY(targetY);

	// Copying into an EMPTY track column is the one arm that has to acquire an instrument for the new
	// track (gridPlaceNewClip() -> createNewTrackForInstrumentClip()), so it goes through an
	// InstrumentLoad acquisition, which reads the card. Every other copy re-uses an existing Output and
	// stays synchronous (spec section 2c). The "COPIED" popup is this gesture's tail and goes with it,
	// rather than firing before the copy it is announcing.
	if (targetOutput == nullptr && sourceClip->type == ClipType::INSTRUMENT
	    && (sourceClip->output->type == OutputType::SYNTH || sourceClip->output->type == OutputType::KIT)) {
		deluge::storage::PresetRequest request{
		    .consumer = deluge::storage::PresetConsumer::SessionNewTrackClone,
		    .outputType = sourceClip->output->type,
		    .availability = Availability::INSTRUMENT_UNUSED,
		    .targetSection = targetSection,
		    // Set purely so `sourceClip` gets a liveness re-check: PresetAcquirer's follow-up gates every
		    // follow-up on PresetAcquirer::isStillLive(oldInstrument), and without this the completion
		    // could dereference a source clip deleted while the acquisition was in flight. The type test
		    // above already established this Output is a SYNTH or KIT Instrument.
		    .oldInstrument = (Instrument*)sourceClip->output,
		    .sourceClip = sourceClip,
		};
		// A dropped gesture copies nothing and shows no "COPIED" -- the target column stays empty, which
		// is what it already showed. See PresetAcquirer::dispatch()'s doc.
		(void)deluge::gui::presetAcquirer.dispatch(request);
		return;
	}

	gridCreateClip(targetSection, targetOutput, sourceClip);
	display->popupTextTemporary("COPIED");
}

// Run by InstrumentLoad once the acquisition has landed. targetOutput is null by construction: this
// consumer exists only for the empty-track-column arm above.
void SessionView::completeNewTrackClone(uint32_t targetSection, Clip* sourceClip,
                                        const deluge::storage::AcquireResult* acquired) {
	gridCreateClip(targetSection, nullptr, sourceClip, acquired);
	display->popupTextTemporary("COPIED");
}

// The new-track grid gesture, split in two because it has to wait for the user to choose a clip type.
//
// beginGridNewTrackClip() opens the picker and returns; the pad handler goes back to its loop. When the
// choice arrives, exitTrackCreation() calls finishGridNewTrackClip(), which creates the clip and hands it
// to whichever of the two post-create halves below the gesture asked for. Press x/y are unpacked from the
// packed arg (y<<16 | x), which is carried across the wait rather than a stack.

void SessionView::beginGridNewTrackClip(PendingGridClip which, uint32_t packedXY) {
	// only create track and clip if you're pressing in an empty track column immediately to
	// to the right of another not-empty track column
	auto maxTrack = gridTrackCount();
	if (!((gridFirstPressedX > 0) && (gridTrackFromX(gridFirstPressedX - 1, maxTrack)))) {
		clipPressEnded();
		return;
	}
	pendingGridClip = which;
	pendingGridClipXY = packedXY;
	setupTrackCreation();
	createClip = true;
}

void SessionView::finishGridNewTrackClip() {
	if (pendingGridClip == PendingGridClip::NONE) {
		return;
	}
	const PendingGridClip which = pendingGridClip;
	const uint32_t packedXY = pendingGridClipXY;
	pendingGridClip = PendingGridClip::NONE;

	// createClip is the accept/cancel signal: backing out of the picker clears it.
	if (!createClip) {
		return;
	}
	createClip = false;

	const OutputType toCreate = context_menu::clip_settings::newClipType.toCreate;

	// Read HERE, not in the continuation: both callers of exitTrackCreation() run clipPressEnded() ->
	// gridResetPresses() the instant it returns (session_view.cpp, the first-finger-up and empty-pad
	// release paths), which sets gridFirstPressedX/Y to -1. The synchronous version compared against
	// them at this point, while the press was still live; a completion comparing against them later
	// would always conclude "released" and take the other branch -- for ENTER, transitioning into the
	// clip instead of holding it. So the answer is snapshotted, exactly like every other piece of
	// state that crosses a dispatch.
	const int32_t pressX = static_cast<int32_t>(packedXY & 0xFFFF);
	const int32_t pressY = static_cast<int32_t>((packedXY >> 16) & 0xFFFF);
	const bool padStillPressed = (pressX == gridFirstPressedX && pressY == gridFirstPressedY);

	// Synth/Kit need a preset off the card for createNewClip(), so InstrumentLoad acquires it and the
	// create-and-place half plus this continuation's own tail run once it lands. Audio, MIDI and CV read
	// no card and stay synchronous. Each continuation gets its own consumer: their tails
	// (gridNewTrackClipEntered() vs gridNewTrackClipSelected()) are different functions.
	if (toCreate == OutputType::SYNTH || toCreate == OutputType::KIT) {
		deluge::storage::PresetRequest request{
		    .consumer = (which == PendingGridClip::ENTER) ? deluge::storage::PresetConsumer::SessionNewTrackEnter
		                                                  : deluge::storage::PresetConsumer::SessionNewTrackSelect,
		    .outputType = toCreate,
		    .availability = Availability::INSTRUMENT_UNUSED,
		    .packedXY = packedXY,
		    .padStillPressed = padStillPressed,
		};
		// A dropped gesture creates nothing; the picker is already closed and the press already ended,
		// so there is nothing left half-applied. See PresetAcquirer::dispatch()'s doc.
		(void)deluge::gui::presetAcquirer.dispatch(request);
		return;
	}

	if (which == PendingGridClip::ENTER) {
		completeNewTrackGridEnter(toCreate, packedXY, padStillPressed);
	}
	else {
		completeNewTrackGridSelect(toCreate, packedXY, padStillPressed);
	}
}

Clip* SessionView::createGridNewTrackClip(OutputType type, uint32_t packedXY,
                                          const deluge::storage::AcquireResult* acquired) {
	Clip* newClip = createNewClip(type, -1, acquired);
	if (newClip == nullptr) {
		clipPressEnded();
		return nullptr;
	}
	// if we made a clip, update last type created
	lastTypeCreated = type;

	const int32_t y = static_cast<int32_t>((packedXY >> 16) & 0xFFFF);
	return gridPlaceNewClip(newClip, gridSectionFromY(y), nullptr, nullptr);
}

// Synth/Kit arrive here from InstrumentLoad once the acquisition has landed; Audio/MIDI/CV inline.
void SessionView::completeNewTrackGridEnter(OutputType type, uint32_t packedXY, bool padStillPressed,
                                            const deluge::storage::AcquireResult* acquired) {
	Clip* clip = createGridNewTrackClip(type, packedXY, acquired);
	if (clip == nullptr) {
		return;
	}
	gridNewTrackClipEntered(clip, padStillPressed);
}

// Synth/Kit arrive here from InstrumentLoad once the acquisition has landed; Audio/MIDI/CV inline.
void SessionView::completeNewTrackGridSelect(OutputType type, uint32_t packedXY, bool padStillPressed,
                                             const deluge::storage::AcquireResult* acquired) {
	Clip* clip = createGridNewTrackClip(type, packedXY, acquired);
	if (clip == nullptr) {
		return;
	}
	gridNewTrackClipSelected(clip, padStillPressed);
}

void SessionView::gridNewTrackClipEntered(Clip* clip, bool padStillPressed) {
	// New track: start it playing immediately.
	gridToggleClipPlay(clip, true);
	// If the pad was released during selection, just select + transition; otherwise treat it as a held
	// clip press. `padStillPressed` is the caller's snapshot of that comparison, not a live read of
	// gridFirstPressedX/Y -- see finishGridNewTrackClip() for why re-reading them here is wrong.
	if (!padStillPressed) {
		gridSelectClipForPulsing(*clip);
		currentSong->setCurrentClip(clip);
		transitionToViewForClip(clip);
		return;
	}
	deluge::hid::display::OLED::removePopup();
	view.displayOutputName(clip->output, true, clip);
	gridSelectClipForPulsing(*clip);
	currentSong->setCurrentClip(clip);
	currentUIMode = UI_MODE_CLIP_PRESSED_IN_SONG_VIEW;
	performActionOnPadRelease = true;
	selectedClipTimePressed = AudioEngine::audioSampleTimer;
	view.setActiveModControllableTimelineCounter(clip);
}

void SessionView::gridNewTrackClipSelected(Clip* clip, bool padStillPressed) {
	// If playing and Rec enabled, an empty-pad create can start it playing.
	if (playbackHandler.playbackState && playbackHandler.recording == RecordingMode::NORMAL
	    && FlashStorage::gridEmptyPadsCreateRec) {
		gridToggleClipPlay(clip, Buttons::isShiftButtonPressed());
	}
	gridSelectClipForPulsing(*clip);
	currentSong->setCurrentClip(clip);
	// Allow clip control (selection) if still holding the original pad -- the caller's snapshot, for
	// the same reason gridNewTrackClipEntered() takes one.
	if (padStillPressed) {
		currentUIMode = UI_MODE_CLIP_PRESSED_IN_SONG_VIEW;
		view.displayOutputName(clip->output, true, clip);
		display->cancelPopup();
		view.setActiveModControllableTimelineCounter(clip);
	}
}

void SessionView::gridStartSection(uint32_t section, bool instant) {
	if (instant) {
		currentSong->turnSoloingIntoJustPlaying(currentSong->project.arrangement.sections[section].num_repetitions
		                                        > -1);

		for (int32_t idxClip = 0; idxClip < std::ssize(currentSong->live.clips.session_clips); ++idxClip) {
			Clip* clip = currentSong->live.clips.session_clips[idxClip];

			if ((clip->section() == section && !clip->activeIfNoSolo)
			    || (clip->section() != section && clip->activeIfNoSolo)) {
				gridToggleClipPlay(clip, instant);
			}
			else {
				clip->armState = ArmState::OFF;
			}
		}

		session.launchSchedulingMightNeedCancelling();
	}
	else {
		session.armSection(section, kInternalButtonPressLatency);
	}
}

void SessionView::gridToggleClipPlay(Clip* clip, bool instant) {
	session.toggleClipStatus(clip, nullptr, instant, kInternalButtonPressLatency);
}

ActionResult SessionView::gridHandlePads(int32_t x, int32_t y, int32_t on) {
	// Except for the path to sectionPadAction in the original function all paths contained this check. Can probably
	// be refactored

	if (currentUIMode == UI_MODE_EXPLODE_ANIMATION || currentUIMode == UI_MODE_IMPLODE_ANIMATION
	    || songLoader.isLoadingSong()) {
		return ActionResult::DEALT_WITH;
	}

	// Right sidebar column - action modes
	if (x > kDisplayWidth) {

		if (on) {
			if (!learningFromMenu_) {
				clipPressEnded();
			}
			gridActiveModeUsed = false;
			bool enableLoopPads = runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnableGridViewLoopPads)
			                      == RuntimeFeatureStateToggle::On;
			switch (y) {
			case GridMode::GREEN: {
				gridModeActive = SessionGridModeLaunch;
				break;
			}
			case GridMode::BLUE: {
				gridModeActive = SessionGridModeEdit;
				break;
			}
			case GridMode::RED: {
				if (enableLoopPads) {
					playbackHandler.tryLoopCommand(GlobalMIDICommand::LOOP);
				}
				break;
			}
			case GridMode::MAGENTA: {
				if (enableLoopPads) {
					playbackHandler.tryLoopCommand(GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING);
				}
				break;
			}
			}
		}
		else {
			if (FlashStorage::defaultGridActiveMode == GridDefaultActiveModeSelection) {
				if (!gridActiveModeUsed) {
					gridModeSelected = gridModeActive;
				}
			}
			else {
				gridSetDefaultMode();
			}

			gridModeActive = gridModeSelected;
		}
	}
	else {
		gridActiveModeUsed = true;

		Clip* clip = gridClipFromCoords(x, y);
		ActionResult modeHandleResult = ActionResult::NOT_DEALT_WITH;
		switch (gridModeActive) {
		case SessionGridModeEdit: {
			modeHandleResult = gridHandlePadsEdit(x, y, on, clip);
			break;
		}
		case SessionGridModeLaunch: {
			modeHandleResult = gridHandlePadsLaunch(x, y, on, clip);
			break;
		}
		case SessionGridModeMacros: {
			modeHandleResult = gridHandlePadsMacros(x, y, on, clip);
			break;
		}
		// explicit fallthrough cases
		case SessionGridModeMaxElement:;
		}

		if (modeHandleResult == ActionResult::DEALT_WITH) {
			return ActionResult::DEALT_WITH;
		}
	}

	if (currentUIMode != UI_MODE_EXPLODE_ANIMATION && currentUIMode != UI_MODE_IMPLODE_ANIMATION) {
		requestRendering(this, 0xFFFFFFFF, 0xFFFFFFFF);
		view.flashPlayEnable();
	}

	return ActionResult::DEALT_WITH;
}

ActionResult SessionView::gridHandlePadsEdit(int32_t x, int32_t y, int32_t on, Clip* clip) {
	// Left sidebar column (sections)
	if (x == kDisplayWidth) {
		// Get pressed section
		auto section = gridSectionFromY(y);
		if (section < 0) {
			return ActionResult::DEALT_WITH;
		}

		// Immediate release of the pad arms the section, holding allows changing repeats
		if (on) {
			enterUIMode(UI_MODE_HOLDING_SECTION_PAD);
			sectionPressed = section;
			beginEditingSectionRepeatsNum();
		}
		else {
			if (isUIModeActive(UI_MODE_HOLDING_SECTION_PAD)) {
				exitUIMode(UI_MODE_HOLDING_SECTION_PAD);
				deluge::hid::display::OLED::removePopup();
			}
		}

		return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
	}

	// Learn MIDI for tracks
	if (currentUIMode == UI_MODE_MIDI_LEARN) {
		gridHandlePadsWithMidiLearnPressed(x, on, clip);

		return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
	}

	if (on) {
		// Only do this if no pad is pressed yet
		if (gridFirstPressedX == -1 && gridFirstPressedY == -1) {
			gridFirstPressedX = x;
			gridFirstPressedY = y;

			// Create new track on empty slots
			if (clip == nullptr) {
				uint32_t trackCount = gridTrackCount();
				auto trackIndex = gridTrackIndexFromX(x, trackCount);

				// Create clip if it does not exist
				if ((x + currentSong->persistentView.songGridScrollX) <= trackCount) {
					Output* track = gridTrackFromX(x, trackCount);
					if (track == nullptr) {
						// New track: opening the clip-type picker cannot finish here, since it
						// waits on the user. Start the gesture and return a provisional result;
						// finishGridNewTrackClip() completes it once the choice arrives.
						beginGridNewTrackClip(PendingGridClip::ENTER,
						                      (static_cast<uint32_t>(y) << 16) | (static_cast<uint32_t>(x) & 0xFFFF));
						return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
					}
					// Existing track: gridCreateClip() does not yield here.
					clip = gridCreateClip(gridSectionFromY(y), track, nullptr);
					// don't update clip selection if we didn't create a clip
					if (clip != nullptr && (x != gridFirstPressedX || y != gridFirstPressedY)) {
						gridSelectClipForPulsing(*clip);
						currentSong->setCurrentClip(clip);
						transitionToViewForClip(clip);
						return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
					}
				}
			}

			if (clip == nullptr) {
				return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
			}
			// removes potential stuck pop-up if you're previewing / entering a clip
			// while holding section pad and repeats popup is displayed
			deluge::hid::display::OLED::removePopup();
			view.displayOutputName(clip->output, true, clip);

			// we've either created or selected a clip, so set it to be current
			gridSelectClipForPulsing(*clip);
			currentSong->setCurrentClip(clip);

			// Allow clip control (selection)
			currentUIMode = UI_MODE_CLIP_PRESSED_IN_SONG_VIEW;
			performActionOnPadRelease = true;
			selectedClipTimePressed = AudioEngine::audioSampleTimer;
			view.setActiveModControllableTimelineCounter(clip);
		}
		// Remember the second press down if empty
		else if (gridSecondPressedX == -1 || gridSecondPressedY == -1) {
			performActionOnPadRelease = false;
			gridSecondPressedX = x;
			gridSecondPressedY = y;
			display->popupText("COPY CLIPS");
		}
	}
	// Release
	else {
		// First finger up
		if (gridFirstPressedX == x && gridFirstPressedY == y) {
			if (currentUIMode == UI_MODE_CREATING_CLIP) {
				// accept the current option on release. -1 for last
				exitTrackCreation(); // will fall back into making a clip
			}
			// Open clip if no other pad was previously pressed, timer has not run out and clip is pressed
			if (isUIModeActive(UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) && performActionOnPadRelease
			    && AudioEngine::audioSampleTimer - selectedClipTimePressed < kShortPressTime) {

				// Not allowed if recording arrangement
				if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
					display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
				}
				else {
					if (clip != nullptr) {
						transitionToViewForClip(clip);
					}
					return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
				}
			}

			clipPressEnded();
		}

		// Second finger up, clone clip
		else if (gridSecondPressedX == x && gridSecondPressedY == y) {
			gridClonePad(gridFirstPressedX, gridFirstPressedY, gridSecondPressedX, gridSecondPressedY);
			gridResetPresses(false, true);
		}
	}

	return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
}
void SessionView::setupTrackCreation() const { // start clip creation, blink LED corresponding to last type created
	context_menu::clip_settings::newClipType.setupAndCheckAvailability();
	openUI(&context_menu::clip_settings::newClipType);
}

ActionResult SessionView::clipCreationButtonPressed(hid::Button i, bool on) {
	using namespace deluge::hid::button;
	OutputType toCreate = buttonToOutputType(i);
	if (toCreate != OutputType::NONE) {
		context_menu::clip_settings::newClipType.toCreate = toCreate;
		exitTrackCreation();
		return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
	}
	// exit on back, cancel creation
	if (i == BACK) {
		createClip = false;
		exitTrackCreation();
		clipPressEnded();
		return ActionResult::DEALT_WITH;
	}
	return ActionResult::NOT_DEALT_WITH;
}
void SessionView::exitTrackCreation() {
	indicator_leds::setLedState(IndicatorLED::SYNTH, false, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false, false);
	indicator_leds::setLedState(IndicatorLED::CV, false, false);
	indicator_leds::setLedState(IndicatorLED::BACK, false, false);
	exitUIMode(UI_MODE_CREATING_CLIP);
	// The single funnel out of the picker, so it is where the deferred gesture resumes.
	finishGridNewTrackClip();
}

ActionResult SessionView::gridHandlePadsLaunch(int32_t x, int32_t y, int32_t on, Clip* clip) {
	if (on && playbackHandler.playbackState && currentPlaybackMode == &arrangement) {
		if (currentUIMode == UI_MODE_NONE) {
			playbackHandler.switchToSession();
		}

		return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
	}

	// Left sidebar column (sections)
	if (x == kDisplayWidth) {
		// Get pressed section
		auto section = gridSectionFromY(y);
		if (section < 0) {
			return ActionResult::DEALT_WITH;
		}

		// MIDI learn section
		if (currentUIMode == UI_MODE_MIDI_LEARN) {
			view.sectionMidiLearnPadPressed(on, section);
			return ActionResult::DEALT_WITH;
		}

		if (on) {
			// Immediate launch if shift pressed
			if (Buttons::isShiftButtonPressed()) {
				gridStartSection(section, true);
			}
			// With green selection enabled, holding the section pad allows changing repeats (like blue mode),
			// while a short press still arms the section on release
			else if (FlashStorage::gridAllowGreenSelection) {
				enterUIMode(UI_MODE_HOLDING_SECTION_PAD);
				performActionOnSectionPadRelease = true;
				sectionPressed = section;
				uiTimerManager.setTimer(TimerName::UI_SPECIFIC, 300);
			}
			else {
				gridStartSection(section, false);
			}
		}
		else {
			if (isUIModeActive(UI_MODE_HOLDING_SECTION_PAD)) {
				// A short press (timer not yet fired) arms the section; a hold just edits repeats
				if (performActionOnSectionPadRelease) {
					session.armSection(sectionPressed, kInternalButtonPressLatency);
				}
				exitUIMode(UI_MODE_HOLDING_SECTION_PAD);
				deluge::hid::display::OLED::removePopup();
				uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
			}
		}

		return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
	}

	if (clip == nullptr) {
		// press on an empty pad
		if (on) {
			auto maxTrack = gridTrackCount();
			Output* track = gridTrackFromX(x, maxTrack);

			// holding one clip, then pressing a second empty clip
			if ((gridFirstPressedX != -1 && gridFirstPressedY != -1)
			    && (gridSecondPressedX == -1 || gridSecondPressedY == -1)) {
				performActionOnPadRelease = false; // doing a copy paste, so don't launch clips
				gridSecondPressedX = x;
				gridSecondPressedY = y;
				display->popupText("COPY CLIPS");
			}
			// next disarm the track if that's the user prefernce and a track exists, unless we're recording and
			// createAndRecord is enabled
			else if (currentUIMode == UI_MODE_NONE && track && FlashStorage::gridEmptyPadsUnarm
			         && (playbackHandler.recording == RecordingMode::OFF || !FlashStorage::gridEmptyPadsCreateRec)) {
				auto maxTrack = gridTrackCount();
				Output* track = gridTrackFromX(x, maxTrack);
				if (track != nullptr) {
					for (int32_t idxClip = 0; idxClip < std::ssize(currentSong->live.clips.session_clips); ++idxClip) {
						Clip* sessionClip = currentSong->live.clips.session_clips[idxClip];
						if (sessionClip->output == track) {
							if (sessionClip->activeIfNoSolo) {
								gridToggleClipPlay(sessionClip, Buttons::isShiftButtonPressed());
							}
							else {
								sessionClip->armState = ArmState::OFF;
							}
						}
					}

					return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
				}
			}
			// lastly create a new clip, either on an existing track or on a new one
			else if (currentUIMode == UI_MODE_NONE) {
				gridFirstPressedX = x;
				gridFirstPressedY = y;
				if (track == nullptr) {
					// New track: the clip-type picker waits on the user, so start the gesture and
					// return a provisional result (see gridHandlePads).
					beginGridNewTrackClip(PendingGridClip::SELECT,
					                      (static_cast<uint32_t>(y) << 16) | (static_cast<uint32_t>(x) & 0xFFFF));
					return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
				}
				// Existing track: gridCreateClip() does not yield here.
				// will create the track if it doesn't exist
				clip = gridCreateClip(gridSectionFromY(y), track, nullptr);
				// If playing and Rec enabled, selecting an empty clip creates a new clip and starts it playing
				// (depending on setting)
				if (clip != nullptr && playbackHandler.playbackState
				    && playbackHandler.recording == RecordingMode::NORMAL && FlashStorage::gridEmptyPadsCreateRec) {
					gridToggleClipPlay(clip, Buttons::isShiftButtonPressed());
				}

				// if you didn't create a clip, don't change clip selection, don't update display and mod controllable
				if (clip != nullptr) {
					gridSelectClipForPulsing(*clip);
					currentSong->setCurrentClip(clip);

					// Allow clip control (selection) if still holding it
					if (x == gridFirstPressedX && y == gridFirstPressedY) {
						currentUIMode = UI_MODE_CLIP_PRESSED_IN_SONG_VIEW;
						view.displayOutputName(clip->output, true, clip);
						display->cancelPopup();

						// this needs to be called after the current clip is set in order to ensure that
						// if midi follow feedback is enabled, it sends feedback for the right clip
						view.setActiveModControllableTimelineCounter(clip);
					}
				}

				return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
			}
		}
		// release on an empty pad
		else {
			// if creating a clip releasing the first pad makes it
			if (isUIModeActive(UI_MODE_CREATING_CLIP)) {
				if (x == gridFirstPressedX && y == gridFirstPressedY) {
					exitTrackCreation();
					clipPressEnded();
				}
			}
			// clone clip on release of second pad
			if (gridSecondPressedX == x && gridSecondPressedY == y) {
				gridClonePad(gridFirstPressedX, gridFirstPressedY, gridSecondPressedX, gridSecondPressedY);
				gridResetPresses(false, true);
				return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
			}
		}

		return ActionResult::DEALT_WITH;
	}

	// Learn MIDI ARM
	if (currentUIMode == UI_MODE_MIDI_LEARN) {
		if (learningFromMenu_) {
			view.clipStatusMidiLearnPadPressed(on, clip);
		}
		else {
			gridHandlePadsWithMidiLearnPressed(x, on, clip);
		}
		return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
	}

	if (FlashStorage::gridAllowGreenSelection) {
		return gridHandlePadsLaunchWithSelection(x, y, on, clip);
	}
	else {
		return gridHandlePadsLaunchImmediate(x, y, on, clip);
	}
}

ActionResult SessionView::gridHandlePadsLaunchImmediate(int32_t x, int32_t y, int32_t on, Clip* clip) {
	// From here all actions only happen on press
	if (!on) {
		return ActionResult::DEALT_WITH;
	}

	gridHandlePadsLaunchToggleArming(clip, Buttons::isShiftButtonPressed());
	return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
}

ActionResult SessionView::gridHandlePadsLaunchWithSelection(int32_t x, int32_t y, int32_t on, Clip* clip) {
	if (on) {
		// Immediate arming, immediate consumption
		if (Buttons::isShiftButtonPressed()) {
			gridHandlePadsLaunchToggleArming(clip, true);
			return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
		}

		if (gridFirstPressedX == -1 && gridFirstPressedY == -1) {
			gridFirstPressedX = x;
			gridFirstPressedY = y;

			// Allow clip control (selection)
			currentUIMode = UI_MODE_CLIP_PRESSED_IN_SONG_VIEW;
			performActionOnPadRelease = true;
			selectedClipTimePressed = AudioEngine::audioSampleTimer;
			gridSelectClipForPulsing(*clip);
			currentSong->setCurrentClip(clip);
			view.displayOutputName(clip->output, true, clip);
			// this needs to be called after the current clip is set in order to ensure that
			// if midi follow feedback is enabled, it sends feedback for the right clip
			view.setActiveModControllableTimelineCounter(clip);
		}
		// Special case, if there are already selected pads we allow immediate arming all others
		else {
			return gridHandlePadsLaunchImmediate(x, y, on, clip);
		}
	}
	else {
		if (gridFirstPressedX == x && gridFirstPressedY == y) {
			if (isUIModeActive(UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) && performActionOnPadRelease
			    && AudioEngine::audioSampleTimer - selectedClipTimePressed < kShortPressTime) {

				gridHandlePadsLaunchToggleArming(clip, false);
			}

			clipPressEnded();
		}
	}

	return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
}

void SessionView::gridHandlePadsLaunchToggleArming(Clip* clip, bool immediate) {
	if (immediate) {
		if (horizontalEncoderPressed) {
			session.soloClipAction(clip, immediate, kInternalButtonPressLatency);
		}
		else {
			gridToggleClipPlay(clip, true);
		}
	}
	else {
		if (horizontalEncoderPressed) {
			session.soloClipAction(clip, immediate, kInternalButtonPressLatency);
		}
		else if (viewingRecordArmingActive) {
			// Here I removed the overdubbing settings
			clip->armedForRecording = !clip->armedForRecording;
			PadLEDs::reassessGreyout(true);
		}
		else if (currentUIMode == UI_MODE_NONE && Buttons::isButtonPressed(deluge::hid::button::RECORD)) {
			clip->armedForRecording = !clip->armedForRecording;
			sessionView.timerCallback();
		}
		else if ((currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW
		          || currentUIMode == UI_MODE_STUTTERING)) {
			gridToggleClipPlay(clip, false);
		}
	}
}

void SessionView::gridHandlePadsWithMidiLearnPressed(int32_t x, int32_t on, Clip* clip) {
	if (clip != nullptr) {
		if (clip->type != ClipType::AUDIO) {
			// Learn + Holding pad = Learn MIDI channel
			Output* output = gridTrackFromX(x, gridTrackCount());
			if (output && (output->type != OutputType::AUDIO && output->type != OutputType::NONE)) {
				view.instrumentMidiLearnPadPressed(on, (Instrument*)output);
			}
		}
		else {
			if (!learningFromMenu_) {
				view.endMIDILearn();
			}
			gui::context_menu::audioInputSelector.audioOutput = (AudioOutput*)clip->output;
			gui::context_menu::audioInputSelector.setupAndCheckAvailability();
			openUI(&gui::context_menu::audioInputSelector);
		}
	}
}

ActionResult SessionView::gridHandlePadsMacros(int32_t x, int32_t y, int32_t on, Clip* clip) {
	if (x < kDisplayWidth) {
		if (selectedMacro == -1 || !on) {
			return ActionResult::DEALT_WITH;
		}
		auto& macro = currentSong->project.arrangement.session_macros[selectedMacro];
		if (gridFirstPressedX != x || gridFirstPressedY != y) {
			if (clip == nullptr) {
				// TODO: be smart and assign output or section if can be determined
				gridFirstPressedX = -1;
				return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
			}
			gridFirstPressedX = x;
			gridFirstPressedY = y;
			macro.kind = SessionMacroKind::CLIP_LAUNCH;
			macro.clip_id = clip->id();
			macro.output_id = currentSong->outputIdFor(*clip->output);
			macro.section = clip->section();
		}
		else {
			int kindIndex = std::to_underlying(macro.kind) + 1;
			if (kindIndex == std::to_underlying(SessionMacroKind::NUM_KINDS)) {
				kindIndex = 0;
			}
			macro.kind = static_cast<SessionMacroKind>(kindIndex);
		}

		renderUIsForOled();

		return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
	}
	else {
		if (on) {
			selectedMacro = (selectedMacro == y) ? -1 : y;
			gridFirstPressedX = -1;
		}
	}
	return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
}

char const* SessionView::getMacroKindString(SessionMacroKind kind) {
	const char* macroKind;
	// display new macro type on the screen
	switch (kind) {
		using deluge::l10n::String;
	case SessionMacroKind::CLIP_LAUNCH:
		macroKind = get(String::STRING_FOR_SONG_MACRO_KIND_CLIP);
		break;
	case SessionMacroKind::OUTPUT_CYCLE:
		macroKind = get(String::STRING_FOR_SONG_MACRO_KIND_OUTPUT);
		break;
	case SessionMacroKind::SECTION:
		macroKind = get(String::STRING_FOR_SONG_MACRO_KIND_SECTION);
		break;
	default:
		macroKind = get(String::STRING_FOR_SONG_MACRO_KIND_NONE);
		break;
	}
	return macroKind;
}

ActionResult SessionView::gridHandleScroll(int32_t offsetX, int32_t offsetY) {
	if (currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW && offsetY != 0) {
		auto track = gridTrackFromX(gridFirstPressedX, gridTrackCount());
		if (track != nullptr) {
			if (Buttons::isButtonPressed(hid::button::Y_ENC)) {
				int16_t newColour = static_cast<int16_t>(track->colour + offsetY);
				if (newColour == 0) {
					newColour = static_cast<int16_t>(newColour + offsetY);
				}
				track->setColour(newColour);
			}
			else {
				track->setColour(static_cast<int16_t>(track->colour + (colourStep * offsetY) + 192) % 192);
			}
			requestRendering(this);
		}

		return ActionResult::DEALT_WITH;
	}

	if (!learningFromMenu_) {
		const bool endingInteraction = currentUIMode != UI_MODE_NONE || gridFirstPadActive();
		gridResetPresses();
		// Ordinary scrolling only changes the pad viewport. Ending a nonexistent clip press
		// would unnecessarily reset the knob context and redraw the unchanged OLED.
		if (endingInteraction) {
			clipPressEnded();
		}
	}

	// Fix the range
	currentSong->persistentView.songGridScrollY =
	    std::clamp<int32_t>(currentSong->persistentView.songGridScrollY - offsetY, 0, kMaxNumSections - kGridHeight);
	currentSong->persistentView.songGridScrollX =
	    std::clamp<int32_t>(currentSong->persistentView.songGridScrollX + offsetX, 0,
	                        std::max<int32_t>(0, (gridTrackCount() - kDisplayWidth) + 1));

	// This is the right place to add new features like moving clips or tracks :)

	// use root UI in case this is called from performance view
	requestRendering(getRootUI(), 0xFFFFFFFF, 0xFFFFFFFF);
	view.flashPlayEnable();
	return ActionResult::DEALT_WITH;
}

void SessionView::gridTransitionToSessionView() {
	Sample* sample;

	if (getCurrentClip()->type == ClipType::AUDIO && getCurrentUI() != &automationView) {
		// If no sample, just skip directly there
		if (!getCurrentAudioClip()->sampleHolder.audioFile) {
			changeRootUI(&sessionView);
			memcpy(PadLEDs::imageStore, PadLEDs::image, sizeof(PadLEDs::image));
			finishedTransitioningHere();
			return;
		}
	}

	currentUIMode = UI_MODE_IMPLODE_ANIMATION;

	memcpy(PadLEDs::imageStore[1], PadLEDs::image, (kDisplayWidth + kSideBarWidth) * kDisplayHeight * sizeof(RGB));
	memcpy(PadLEDs::occupancyMaskStore[1], PadLEDs::occupancyMask, (kDisplayWidth + kSideBarWidth) * kDisplayHeight);
	// Grid collapse uses the same offscreen instrument rows whether the current editor is notes or automation.
	if (getCurrentClip()->type == ClipType::INSTRUMENT
	    && (getCurrentUI() == &instrumentClipView || getCurrentUI() == &automationView)) {
		instrumentClipView.fillOffScreenImageStores();
	}

	auto clipX = std::clamp<int32_t>(gridXFromTrack(gridTrackIndexFromTrack(getCurrentOutput(), gridTrackCount())), 0,
	                                 kDisplayWidth);
	auto clipY = std::clamp<int32_t>(gridYFromSection(getCurrentClip()->section()), 0, kDisplayHeight);

	if (getCurrentClip()->type == ClipType::AUDIO && getCurrentUI() != &automationView) {
		waveformRenderer.collapseAnimationToWhichRow = clipY;

		PadLEDs::setupAudioClipCollapseOrExplodeAnimation(getCurrentAudioClip());
	}
	else {
		PadLEDs::explodeAnimationYOriginBig = clipY << 16;
	}

	PadLEDs::explodeAnimationXStartBig = clipX << 16;
	PadLEDs::explodeAnimationXWidthBig = (1 << 16);

	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::explodeAnimationDirection = -1;

	// clear sidebar for instrumentClipView, automationClipView, and keyboardScreen
	if (getCurrentUI() != &audioClipView) {
		PadLEDs::clearSideBar();
	}

	PadLEDs::explodeAnimationTargetUI = this;
	uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, 35);

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
}

void SessionView::gridTransitionToViewForClip(Clip* clip) {
	currentUIMode = UI_MODE_EXPLODE_ANIMATION;

	auto clipX = std::clamp<int32_t>(gridXFromTrack(gridTrackIndexFromTrack(getCurrentOutput(), gridTrackCount())), 0,
	                                 kDisplayWidth);
	auto clipY = std::clamp<int32_t>(gridYFromSection(getCurrentClip()->section()), 0, kDisplayHeight);

	bool onKeyboardScreen = ((clip->type == ClipType::INSTRUMENT) && ((InstrumentClip*)clip)->onKeyboardScreen);

	// when transitioning back to clip, if keyboard view is enabled, it takes precedent
	// over automation and instrument clip views.
	if (clip->onAutomationClipView && !onKeyboardScreen) {
		PadLEDs::explodeAnimationYOriginBig = clipY << 16;

		// Transition pre-render can happen before AutomationView::opened(). Force clip context so we don't
		// accidentally render stale arranger automation state into the animation store.
		automationView.onArrangerView = false;
		automationView.navSysId = automationView.getNavSysId();
		automationView.setAutomationParamType();

		if (clip->type == ClipType::INSTRUMENT) {
			instrumentClipView.recalculateColours();
			// Automation grid explode still needs the instrument rows above and below the visible display.
			instrumentClipView.fillOffScreenImageStores();
		}
		else {
			PadLEDs::clearTransitionStoreOffScreenRows();
		}

		automationView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1], false);
	}
	else if (clip->type == ClipType::AUDIO) {
		// If no sample, just skip directly there
		if (!((AudioClip*)clip)->sampleHolder.audioFile) {
			currentUIMode = UI_MODE_NONE;
			changeRootUI(&audioClipView);
			return;
		}
		else {
			waveformRenderer.collapseAnimationToWhichRow = clipY;

			PadLEDs::setupAudioClipCollapseOrExplodeAnimation((AudioClip*)clip);
		}
	}
	else {
		PadLEDs::explodeAnimationYOriginBig = clipY << 16;

		// If going to KeyboardView...
		if (onKeyboardScreen) {
			keyboardTransitionPads(&PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1], false);
			memset(PadLEDs::occupancyMaskStore[0], 0, kDisplayWidth + kSideBarWidth);
			memset(PadLEDs::occupancyMaskStore[kDisplayHeight + 1], 0, kDisplayWidth + kSideBarWidth);
		}

		// Or if just regular old InstrumentClipView
		else {
			instrumentClipView.recalculateColours();
			instrumentClipView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1],
			                                  false);
			instrumentClipView.fillOffScreenImageStores();
		}
	}

	int32_t start = instrumentClipView.getPosFromSquare(0);
	int32_t end = instrumentClipView.getPosFromSquare(kDisplayWidth);

	PadLEDs::explodeAnimationXStartBig = clipX << 16;
	PadLEDs::explodeAnimationXWidthBig = 1 << 16;

	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::explodeAnimationDirection = 1;

	if (clip->type == ClipType::AUDIO) {
		PadLEDs::renderAudioClipExplodeAnimation(0);
	}
	else {
		PadLEDs::renderExplodeAnimation(0);
	}

	PadLEDs::sendOutSidebarColours(); // They'll have been cleared by the first explode render

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_CLIP_VIEW);
}

const size_t SessionView::gridTrackCount() const {
	size_t count = 0;
	Output* currentTrack = currentSong->live.media.first_output;
	while (currentTrack != nullptr) {
		if (currentTrack->getActiveClip() != nullptr) {
			++count;
		}
		currentTrack = currentTrack->next;
	}

	return count;
}

uint32_t SessionView::gridClipCountForTrack(Output* track) {
	uint32_t count = 0;
	for (int32_t idxClip = 0; idxClip < std::ssize(currentSong->live.clips.session_clips); ++idxClip) {
		Clip* clip = currentSong->live.clips.session_clips[idxClip];
		if (clip->output == track) {
			++count;
		}
	}

	return count;
}

uint32_t SessionView::gridTrackIndexFromTrack(Output* track, uint32_t maxTrack) {
	if (maxTrack <= 0) {
		return -1;
	}

	uint32_t reverseOutputIndex = 0;
	for (Output* ptrOutput = currentSong->live.media.first_output; ptrOutput; ptrOutput = ptrOutput->next) {
		if (ptrOutput == track) {
			return ((maxTrack - 1) - reverseOutputIndex);
		}
		if (ptrOutput->getActiveClip() != nullptr) {
			++reverseOutputIndex;
		}
	}
	return -1;
}

Output* SessionView::gridTrackFromIndex(uint32_t trackIndex, uint32_t maxTrack) {
	uint32_t count = 0;
	Output* currentTrack = currentSong->live.media.first_output;
	while (currentTrack != nullptr) {
		if (currentTrack->getActiveClip() != nullptr) {
			if (((maxTrack - 1) - count) == trackIndex) {
				return currentTrack;
			}

			++count;
		}
		currentTrack = currentTrack->next;
	}

	return nullptr;
}

int32_t SessionView::gridYFromSection(uint32_t section) {
	int32_t result = (kGridHeight - 1) - section + currentSong->persistentView.songGridScrollY;
	if (result >= kGridHeight) {
		return -1;
	}

	return result;
}

int32_t SessionView::gridSectionFromY(uint32_t y) {
	int32_t result = ((kGridHeight - 1) - y) + currentSong->persistentView.songGridScrollY;
	if (result >= kMaxNumSections) {
		return -1;
	}

	return result;
}

int32_t SessionView::gridXFromTrack(uint32_t trackIndex) {
	int32_t result = trackIndex - currentSong->persistentView.songGridScrollX;
	if (result >= kDisplayWidth) {
		return -1;
	}

	return result;
}

int32_t SessionView::gridTrackIndexFromX(uint32_t x, uint32_t maxTrack) {
	if (maxTrack <= 0) {
		return 0;
	}
	int32_t result = x + currentSong->persistentView.songGridScrollX;
	if (result >= maxTrack) {
		return -1;
	}

	return result;
}

Output* SessionView::gridTrackFromX(uint32_t x, uint32_t maxTrack) {
	auto trackIndex = gridTrackIndexFromX(x, maxTrack);

	if (trackIndex < 0) {
		return nullptr;
	}

	return gridTrackFromIndex(trackIndex, maxTrack);
}

Clip* SessionView::gridClipFromCoords(uint32_t x, uint32_t y) {
	auto maxTrack = gridTrackCount();
	Output* track = gridTrackFromX(x, maxTrack);

	if (track == nullptr) {
		return nullptr;
	}

	auto section = gridSectionFromY(y);
	if (section == -1) {
		return nullptr;
	}

	for (int32_t idxClip = 0; idxClip < std::ssize(currentSong->live.clips.session_clips); ++idxClip) {
		Clip* clip = currentSong->live.clips.session_clips[idxClip];
		if (clip->output == track && clip->section() == section) {
			return clip;
		}
	}

	return nullptr;
}

int32_t SessionView::gridClipIndexFromCoords(uint32_t x, uint32_t y) {
	auto maxTrack = gridTrackCount();
	Output* track = gridTrackFromX(x, maxTrack);

	if (track == nullptr) {
		return -1;
	}

	auto section = gridSectionFromY(y);
	if (section == -1) {
		return -1;
	}

	for (int32_t idxClip = 0; idxClip < std::ssize(currentSong->live.clips.session_clips); ++idxClip) {
		Clip* clip = currentSong->live.clips.session_clips[idxClip];
		if (clip->output == track && clip->section() == section) {
			return idxClip;
		}
	}

	return -1;
}

Output* SessionView::getOutputFromPad(int32_t x, int32_t y) {
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		return gridTrackFromX(x, gridTrackCount());
	}

	// row layout
	Clip* clip = getClipOnScreen(y);
	// ensure there's actually a clip on this row
	return clip ? clip->output : nullptr;
}

Cartesian SessionView::gridXYFromClip(Clip& clip) {
	Output& track = *clip.output;
	size_t maxTrack = gridTrackCount();
	int32_t trackIndex = gridTrackIndexFromTrack(&track, maxTrack);
	return {gridXFromTrack(trackIndex), gridYFromSection(clip.section())};
}

// stop pulsing selected clip
// called when exiting session view
void SessionView::gridStopSelectedClipPulsing() {
	uiTimerManager.unsetTimer(TimerName::SELECTED_CLIP_PULSE);
	gridSelectedClipPulsing = false;
	selectedClipForPulsing = nullptr;
	gridResetSelectedClipPulseProgress();
}

// reset blend position for pulse
void SessionView::gridResetSelectedClipPulseProgress() {
	progress = kMinProgress;
	blendDirection = 1;
	gridSelectedClipRenderedColour = RGB::monochrome(0);
}

// render pulse for selected clip
void SessionView::gridSelectClipForPulsing(Clip& clip) {
	// save the selected clip so that we don't override the pulsed colour when re-rendering grid
	gridResetSelectedClipPulseProgress();
	selectedClipForPulsing = &clip;
}

// check if we should stop pulsing
bool SessionView::gridCheckForPulseStop() {
	// stop pulsing if...
	return (getCurrentUI() != this) // we're in another view
	       || (currentSong->persistentView.sessionLayout
	           == SessionLayoutType::SessionLayoutTypeRows) // we're in row view
	       || (currentUIMode == UI_MODE_EXPLODE_ANIMATION); // we're transiting from session view to another view
}

static const uint32_t pulseUIModes[] = {UI_MODE_CLIP_PRESSED_IN_SONG_VIEW, UI_MODE_CREATING_CLIP, 0};

void SessionView::gridPulseSelectedClip() {
	auto setupTimer = util::finally([] {
		// set pulse timer so that uiTimerManager comes back here to continue the pulsing
		uiTimerManager.setTimer(TimerName::SELECTED_CLIP_PULSE, kPulseRate);
	});

	if (!gridSelectedClipPulsing) {
		selectedClipForPulsing = nullptr;
		gridResetSelectedClipPulseProgress();
		gridSelectedClipPulsing = true;
		return;
	}

	// check if we should stop pulsing
	if (gridCheckForPulseStop()) {
		gridStopSelectedClipPulsing();
		setupTimer.disable();
		return;
	}

	// is UI mode valid for pulsing?
	if (!isUIModeWithinRange(pulseUIModes)) {
		return;
	}

	// Try getting the current clip. If there isn't one, exit
	Clip* clip = getCurrentClip();
	if (clip == nullptr || clip->output == nullptr) {
		return;
	}

	Output& output = *clip->output;

	// if you're holding record or the clip is armed and flashing
	// or if the track color has not been set yet, then exit
	if (!output.colour || viewingRecordArmingActive || (view.clipArmFlashOn && clip->armState != ArmState::OFF)) {
		return;
	}

	// get the X, Y coordinates of the current clip
	Cartesian pad = gridXYFromClip(*clip);
	// Either coordinate can be negative when the clip is offscreen. Both must be valid
	// before PadLEDs::set indexes the image, otherwise pulsing writes outside the pad buffer.
	if (pad.x < 0 || pad.y < 0) {
		return;
	}

	// save the selected clip so that we don't override the pulsed colour when re-rendering grid
	selectedClipForPulsing = clip;

	// get the clip's colour, which can be different from the track colour
	RGB clipColour = gridRenderClipColor(selectedClipForPulsing, pad.x, pad.y, false);

	// get the track colour so we can compare the clip colour to it
	// to see if clip colour is dimmer or not
	RGB trackColour = RGB::fromHue(output.colour);

	// get the blur color that we will be pulsing towards (from the clip colour)
	RGB blurColour = trackColour.forBlur();

	// if colours are equal, then clip pad is not dim
	int32_t maxProgressForBlur = (clipColour == trackColour) ? kMaxProgressFull : kMaxProgressDim;
	int32_t blendOffsetForBlur = (clipColour == trackColour) ? kBlendOffsetFull : kBlendOffsetDim;

	// adjust blend offset for direction (are we pulsing towards blur or clip colour)
	blendOffsetForBlur = blendDirection ? blendOffsetForBlur : -blendOffsetForBlur;

	// dim the clip colour we're pulsing from to increase the pulse range
	// red needs a greater brightness range than other colours
	int32_t brightnessAdjustment = trackColour == colours::red ? 4 : 3;
	clipColour = clipColour.adjust(255, brightnessAdjustment);

	// calculate progress (position in pulse slider)
	// ensuring that we do not go outside min/max of the blend range
	progress = std::clamp(progress + blendOffsetForBlur, kMinProgress, maxProgressForBlur);

	// save the colour to be rendered as this will be used if grid view needs to refresh
	gridSelectedClipRenderedColour = RGB::blend(clipColour, blurColour, 65536 - progress);

	// we pulse back and forth between min and max of pulse range
	// so if we reach either end of the range, we need to reverse the direction
	// we do that by multiplying the blendOffset by a negative blend direction
	if (progress == maxProgressForBlur || progress == kMinProgress) {
		blendDirection = !blendDirection;
	}

	// update grid image with new colour for the pulsed clip pad
	PadLEDs::set(pad, gridSelectedClipRenderedColour);

	// action the colour change / render the pulse on the grid; only this pad has changed, so only its columns go
	// (main #5385)
	PadLEDs::sendOutMainPadColoursForColumn(pad.x);
}
