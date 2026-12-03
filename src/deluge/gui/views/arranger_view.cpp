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

#include "gui/views/arranger_view.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/colour/colour.h"
#include "gui/colour/pad_colour.h"
#include "gui/context_menu/audio_input_selector.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/load/preset_acquirer.h"
#include "gui/ui/load_browsers.h"
#include "gui/ui/rename/rename_output_ui.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "gui/views/view.h"
#include "gui/waveform/waveform_renderer.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/encoders.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "io/debug/log.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/midi_engine.h"
#include "libdeluge/system.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/consequence/consequence_arranger_params_time_inserted.h"
#include "model/drum/drum.h"
#include "model/edits/audio_input_for.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/sample/sample.h"
#include "model/sample/waveform_scan.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "model/topology/instance_list.h"
#include "model/topology/render_instances.h"
#include "model/topology/track_table.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/move_section.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/stem_export/stem_export.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/storage_manager.h"
#include "util/c_string.h"
#include "util/functions.h"
#include "util/menu_entry.h"
#include "util/string.h"
#include "util/try.h"
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <new>

extern "C" {}

using namespace deluge;
using namespace gui;

PLACE_SDRAM_BSS ArrangerView arrangerView{};

namespace {

/// @return The track @p output plays.
[[nodiscard]] deluge::project::TrackId track_of(const Output& output) {
	return deluge::project::TrackId{output.id().value_or(0)};
}

/// @return @p clip's id, or nullopt for none.
[[nodiscard]] std::optional<deluge::project::ClipId> clip_id_of(const Clip* clip) {
	return clip != nullptr ? std::optional{deluge::project::ClipId{clip->id()}} : std::nullopt;
}

/// The undo step a gesture that records one instance Edit opens or joins, after the take's values are committed.
constexpr deluge::edits::StepOpening kInstanceStep{.type = ActionType::CLIP_INSTANCE_EDIT,
                                                   .addition = ActionAddition::ALLOWED};

using deluge::model::InstanceList;
using deluge::model::InstanceView;

/// @return @p output's arrangement instances, as the arranger reads them.
[[nodiscard]] InstanceList instances_on(const Output& output) {
	return deluge::model::instances_of(*currentSong, output);
}

/// @return The instance @p id of @p output, read now (after an Edit, read again: the view is the one before it).
[[nodiscard]] std::optional<InstanceView> instance_on(const Output& output, deluge::project::InstanceId id) {
	return deluge::model::instance_view(*currentSong, output, id);
}

/// @return The instance at @p index of @p output's instances, or nullopt when out of range.
[[nodiscard]] std::optional<InstanceView> instance_at(const Output& output, int32_t index) {
	const InstanceList instances = instances_on(output);
	return index >= 0 && index < instances.size() ? std::optional{instances[index]} : std::nullopt;
}

/// @return Whether an instance on @p output other than @p except plays @p clip.
[[nodiscard]] bool other_instances_of(const Output& output, const Clip& clip, deluge::project::InstanceId except) {
	for (const InstanceView other : instances_on(output)) {
		if (other.clip == &clip && other.id != except) {
			return true;
		}
	}
	return false;
}

/// @return The colour the arranger draws @p instance in: its clip's section's, or grey for a white instance.
[[nodiscard]] RGB instance_colour(const InstanceView& instance) {
	if (instance.clip == nullptr || instance.clip->isArrangementOnlyClip()) {
		return RGB::monochrome(128);
	}
	return defaultClipSectionColours[instance.clip->section()];
}

/// Point the gold knobs at a held row's output: its active clip, or, with none, its backed-up params.
void pointKnobsAtRow(Output& output) {
	if (output.getActiveClip()) {
		view.setActiveModControllableTimelineCounter(output.getActiveClip());
	}
	else {
		view.setActiveModControllableWithoutTimelineCounter(deluge::model::owner_of(output),
		                                                    output.getParamManager(currentSong));
	}
}

} // namespace

ArrangerView::ArrangerView() {
	doingAutoScrollNow = false;
	lastInteractedOutputIndex = 0;
	lastInteractedPos = -1;
	lastInteractedSection = 0;

	lastInteractedArrangementPos = -1;
}

void ArrangerView::renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
	if (stemExport.processStarted) {
		if (stemExport.exportMixdown) {
			stemExport.displayStemExportProgress(StemExportType::MIXDOWN);
		}
		else {
			stemExport.displayStemExportProgress(StemExportType::TRACK);
		}
	}
	else if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) {
		Output* output = outputsOnScreen[yPressedEffective];
		view.displayOutputName(output);
	}
	else {
		sessionDrawRestingScreen(canvas);
	}
}

void ArrangerView::moveClipToSession() {
	Output* output = outputsOnScreen[yPressedEffective];
	const std::optional<InstanceView> clipInstance = pressed_instance();
	if (!clipInstance) {
		return;
	}
	Clip* clip = clipInstance->clip;

	// Empty instance - can't do
	if (!clip) {
		display->displayPopup(
		    deluge::l10n::get(deluge::l10n::String::STRING_FOR_EMPTY_CLIP_INSTANCES_CANT_BE_MOVED_TO_THE_SESSION));
	}

	else {
		// Clip already exists in session - just go to it
		if (!clip->isArrangementOnlyClip()) {
			int32_t index = currentSong->live.clips.session_clips.getIndexForClip(clip);
			currentSong->persistentView.songViewYScroll = index - yPressedEffective;
		}

		// Or, arrangement-only Clip needs moving to session
		else {
			int32_t intendedIndex = currentSong->persistentView.songViewYScroll + yPressedEffective;

			if (intendedIndex < 0) {
				currentSong->persistentView.songViewYScroll -= intendedIndex;
				intendedIndex = 0;
			}

			else if (intendedIndex > std::ssize(currentSong->live.clips.session_clips)) {
				currentSong->persistentView.songViewYScroll -=
				    intendedIndex - std::ssize(currentSong->live.clips.session_clips);
				intendedIndex = std::ssize(currentSong->live.clips.session_clips);
			}

			deluge::edits::Context ctx{*currentSong, currentSong->project};
			const auto section = static_cast<uint8_t>(currentSong->getLowestSectionWithNoSessionClipForOutput(output));
			deluge::edits::ClipToSession move{deluge::project::ClipId{clip->id()}, intendedIndex, section};
			const Error error = deluge::edits::apply(ctx, move,
			                                         deluge::edits::StepOpening{.type = ActionType::CLIP_EDIT,
			                                                                    .addition = ActionAddition::NOT_ALLOWED,
			                                                                    .break_history_without_step = true});
			if (error != Error::NONE) {
				display->displayError(error);
				return;
			}
		}

		goToSongView();

		// The rows hold the clip under the pad still pressed, its release doing nothing; the grid holds none.
		currentUIMode = UI_MODE_NONE;
		if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeRows) {
			sessionHoldClipFromArranger(clip, static_cast<uint8_t>(xPressed), static_cast<uint8_t>(yPressedActual),
			                            yPressedEffective);
		}
		view.setActiveModControllableTimelineCounter(clip);
	}
}

void ArrangerView::goToSongView() {
	currentSong->persistentView.xScroll[NAVIGATION_CLIP] = currentSong->persistentView.xScrollForReturnToSongView;
	currentSong->persistentView.xZoom[NAVIGATION_CLIP] = currentSong->persistentView.xZoomForReturnToSongView;
	changeRootUI(&sessionView);
}

ActionResult ArrangerView::buttonAction(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;

	// when stem export process has started,
	// do not action anybutton presses except BACK to cancel the process
	if (b != BACK && stemExport.processStarted) {
		return ActionResult::DEALT_WITH;
	}

	OutputType newOutputType;

	// Song button
	if (b == SESSION_VIEW) {
		if (on) {
			if (currentUIMode == UI_MODE_NONE) {
				goToSongView();
			}
			else if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW) {
				moveClipToSession();
			}
		}
	}

	// Clip button
	else if (b == CLIP_VIEW) {
		if (on) {
			if (currentUIMode == UI_MODE_NONE) {
				automationView.onArrangerView = true;
				changeRootUI(&automationView);
			}
		}
	}

	// Affect-entire button
	else if (b == AFFECT_ENTIRE) {
		if (on && currentUIMode == UI_MODE_NONE) {
			currentSong->persistentView.affectEntire = !currentSong->persistentView.affectEntire;
			// setLedStates();
			view.setActiveModControllableTimelineCounter(currentSong);
		}
	}

	// Cross-screen button
	else if (b == CROSS_SCREEN_EDIT) {
		if (!on && currentUIMode == UI_MODE_NONE) {
			// if another button wasn't pressed while cross screen was held
			if (Buttons::considerCrossScreenReleaseForCrossScreenMode) {
				currentSong->persistentView.arrangerAutoScrollModeActive =
				    !currentSong->persistentView.arrangerAutoScrollModeActive;
				indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT,
				                            currentSong->persistentView.arrangerAutoScrollModeActive);

				if (currentSong->persistentView.arrangerAutoScrollModeActive) {
					reassessWhetherDoingAutoScroll();
				}
				else {
					doingAutoScrollNow = false;
				}
			}
		}
	}

	// Record button - adds to what MatrixDriver does with it
	else if (b == RECORD) {
		if (on) {
			// trigger stem export when pressing record while holding save
			if (isUIModeActive(UI_MODE_HOLDING_SAVE_BUTTON)) {
				if (playbackHandler.isEitherClockActive() || playbackHandler.recording != RecordingMode::OFF) {
					display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_EXPORT_STEMS));
				}
				else {
					if (stemExport.exportMixdown) {
						stemExport.startStemExportProcess(StemExportType::MIXDOWN);
					}
					else {
						stemExport.startStemExportProcess(StemExportType::TRACK);
					}
					return ActionResult::DEALT_WITH;
				}
			}

			else {
				uiTimerManager.setTimer(TimerName::UI_SPECIFIC, 500);
				blinkOn = true;
			}
		}
		else {
			if (currentUIMode == UI_MODE_VIEWING_RECORD_ARMING) {
				currentUIMode = UI_MODE_NONE;
				PadLEDs::reassessGreyout(false);
				uiNeedsRendering(this, 0, 0xFFFFFFFF);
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

	// Save/delete button with row held
	else if (b == SAVE
	         && (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION
	             || currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW)) {
		if (on) {
			deleteOutput();
		}
	}

	// Select encoder button
	else if (b == SELECT_ENC && !Buttons::isShiftButtonPressed()) {
		if (on && currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) {
			changeOutputToAudio();
		}
		// open Song FX menu
		else if (on && currentUIMode == UI_MODE_NONE) {
			// Site 3 of `gui/ui/menu_entry.cpp`'s table.
			// No shift (`:324`) and the arranger is the root: the same
			// `soundEditorRootMenuSongView` site 2 opens (`gui/ui/sound_editor.cpp:1802-1805`),
			// but `sessionViewRoot` is false -- `getRootUI()` is the arranger, not the session
			// view, and two items in that root read exactly that difference.
			(void)deluge::gui::ui::openMenu(/*clip=*/nullptr, /*sourceIndex=*/0,
			                                /*performanceView=*/false,
			                                /*sessionOrArrangerRoot=*/true,
			                                /*sessionViewRoot=*/false, /*kitGlobalFx=*/false);
		}
	}

	// Which-instrument-type buttons
	else if (b == SYNTH) {
		newOutputType = OutputType::SYNTH;

doChangeOutputType:
		if (on && currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION && !Buttons::isShiftButtonPressed()) {

			Output* output = outputsOnScreen[yPressedEffective];

			// Don't allow converting audio output to instrument
			if (output->type == OutputType::AUDIO) {
				display->displayPopup(l10n::get(l10n::String::STRING_FOR_CANT_CONVERT_TYPE));
			}

			// Instruments - just change type
			else {
				// don't allow clip type change if any clip instances belong to this
				// output are not empty
				// only impose this restriction if switching to/from kit clip
				if (((output->type == OutputType::KIT) || (newOutputType == OutputType::KIT)) && !output->isEmpty()) {
					return ActionResult::DEALT_WITH;
				}

				// If load button held, open the preset load browser
				if (Buttons::isButtonPressed(deluge::hid::button::LOAD)) {

					// Can't do that for MIDI or CV tracks though
					if (newOutputType == OutputType::MIDI_OUT || newOutputType == OutputType::CV) {
						goto doActualSimpleChange;
					}

					if (!output) {
						return ActionResult::DEALT_WITH;
					}

					actionLogger.deleteAllLogs();

					currentUIMode = UI_MODE_NONE;
					endAudition(output);

					(void)deluge::gui::ui::openPresetLoadBrowser(newOutputType, *static_cast<Instrument*>(output),
					                                             nullptr);
				}

				// Otherwise, just change the instrument type
				else {
doActualSimpleChange:
					changeOutputType(newOutputType);
				}
			}
		}
	}

	else if (b == KIT) {
		newOutputType = OutputType::KIT;
		goto doChangeOutputType;
	}

	else if (b == MIDI) {
		newOutputType = OutputType::MIDI_OUT;
		goto doChangeOutputType;
	}

	else if (b == CV) {
		newOutputType = OutputType::CV;
		goto doChangeOutputType;
	}

	// Back button with <> button held
	else if (b == BACK && currentUIMode == UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON) {
		if (on) {
			clearArrangement();
		}
	}

	else if (b == KEYBOARD) {
		if (on && currentUIMode == UI_MODE_NONE) {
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
		return TimelineView::buttonAction(b, on);
	}

	return ActionResult::DEALT_WITH;
}

void ArrangerView::deleteOutput() {

	Output* output = outputsOnScreen[yPressedEffective];
	if (!output) {
		return;
	}

	char const* errorMessage;

	if (currentSong->getNumOutputs() <= 1) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_DELETE_FINAL_CLIP));
		return;
	}

	for (const InstanceView instance : instances_on(*output)) {
		if (instance.clip) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_DELETE_ALL_TRACKS_CLIPS_FIRST));
			return;
		}
	}

	if (currentSong->getSessionClipWithOutput(output)) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_TRACK_STILL_HAS_CLIPS_IN_SESSION));
		return;
	}

	// Undo records can still point at this Output (the deletion of a clip instance, or of an arrangement-only clip,
	// that was on it), so they can't outlive it. As with the other track deletions, this isn't undoable.
	actionLogger.deleteAllLogs();

	{
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::writes::clear(ctx, *output); // Because none of these have Clips, this is ok
	}
	output->cutAllSound();
	currentSong->deleteOrHibernateOutput(output);

	auditionEnded();

	repopulateOutputsOnScreen(true);
}

void ArrangerView::clearArrangement() {

	display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_ARRANGEMENT_CLEARED));

	if (arrangement.hasPlaybackActive()) {
		playbackHandler.endPlayback();
	}

	Action* action = actionLogger.getNewAction(ActionType::ARRANGEMENT_CLEAR, ActionAddition::NOT_ALLOWED);

	// if this setting is on, clearing of automation is restricted to automation view
	if (!FlashStorage::automationClear) {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* modelStack =
		    currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
		currentSong->paramManager.deleteAllAutomation(action, modelStack);
	}

	// One structural operation: the render's lanes and topology are published once, after the whole clear
	deluge::modulation::LaneOperation operation;

	// We go through deleting the instances one by one. This is actually quite inefficient, but complicated to
	// improve on because the deletion of the Clips themselves, where there are arrangement-only ones, causes the
	// calling of output->pickAnActiveClipIfPossible. So we have to ensure that extra instances don't exist at any
	// instant in time, or else it'll look at those to pick the new activeClip, which might not exist anymore.
	for (Output* output = currentSong->live.media.first_output; output; output = output->next) {
		for (int32_t i = instances_on(*output).size() - 1; i >= 0; i--) {
			deleteClipInstance(output, instances_on(*output)[i].id, action, false);
		}
	}

	uiNeedsRendering(this, 0xFFFFFFFF, 0);
}

bool ArrangerView::opened() {
	automationView.onArrangerView = false;

	mustRedrawTickSquares = true;

	focusRegained();

	bool renderingToStore = (currentUIMode == UI_MODE_ANIMATION_FADE);
	if (renderingToStore) {
		renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[kDisplayHeight], &PadLEDs::occupancyMaskStore[kDisplayHeight]);
		renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[kDisplayHeight], &PadLEDs::occupancyMaskStore[kDisplayHeight]);
	}
	else {
		uiNeedsRendering(this);
	}

	return true;
}

void ArrangerView::setLedStates() {

	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);
	indicator_leds::setLedState(IndicatorLED::CV, false);

	indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT,
	                            currentSong->persistentView.arrangerAutoScrollModeActive);

#ifdef currentClipStatusButtonX
	view.switchOffCurrentClipPad();
#endif
}

void ArrangerView::focusRegained() {
	view.focusRegained();

	repopulateOutputsOnScreen(false);

	renderDisplay();
	if (currentUIMode != UI_MODE_HOLDING_ARRANGEMENT_ROW) {
		view.setActiveModControllableTimelineCounter(currentSong);
	}

	indicator_leds::setLedState(IndicatorLED::BACK, false);

	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);
	setLedStates();

	indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);

	currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;

	if (!doingAutoScrollNow) {
		reassessWhetherDoingAutoScroll(); // Can start, but can't stop
	}
}

void ArrangerView::repopulateOutputsOnScreen(bool doRender) {
	// First, clear out the Outputs onscreen
	memset(outputsOnScreen, 0, sizeof(outputsOnScreen));

	Output* output = currentSong->live.media.first_output;
	int32_t row = 0 - currentSong->persistentView.arrangementYScroll;
	while (output) {
		if (row >= kDisplayHeight) {
			break;
		}
		if (row >= 0) {
			outputsOnScreen[row] = output;
		}
		row++;
		output = output->next;
	}

	mustRedrawTickSquares = true;

	if (doRender) {
		// use root UI in case this is called from performance view
		requestRendering(getRootUI());
	}
}

bool ArrangerView::renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                 uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (!image) {
		return true;
	}

	if (view.potentiallyRenderVUMeter(image)) {
		return true;
	}

	for (int32_t i = 0; i < kDisplayHeight; i++) {
		if (whichRows & (1 << i)) {
			drawMuteSquare(i, image[i]);
			drawAuditionSquare(i, image[i]);
		}
	}
	return true;
}

void ArrangerView::drawMuteSquare(int32_t yDisplay, RGB thisImage[]) {
	RGB& thisColour = thisImage[kDisplayWidth];

	// If no Instrument, black
	if (!outputsOnScreen[yDisplay]) {
		thisColour = colours::black;
	}

	else if (currentUIMode == UI_MODE_VIEWING_RECORD_ARMING && outputsOnScreen[yDisplay]->armedForRecording) {
		if (blinkOn) {
			if (outputsOnScreen[yDisplay]->wantsToBeginArrangementRecording()) {
				thisColour = {255, 1, 0};
			}
			else {
				thisColour = {60, 25, 15};
			}
		}
		else {
			thisColour = colours::black;
		}
	}

	// Soloing - blue
	else if (outputsOnScreen[yDisplay]->soloingInArrangementMode) {
		thisColour = deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_SOLOED);
	}

	// Or if not soloing...
	else {

		// Muted - yellow
		if (outputsOnScreen[yDisplay]->mutedInArrangementMode) {
			thisColour = deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_MUTED);
		}

		// Otherwise, green
		else {
			thisColour = deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_ACTIVE);
		}

		if (currentSong->getAnyOutputsSoloingInArrangement()) {
			thisColour = thisColour.dull();
		}
	}
}

void ArrangerView::drawAuditionSquare(int32_t yDisplay, RGB thisImage[]) {
	RGB& thisColour = thisImage[kDisplayWidth + 1];

	if (view.midiLearnFlashOn) {
		Output* output = outputsOnScreen[yDisplay];

		if (!output || output->type == OutputType::AUDIO) {
			goto drawNormally;
		}

		Instrument* melodicInstrument = (Instrument*)output;

		// If MIDI command already assigned...
		if (melodicInstrument->midiInput.containsSomething()) {
			thisColour = colours::midi_command;
		}

		// Or if not assigned but we're holding it down...
		else if (view.thingPressedForMidiLearn == MidiLearn::INSTRUMENT_INPUT
		         && view.learnedThing == &melodicInstrument->midiInput) {
			thisColour = colours::red.dim();
		}
		else {
			goto drawNormally;
		}
	}

	else {
drawNormally:
		if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION && yDisplay == yPressedEffective) {
			thisColour = colours::red;
		}
		else {
			thisColour = colours::black;
		}
	}
}

Drum* ArrangerView::getDrumForAudition(Kit* kit) {
	auto* clip = static_cast<InstrumentClip*>(kit->getActiveClip());
	if (clip == nullptr) {
		Drum* drum = kit->getDrumFromName("SNAR");
		if (!drum) {
			drum = kit->selected_drum();
			if (!drum) {
				drum = kit->drum_at(0);
			}
		}
		return drum;
	}
	// The clip's row for a sound drum named SNAR with its params, else the selected drum's row, else the clip's first
	// row: that row's drum, none for a row with no drum.
	for (NoteRow& row : clip->noteRows) {
		if (row.drum != nullptr && row.drum->type == DrumType::SOUND
		    && row.paramManager.containsAnyMainParamCollections()
		    && deluge::string::caselessEquals(static_cast<SoundDrum*>(row.drum)->name(), "SNAR")) {
			return row.drum;
		}
	}
	if (kit->selected_drum() != nullptr && clip->getNoteRowForDrum(kit->selected_drum()) != nullptr) {
		return kit->selected_drum();
	}
	return clip->noteRows.empty() ? nullptr : clip->noteRows[0].drum;
}

void ArrangerView::beginAudition(Output* output) {

	if (output->type == OutputType::AUDIO) {
		return;
	}

	Instrument* instrument = (Instrument*)output;

	if (!playbackHandler.playbackState && !Buttons::isShiftButtonPressed()) {

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

		if (instrument->type == OutputType::KIT) {

			Kit* kit = (Kit*)instrument;
			Drum* drum = getDrumForAudition(kit);
			if (drum != nullptr && drum->lane()) {
				kit->audition_on(*currentSong, static_cast<InstrumentClip*>(kit->getActiveClip()), *drum->lane(),
				                 kit->defaultVelocity, zeroMPEValues);
			}
		}
		else {
			int32_t note = (currentSong->project.scale.key.rootNote + 120) % 12;
			note += 60;
			((MelodicInstrument*)instrument)
			    ->beginAuditioningForNote(modelStack, note, instrument->defaultVelocity, zeroMPEValues);
		}
	}
}

void ArrangerView::endAudition(Output* output, bool evenIfPlaying) {

	if (output->type == OutputType::AUDIO) {
		return;
	}

	Instrument* instrument = (Instrument*)output;

	if (!playbackHandler.playbackState || evenIfPlaying) {

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

		if (instrument->type == OutputType::KIT) {

			Kit* kit = (Kit*)instrument;
			Drum* drum = getDrumForAudition(kit);
			if (drum != nullptr && drum->lane()) {
				kit->audition_off(*currentSong, static_cast<InstrumentClip*>(kit->getActiveClip()), *drum->lane());
			}
		}
		else {
			int32_t note = (currentSong->project.scale.key.rootNote + 120) % 12;
			note += 60;
			((MelodicInstrument*)instrument)->endAuditioningForNote(modelStack, note);
		}
	}
}

// Loads from file, etc - doesn't truly "create"
Instrument* ArrangerView::createNewInstrument(bool* instrumentAlreadyInSong,
                                              const deluge::storage::AcquireResult& acquired) {
	if (acquired.error != Error::NONE) {
		display->displayError(acquired.error);
		return nullptr;
	}

	Instrument* newInstrument = acquired.instrument;
	*instrumentAlreadyInSong = acquired.alreadyInSong;

	if (acquired.wasHibernating) {
		currentSong->removeInstrumentFromHibernationList(newInstrument);
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	newInstrument->setupWithoutActiveClip(modelStack);

	return newInstrument;
}

// See the header doc. The acquisition reads the card, so InstrumentLoad runs it and hands its result
// to completeNewInstrument(). Snapshot yPressedEffective here -- the completion must not read it back.
void ArrangerView::beginNewInstrumentAcquisition(int32_t yPressed, UI* ui) {

	int32_t minY = -currentSong->persistentView.arrangementYScroll - 1;
	int32_t maxY = -currentSong->persistentView.arrangementYScroll + currentSong->getNumOutputs();

	yPressedEffective = std::max((int32_t)yPressed, minY);
	yPressedEffective = std::min((int32_t)yPressedEffective, maxY);

	deluge::storage::PresetRequest request{
	    .consumer = deluge::storage::PresetConsumer::ArrangerNewInstrument,
	    .outputType = OutputType::SYNTH,
	    .availability = Availability::INSTRUMENT_UNUSED,
	    .yPressed = yPressedEffective,
	    .yPressedRaw = yPressed,
	    .renderUi = (ui != nullptr) ? ui : this,
	};
	// Nothing here can act on a dropped gesture: the press is over either way, and the row simply
	// stays empty, which is what it already showed. See PresetAcquirer::dispatch()'s doc.
	(void)deluge::gui::presetAcquirer.dispatch(request);
}

// The new-instrument pad gesture's follow-up, run by InstrumentLoad on the interaction tier once the
// acquisition has landed. createNewInstrument() only takes what the acquisition found; it reads no card.
void ArrangerView::completeNewInstrument(int32_t yPressed, int32_t yPressedRaw, UI* ui,
                                         const deluge::storage::AcquireResult& acquired) {
	if (ui == nullptr) {
		ui = this;
	}
	bool instrumentAlreadyInSong; // Will always end up false

	Output* output = createNewInstrument(&instrumentAlreadyInSong, acquired);
	if (!output) {
		return;
	}

	if (!instrumentAlreadyInSong) {
		currentSong->addOutput(output, (yPressed == -currentSong->persistentView.arrangementYScroll - 1));
	}

	outputsOnScreen[yPressed] = output;

	// Everything from here down is the rest of the pad press (auditionPadAction()'s shared tail),
	// which the handler cannot run itself: it returns the moment it dispatches, and on the Embassy
	// backing the row is still empty at that point.
	//
	// Starting a note needs a stronger guard than its two sibling completions use. Those dispatch
	// FROM UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION, so a release in between runs
	// exitSubModeWithoutAction() and clears the mode, and testing currentUIMode sees it. This gesture
	// never entered that mode -- there was no Output to audition yet -- so a release leaves no trace
	// at all: exitSubModeWithoutAction() finds nothing to exit and returns silently. The pad itself is
	// the only witness, and an unguarded deferred beginAudition() here is a note nothing will ever end.
	// currentUIMode is still checked as well, so a gesture that took the UI somewhere else meanwhile
	// does not get an audition dropped underneath it.
	const bool stillHeld = currentUIMode == UI_MODE_NONE && matrixDriver.isPadPressed(kDisplayWidth + 1, yPressedRaw);
	if (!stillHeld) {
		// The row was still populated, so it still has to be repainted -- just without the audition.
		uiNeedsRendering(ui, 0, 1 << yPressed);
		return;
	}

	// Re-asserted, not assumed: the guard above established that this gesture is the live one, and a
	// superseded earlier gesture may have left these pointing at its own row.
	yPressedEffective = yPressed;
	yPressedActual = yPressedRaw;

	currentUIMode = UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION;

	view.displayOutputName(output);

	beginAudition(output);

	pointKnobsAtRow(*output);

	uiNeedsRendering(ui, 0, 1 << yPressed);
}

void ArrangerView::auditionPadAction(bool on, int32_t y, UI* ui) {

	int32_t note = (currentSong->project.scale.key.rootNote + 120) % 12;
	note += 60;

	// Press on
	if (on) {

		if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) {
			endAudition(outputsOnScreen[yPressedEffective]);
			indicator_leds::setLedState(IndicatorLED::SYNTH, false);
			indicator_leds::setLedState(IndicatorLED::KIT, false);
			indicator_leds::setLedState(IndicatorLED::MIDI, false);
			indicator_leds::setLedState(IndicatorLED::CV, false);

			currentUIMode = UI_MODE_NONE;

			uiNeedsRendering(ui, 0x00000000, 0xFFFFFFFF);

			goto doNewPress;
		}

		if (currentUIMode == UI_MODE_NONE) {
doNewPress:

			Output* output = outputsOnScreen[y];

			yPressedEffective = y;
			yPressedActual = y;

			// If nothing on this row yet, we'll add a brand new Instrument. That reads the card, so the
			// gesture dispatches and the WHOLE remainder of this press -- audition mode, name, note,
			// mod-controllable, repaint -- runs from completeNewInstrument() once the Instrument exists.
			// Reading outputsOnScreen back here and falling through would be reading the row before the
			// op that fills it has run: null on every backing that actually defers.
			if (!output) {
				beginNewInstrumentAcquisition(y, ui);
				return;
			}

			currentUIMode = UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION;

			view.displayOutputName(output);

			beginAudition(output);

			pointKnobsAtRow(*output);

			uiNeedsRendering(ui, 0, 1 << yPressedEffective);
		}
	}

	// Release press
	else {
		if (y == yPressedActual) {
			exitSubModeWithoutAction(ui);
		}
	}
}

void ArrangerView::auditionEnded() {
	setNoSubMode();
	setLedStates();

	if (getRootUI() == &automationView) {
		if (automationView.inAutomationEditor()) {
			automationView.displayAutomation(true, true);
		}
		else {
			automationView.renderDisplay();
		}
	}
	else {
		renderDisplay();
	}

	view.setActiveModControllableTimelineCounter(currentSong);
}

ActionResult ArrangerView::padAction(int32_t x, int32_t y, int32_t velocity) {
	// don't interact with sidebar if VU Meter is displayed
	// and you're in the volume/pan mod knob mode (0)
	if (x >= kDisplayWidth && view.knobFocus().vu_meter && (view.knobMode() == 0)) {
		return ActionResult::DEALT_WITH;
	}

	// Audition pad
	if (x == kDisplayWidth + 1) {
		return handleAuditionPadAction(y, velocity, this);
	}

	// Status pad
	else if (x == kDisplayWidth) {
		return handleStatusPadAction(y, velocity, this);
	}

	// Edit pad
	else {
		return handleEditPadAction(x, y, velocity);
	}
}

ActionResult ArrangerView::handleEditPadAction(int32_t x, int32_t y, int32_t velocity) {
	Output* output = outputsOnScreen[y];

	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) {
		if (velocity != 0) {
			// NAME shortcut
			if (x == 11 && y == 5) {
				Output* output = outputsOnScreen[yPressedEffective];
				if (output && output->type != OutputType::CV) {
					endAudition(output);
					currentUIMode = UI_MODE_NONE;
					renameOutputUI.output = output;
					openUI(&renameOutputUI);
					uiNeedsRendering(this, 0, 0xFFFFFFFF); // Stop audition pad being illuminated
				}
			}
		}
	}
	else {
		if (output) {
			editPadAction(x, y, velocity);
		}
	}
	return ActionResult::DEALT_WITH;
}

ActionResult ArrangerView::handleStatusPadAction(int32_t y, int32_t velocity, UI* ui) {
	Output* output = outputsOnScreen[y];

	if (!output) {
		return ActionResult::DEALT_WITH;
	}

	if (velocity != 0) {
		uint32_t rowsToRedraw = 1 << y;

		switch (currentUIMode) {
		case UI_MODE_VIEWING_RECORD_ARMING:
			output->setArmedForRecording(!output->armedForRecording);
			PadLEDs::reassessGreyout(true);
			return ActionResult::DEALT_WITH; // No need to draw anything

#ifdef soloButtonX
		case UI_MODE_SOLO_BUTTON_HELD:
#else
		case UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON:
#endif // Soloing
			if (!output->soloingInArrangementMode) {

				if (arrangement.hasPlaybackActive()) {

					// If other Instruments were already soloing, or if they weren't but this instrument was muted,
					// we'll need to tell it to start playing
					if (currentSong->getAnyOutputsSoloingInArrangement() || output->mutedInArrangementMode) {
						outputActivated(output);
					}
				}

				// If we're the first Instrument to be soloing, need to tell others they've been inadvertedly
				// deactivated
				if (!currentSong->getAnyOutputsSoloingInArrangement()) {
					for (Output* thisOutput = currentSong->live.media.first_output; thisOutput;
					     thisOutput = thisOutput->next) {
						if (thisOutput != output && !thisOutput->mutedInArrangementMode) {
							outputDeactivated(thisOutput);
						}
					}
				}

				// If no other soloing previously...
				if (!currentSong->anyOutputsSoloingInArrangement) {
					currentSong->anyOutputsSoloingInArrangement = true;
					rowsToRedraw = 0xFFFFFFFF; // Redraw other mute pads
				}

				output->setSoloingInArrangement(true);
			}

			// Unsoloing
			else {
doUnsolo:
				output->setSoloingInArrangement(false);
				currentSong->reassessWhetherAnyOutputsSoloingInArrangement();

				// If no more soloing, redraw other mute pads
				if (!currentSong->anyOutputsSoloingInArrangement) {
					rowsToRedraw = 0xFFFFFFFF;
				}

				// If any other Instruments still soloing, or if we're "muted", deactivate us
				if (currentSong->getAnyOutputsSoloingInArrangement() || output->mutedInArrangementMode) {
					outputDeactivated(output);
				}

				if (arrangement.hasPlaybackActive()) {

					// If no other Instruments still soloing, re-activate all the other ones
					if (!currentSong->getAnyOutputsSoloingInArrangement()) {
						for (Output* thisOutput = currentSong->live.media.first_output; thisOutput;
						     thisOutput = thisOutput->next) {
							if (thisOutput != output && !thisOutput->mutedInArrangementMode) {
								outputActivated(thisOutput);
							}
						}
					}
				}
			}
			break;

		case UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION:
			// If it's the mute pad for the same row we're auditioning, don't do anything. User might be subconsciously
			// repeating the "drag row" action for Kits in InstrumentClipView.
			if (y == yPressedEffective) {
				break;
			}
			goto regularMutePadPress; // Otherwise, do normal.

		case UI_MODE_NONE:
			// If the user was just quick and is actually holding the record button but the submode just hasn't changed
			// yet...
			if (velocity && Buttons::isButtonPressed(deluge::hid::button::RECORD)) {
				output->setArmedForRecording(!output->armedForRecording);
				timerCallback();                 // Get into UI_MODE_VIEWING_RECORD_ARMING
				return ActionResult::DEALT_WITH; // No need to draw anything
			}
			// No break

		case UI_MODE_HOLDING_ARRANGEMENT_ROW:
regularMutePadPress:
			// If it's soloing, unsolo.
			if (output->soloingInArrangementMode) {
				goto doUnsolo;
			}

			// Unmuting
			if (output->mutedInArrangementMode) {
				output->setMutedInArrangement(false);
				if (arrangement.hasPlaybackActive() && !currentSong->getAnyOutputsSoloingInArrangement()) {
					outputActivated(output);
				}
			}

			// Muting
			else {
				if (!currentSong->getAnyOutputsSoloingInArrangement()) {
					outputDeactivated(output);
				}
				output->setMutedInArrangement(true);
			}
			break;
		default:
			break;
		}

		uiNeedsRendering(ui, 0, rowsToRedraw);
		mustRedrawTickSquares = true;
	}
	return ActionResult::DEALT_WITH;
}

ActionResult ArrangerView::handleAuditionPadAction(int32_t y, int32_t velocity, UI* ui) {
	Output* output = outputsOnScreen[y];

	switch (currentUIMode) {
	case UI_MODE_MIDI_LEARN:
		if (output) {
			if (output->type == OutputType::AUDIO) {
				if (velocity != 0) {
					view.endMIDILearn();
					context_menu::audioInputSelector.audioOutput = (AudioOutput*)output;
					context_menu::audioInputSelector.setupAndCheckAvailability();
					openUI(&context_menu::audioInputSelector);
				}
			}
			else {
				view.instrumentMidiLearnPadPressed(velocity, (MelodicInstrument*)output);
			}
		}
		break;

	default:
		auditionPadAction(velocity, y, ui);
		break;
	}
	return ActionResult::DEALT_WITH;
}

void ArrangerView::outputActivated(Output* output) {

	if (output->recordingInArrangement) {
		return;
	}

	// Where the render's tick has reached and the clip's move to it, with the render held off between them
	deluge::playback::MoveSection section{"ArrangerView::outputActivated"};
	int32_t actualPos = arrangement.getLivePos();

	const std::optional<InstanceView> clipInstance =
	    instance_at(*output, instances_on(*output).first_at_or_after(actualPos + 1) - 1);
	if (clipInstance && clipInstance->pos + clipInstance->length > actualPos) {
		arrangement.resumeClipInstancePlayback(*clipInstance);
	}

	playbackHandler.expectEvent(); // In case it doesn't get called by the above call instead
}

void ArrangerView::outputDeactivated(Output* output) {

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	output->stopAnyAuditioning(modelStack);

	if (arrangement.hasPlaybackActive()) {
		if (output->getActiveClip() && !output->recordingInArrangement) {
			output->getActiveClip()->expectNoFurtherTicks(currentSong);
			output->getActiveClip()->activeIfNoSolo = false;
		}
	}
}

// For now, we're always supplying clearingWholeArrangement as false, even when we are doing that
void ArrangerView::deleteClipInstance(Output* output, deluge::project::InstanceId id, Action* action,
                                      bool clearingWholeArrangement) {
	if (clearingWholeArrangement) {
		if (const std::optional<InstanceView> clipInstance = instance_on(*output, id)) {
			currentSong->deletingClipInstanceForClip(output, clipInstance->clip, action, false);
		}
		return;
	}
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	(void)deluge::edits::remove_instance_and_its_clip(ctx, *output, id, action);
}

void ArrangerView::interactWithClipInstance(Output* output, int32_t yDisplay, const InstanceView& clipInstance) {
	Clip* clip = clipInstance.clip;

	if (clip) {
		// it looks like this variable isn't used anywhere
		originallyPressedClipActualLength = clipInstance.clip->loopLength();

		// we've changed the clip selected, so set clip to current
		currentSong->setCurrentClip(clip);
	}
	else {
		originallyPressedClipActualLength = clipInstance.length;
	}

	rememberInteractionWithClipInstance(yDisplay, clipInstance);

	view.displayOutputName(output, true, clip);

	// this needs to be called after the current clip is set and after
	// the interaction with clip instance is remembered in order to ensure that
	// if midi follow feedback is enabled, it sends feedback for the right clip instance
	view.setActiveModControllableTimelineCounter(clip);
}

std::optional<InstanceView> ArrangerView::pressed_instance() const {
	const std::optional<int32_t> at = pressed_instance_index();
	return at ? instance_at(*pressedClipInstanceOutput, *at) : std::nullopt;
}

std::optional<int32_t> ArrangerView::pressed_instance_index() const {
	if (pressedClipInstanceOutput == nullptr || !pressed_instance_) {
		return std::nullopt;
	}
	return instances_on(*pressedClipInstanceOutput).index_of(*pressed_instance_);
}

void ArrangerView::press_instance(Output& output, deluge::project::InstanceId id) {
	pressedClipInstanceOutput = &output;
	pressed_instance_ = id;
}

std::optional<InstanceView> ArrangerView::instance_after_pressed() const {
	const std::optional<int32_t> at = pressed_instance_index();
	return at ? instance_at(*pressedClipInstanceOutput, *at + 1) : std::nullopt;
}

void ArrangerView::release_pressed_instance() {
	pressedClipInstanceOutput = nullptr;
	pressed_instance_.reset();
}

std::optional<InstanceView> ArrangerView::last_interacted_instance() const {
	Output* output = currentSong->getOutputFromIndex(lastInteractedOutputIndex);
	if (output == nullptr || !last_interacted_instance_) {
		return std::nullopt;
	}
	return instance_on(*output, *last_interacted_instance_);
}

void ArrangerView::rememberInteractionWithClipInstance(int32_t yDisplay, const InstanceView& clipInstance) {
	lastInteractedOutputIndex = yDisplay + currentSong->persistentView.arrangementYScroll;
	lastInteractedPos = clipInstance.pos;
	lastInteractedSection = clipInstance.clip ? clipInstance.clip->section() : 255;
	last_interacted_instance_ = clipInstance.id;
}

void ArrangerView::editPadAction(int32_t x, int32_t y, bool on) {
	Output* output = outputsOnScreen[y];
	uint32_t xScroll = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];

	// Shift button pressed - clone instance to white / unique
	if (Buttons::isShiftButtonPressed() && (currentUIMode == UI_MODE_NONE)) {
		if (on) {
			cloneClipInstanceToWhite(output, x, y, xScroll);
		}
	}

	else {
		// Press
		if (on) {

			int32_t squareStart = getPosFromSquare(x, xScroll);
			int32_t squareEnd = getPosFromSquare(x + 1, xScroll);

			if (squareStart >= squareEnd) {
				FREEZE_WITH_ERROR("E210");
			}

			// No previous press
			if (currentUIMode == UI_MODE_NONE) {
				createNewClipInstance(output, x, y, squareStart, squareEnd, xScroll);
				lastInteractedArrangementPos = squareStart;
			}

			// Already pressing - length edit
			else if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW) {
				// Only when pressing on the same row, and to the right of the currently held pad
				if (y == yPressedEffective && x > xPressed) {
					adjustClipInstanceLength(output, xPressed, y, squareStart, squareEnd);
				}
			}
		}

		// Release press
		else {

			if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW)) {

				// If also stuttering, stop that
				if (isUIModeActive(UI_MODE_STUTTERING)) {
					view.endKnobsStutter();
				}

				if (x == xPressed && y == yPressedEffective) {
					// if a section clip instance was changed to an arrangement only clip instance,
					// the clip itself is created on pad release
					if (const std::optional<InstanceView> touched = last_interacted_instance();
					    lastInteractedSection == 255 && touched && touched->clip == nullptr) {
						createNewClipForClipInstance(output, touched->id);
					}

					// If no action to perform...
					if (!actionOnDepress || (int32_t)(AudioEngine::audioSampleTimer - pressTime) >= kShortPressTime) {
						return exitSubModeWithoutAction();
					}

					// Or if yes we do want to do some action...
					else {
						std::optional<InstanceView> clipInstance = pressed_instance();
						if (!clipInstance) {
							return exitSubModeWithoutAction();
						}

						// If pressed head, delete
						if (pressedHead) {
							deleteClipInstance(output, *clipInstance);
						}

						// Otherwise, go into Clip
						else {

							// In this case, we leave the activeModControllableClip the same

							// If Clip wasn't created yet, create it first. This does both AudioClips and
							// InstrumentClips
							if (!clipInstance->clip) {
								createNewClipForClipInstance(output, clipInstance->id);
								clipInstance = instance_on(*output, clipInstance->id);
							}

							if (clipInstance && clipInstance->clip) {
								transitionToClipView(*clipInstance);
							}
						}
					}
				}
			}
		}
	}
}

/// called from ArrangerView::editPadAction
/// converts an existing clip instance to white when holding shift and pressing a clip instance pad
void ArrangerView::cloneClipInstanceToWhite(Output* output, int32_t x, int32_t y, int32_t xScroll) {
	int32_t squareStart = getPosFromSquare(x, xScroll);
	int32_t squareEnd = getPosFromSquare(x + 1, xScroll);

	const std::optional<InstanceView> clipInstance =
	    instance_at(*output, instances_on(*output).first_at_or_after(squareEnd) - 1);
	if (clipInstance && clipInstance->pos + clipInstance->length >= squareStart) {
		Clip* oldClip = clipInstance->clip;

		if (oldClip && !oldClip->isArrangementOnlyClip() && !oldClip->getCurrentlyRecordingLinearly()) {
			// One undo step: the clone handed in, then the instance pointed at it
			Action* step = nullptr;
			Error error = arrangement.doUniqueCloneOnClipInstance(
			    *output, clipInstance->id, clipInstance->length, true, &step,
			    deluge::edits::StepOpening{.type = ActionType::CLIP_INSTANCE_EDIT,
			                               .addition = ActionAddition::NOT_ALLOWED,
			                               .break_history_without_step = true});
			if (error != Error::NONE) {
				display->displayError(error);
			}
			else if (const std::optional<InstanceView> cloned = instance_on(*output, clipInstance->id)) {
				recordEditPadPress(output, *cloned, x, y, xScroll);
				uiNeedsRendering(this, 1 << y, 0);
			}
		}
	}
}

/// called from ArrangerView::editPadAction
/// tries to create a new clip instance when pressing an empty pad on the grid
void ArrangerView::createNewClipInstance(Output* output, int32_t x, int32_t y, int32_t squareStart, int32_t squareEnd,
                                         int32_t xScroll) {
#if !defined(NDEBUG)
	{
		int32_t lastPos = -2147483648;
		for (const InstanceView instance : instances_on(*output)) {
			if (instance.pos <= lastPos) {
				FREEZE_WITH_ERROR("E117");
			}
			lastPos = instance.pos;
		}
	}
#endif

	// Look for a clip instance to the left of, or including press position
	std::optional<InstanceView> clipInstance =
	    instance_at(*output, instances_on(*output).first_at_or_after(squareEnd) - 1);

	// If we did find a clip instance
	if (clipInstance) {
		Clip* clip = clipInstance->clip;

		if (clip) {
			// If it's being recorded to, some special instructions
			if (playbackHandler.playbackState && output->recordingInArrangement
			    && clip->getCurrentlyRecordingLinearly()) {
				// Can't press here to the left of the play/record cursor!
				if (squareStart < arrangement.getLivePos()) {
					return;
				}
				// To the right is allowed
				else {
					clipInstance = createClipInstance(output, y, squareStart);
					if (!clipInstance) {
						return; // Out of memory: createClipInstance() has shown the error
					}
				}
			}
		}

		// Or, normal case where not recording to Clip. If it actually finishes to our left, we can still go
		// ahead and make a new Instance here
		int32_t instanceEnd = clipInstance->pos + clipInstance->length;
		if (instanceEnd <= squareStart) {
			clipInstance = createClipInstance(output, y, squareStart);
		}
		else {
			// If still here, the instance overlaps this square, so select it
			press_instance(*output, clipInstance->id);

			pressedHead = (clipInstance->pos >= squareStart);

			actionOnDepress = true;
		}
	}

	// Or, if no instance anywhere to the left, make a new one
	else {
		clipInstance = createClipInstance(output, y, squareStart);
	}

	if (!clipInstance) {
		return; // Out of memory: createClipInstance() has shown the error
	}

	recordEditPadPress(output, *clipInstance, x, y, xScroll);
}

/// called from ArrangerView::createNewClipInstance
/// tries to create a new clip instance and assign a clip to that instance
std::optional<InstanceView> ArrangerView::createClipInstance(Output* output, int32_t y, int32_t squareStart) {
	std::optional<InstanceView> clipInstance;
	// Decide what Clip / section to make this new instance
	Clip* newClip;

	Output* lastOutputInteractedWith = currentSong->getOutputFromIndex(lastInteractedOutputIndex);
	const std::optional<InstanceView> lastClipInstance = instance_at(
	    *lastOutputInteractedWith, instances_on(*lastOutputInteractedWith).first_at_or_after(lastInteractedPos));

	// Test thing
	{
		const std::optional<InstanceView> nextClipInstance =
		    instance_at(*output, instances_on(*output).first_at_or_after(squareStart));
		if (nextClipInstance && nextClipInstance->pos == squareStart) {
			FREEZE_WITH_ERROR("E233"); // Yes, this happened to someone. Including me!!
		}
	}

	newClip = getClipForNewClipInstance(output, lastOutputInteractedWith, lastClipInstance);

	// Its length: the clip's, or a default one, cut to end before the next instance and before the song's end
	int32_t length = newClip != nullptr
	                     ? newClip->loopLength()
	                     : kDefaultClipLength << currentSong->project.transport.inside_world_tick_magnitude;
	if (length < 1) {
		FREEZE_WITH_ERROR("E049");
	}
	if (const std::optional<InstanceView> next =
	        instance_at(*output, instances_on(*output).first_at_or_after(squareStart))) {
		if (next->pos == squareStart) {
			FREEZE_WITH_ERROR("E209");
		}
		length = std::min(length, next->pos - squareStart);
		if (length < 1) {
			FREEZE_WITH_ERROR("E048");
		}
	}
	if (length > kMaxSequenceLength - squareStart) {
		length = kMaxSequenceLength - squareStart;
		if (length < 1) {
			FREEZE_WITH_ERROR("E045");
		}
	}

	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::AddInstance edit{track_of(*output),
	                                {.clip = clip_id_of(newClip), .pos = squareStart, .length = length}};
	const Error error = deluge::edits::apply(
	    ctx, edit, {.type = ActionType::CLIP_INSTANCE_EDIT, .addition = ActionAddition::NOT_ALLOWED});
	clipInstance = error == Error::NONE && edit.added() ? instance_on(*output, *edit.added()) : std::nullopt;
	if (clipInstance) {
		press_instance(*output, clipInstance->id);
	}
	else {
		pressed_instance_.reset();
	}
	if (!clipInstance) {
		display->displayError(error != Error::NONE ? error : Error::BUG);
		return std::nullopt;
	}

	arrangement.rowEdited(output, clipInstance->pos, clipInstance->pos + clipInstance->length, nullptr, &*clipInstance);

	uiNeedsRendering(this, 1 << y, 0);

	actionOnDepress = false;
	pressedHead = true;

	return clipInstance;
}

/// called from ArrangerView::createClipInstance
/// get clip to assign to new clip instance being created
/// will not create a new clip, only retrieves existing clips
Clip* ArrangerView::getClipForNewClipInstance(Output* output, Output* lastOutputInteractedWith,
                                              const std::optional<InstanceView>& lastClipInstance) {
	Clip* newClip = nullptr;
	if (lastClipInstance && lastClipInstance->pos == lastInteractedPos) {

		// If same Output...
		if (lastOutputInteractedWith == output) {
			if (lastClipInstance->clip && !lastClipInstance->clip->isArrangementOnlyClip()) {
				newClip = lastClipInstance->clip;
			}
		}

		// Or if different Output...
		else {
			// If yes Clip, look for another one with that section
			if (lastClipInstance->clip) {
				lastInteractedSection = lastClipInstance->clip->section();
				newClip = getClipFromSection(output);
			}
		}
	}
	else {
		newClip = getClipFromSection(output);
	}

	return newClip;
}

/// called from ArrangerView::getClipForNewClipInstance
/// tries to get a clip from the last section the user interacted with
Clip* ArrangerView::getClipFromSection(Output* output) {
	Clip* newClip = nullptr;
	if (lastInteractedSection != 255) {
		newClip = currentSong->getSessionClipWithOutput(output, lastInteractedSection);

		// If that section had none, just get any old one (still might return NULL - that's fine)
		if (!newClip) {
			newClip = currentSong->getSessionClipWithOutput(output);
		}
	}
	return newClip;
}

/// called from ArrangerView::editPadAction
/// adjust the length of an existing clip instance
void ArrangerView::adjustClipInstanceLength(Output* output, int32_t x, int32_t y, int32_t squareStart,
                                            int32_t squareEnd) {
	actionOnDepress = false;

	if (!pressedClipInstanceIsInValidPosition) {
		return;
	}

	int32_t oldSquareStart = getPosFromSquare(x);
	int32_t oldSquareEnd = getPosFromSquare(x + 1);

	// Search for previously pressed instance
	std::optional<InstanceView> clipInstance = pressed_instance();
	if (!clipInstance) {
		return;
	}

	int32_t lengthTilNewSquareStart = squareStart - clipInstance->pos;

	desiredLength = clipInstance->length; // I don't think this should still be here...

	// Shorten
	if (clipInstance->length > lengthTilNewSquareStart) {
		if (clipInstance->clip) {
			arrangement.rowEdited(output, clipInstance->pos + lengthTilNewSquareStart,
			                      clipInstance->pos + clipInstance->length, clipInstance->clip, nullptr);
		}
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::ResizeInstance edit{track_of(*output), clipInstance->id, lengthTilNewSquareStart};
		(void)deluge::edits::apply(ctx, edit, kInstanceStep);
		clipInstance = pressed_instance();
	}

	// Lengthen
	else {

		int32_t oldLength = clipInstance->length;

		int32_t newLength = squareEnd - clipInstance->pos;

		// Make sure it doesn't collide with next instance
		const std::optional<InstanceView> nextClipInstance = instance_after_pressed();
		if (nextClipInstance) {
			int32_t maxLength = nextClipInstance->pos - clipInstance->pos;
			if (newLength > maxLength) {
				newLength = maxLength;
			}
		}

		if (newLength > kMaxSequenceLength - clipInstance->pos) {
			newLength = kMaxSequenceLength - clipInstance->pos;
		}

		// If we are in fact able to lengthen it...
		if (newLength > oldLength) {

			deluge::edits::Context ctx{*currentSong, currentSong->project};
			deluge::edits::ResizeInstance edit{track_of(*output), clipInstance->id, newLength};
			(void)deluge::edits::apply(ctx, edit, kInstanceStep);
			clipInstance = pressed_instance();
			if (clipInstance) {
				arrangement.rowEdited(output, clipInstance->pos + oldLength, clipInstance->pos + clipInstance->length,
				                      nullptr, &*clipInstance);
			}
		}
	}

	if (clipInstance) {
		desiredLength = clipInstance->length;
	}

	uiNeedsRendering(this, 1 << y, 0);
}

/// called from ArrangerView::editPadAction
/// deletes a clip instance when short pressing the head of a clip instance
void ArrangerView::deleteClipInstance(Output* output, const InstanceView& clipInstance) {
	// Forget the last-touched instance so no MIDI-follow feedback is sent for a deleted clip
	last_interacted_instance_.reset();
	view.setActiveModControllableTimelineCounter(currentSong);

	arrangement.rowEdited(output, clipInstance.pos, clipInstance.pos + clipInstance.length, clipInstance.clip, nullptr);

	Action* action = actionLogger.getNewAction(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
	deleteClipInstance(output, clipInstance.id, action);

	deluge::hid::display::OLED::clearMainImage();
	return exitSubModeWithoutAction();
}

/// called from ArrangerView::editPadAction
/// creates a new clip when trying to enter a clip instance that does not have a clip assigned to it
void ArrangerView::createNewClipForClipInstance(Output* output, deluge::project::InstanceId id) {
	const std::optional<InstanceView> clipInstance = instance_on(*output, id);
	if (!clipInstance) {
		return exitSubModeWithoutAction();
	}

	int32_t size = (output->type == OutputType::AUDIO) ? sizeof(AudioClip) : sizeof(InstrumentClip);

	void* memory = deluge::memory::alloc_fast(size);
	if (!memory) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return exitSubModeWithoutAction();
	}

	Clip* newClip;

	if (output->type == OutputType::AUDIO)
		newClip = new (memory) AudioClip(*currentSong);
	else
		newClip = new (memory) InstrumentClip(*currentSong);

	newClip->setLoopLength(clipInstance->length);
	newClip->setSection(255);
	newClip->activeIfNoSolo = false; // Always need to set arrangement-only Clips like this on create

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, newClip);

	Error error;

	if (output->type == OutputType::AUDIO) {
		error = ((AudioClip*)newClip)->setOutput(modelStack, output);
	}
	else {
		error = ((InstrumentClip*)newClip)->setInstrument((Instrument*)output, currentSong, nullptr);
	}

	if (error != Error::NONE) {
		display->displayError(error);
		newClip->~Clip();
		delugeDealloc(memory);
		return exitSubModeWithoutAction();
	}

	if (output->type != OutputType::AUDIO) {
		((Instrument*)output)->setupPatching(modelStack);
		((InstrumentClip*)newClip)->setupAsNewKitClipIfNecessary(modelStack);
	}

	// Possibly want to set this as the activeClip, if Instrument didn't have one yet.
	// Crucial that we do this not long after calling setInstrument, in case this is the
	// first Clip with the Instrument and we just grabbed the backedUpParamManager for it,
	// which it might go and look for again if the audio routine was called in the interim
	if (!output->getActiveClip()) {
		output->setActiveClip(modelStack);
	}

	// One undo step: the clip handed to the model under its id, then the instance pointed at it
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	Action* action = nullptr;
	const std::expected<deluge::project::ClipId, Error> handed =
	    deluge::edits::hand_in(ctx, *newClip, deluge::model::ClipList::ARRANGEMENT_ONLY, 0,
	                           deluge::edits::StepOpening{.type = ActionType::CLIP_INSTANCE_EDIT,
	                                                      .addition = ActionAddition::NOT_ALLOWED,
	                                                      .break_history_without_step = true},
	                           &action);
	if (!handed) {
		display->displayError(handed.error());
		return exitSubModeWithoutAction();
	}

	deluge::edits::SetInstanceClip edit{track_of(*output), id, *handed, clipInstance->length};
	if (const Error error = deluge::edits::apply(ctx, edit, action); error != Error::NONE) {
		actionLogger.note_record_failed(); // the clip is in, its instance not: older steps must not replay onto it
		display->displayError(error);
		return exitSubModeWithoutAction();
	}

	if (const std::optional<InstanceView> given = instance_on(*output, id)) {
		arrangement.rowEdited(output, given->pos, given->pos + given->length, nullptr, &*given);
	}
}

/// called from ArrangerView::editPadAction
/// records the action of selecting and holding a clip instance
void ArrangerView::recordEditPadPress(Output* output, const InstanceView& clipInstance, int32_t x, int32_t y,
                                      int32_t xScroll) {
	xPressed = x;
	yPressedEffective = y;
	yPressedActual = y;
	currentUIMode = UI_MODE_HOLDING_ARRANGEMENT_ROW;
	pressTime = AudioEngine::audioSampleTimer;
	desiredLength = clipInstance.length;
	pressedClipInstanceXScrollWhenLastInValidPosition = xScroll;
	pressedClipInstanceIsInValidPosition = true;
	pressedClipInstanceOutput = output;

	interactWithClipInstance(output, y, clipInstance);
}

// Only call if this is the currentUI. May be called during audio / playback routine
// exception: this will be called when using the audition pad in arranger automation view
// in this exceptional case, the UI for automation view is passed so that the audition pad can be redrawn
void ArrangerView::exitSubModeWithoutAction(UI* ui) {
	if (ui == nullptr) {
		ui = this;
	}

	// First, stop any stuttering. This may then put us back in one of the subModes dealt with below
	if (isUIModeActive(UI_MODE_STUTTERING)) {
		view.endKnobsStutter();
	}

	// --------------

	if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION)) {
		Output* output = outputsOnScreen[yPressedEffective];
		if (output) {
			endAudition(output);
			auditionEnded();
			uiNeedsRendering(ui, 0, 1 << yPressedEffective);
		}
	}

	else if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW)) {
		// needs to be set before setActiveModControllableTimelineCounter so that midi follow mode can get
		// the right model stack with param (otherwise midi follow mode will think you're still in a clip)
		setNoSubMode();
		view.setActiveModControllableTimelineCounter(currentSong);
		uint32_t whichRowsNeedReRendering;
		if (outputsOnScreen[yPressedEffective] == pressedClipInstanceOutput) {
			whichRowsNeedReRendering = (1 << yPressedEffective);
		}
		else {
			whichRowsNeedReRendering = 0xFFFFFFFF;
		}
		renderDisplay();
		uiNeedsRendering(ui, whichRowsNeedReRendering, 0);
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		actionLogger.closeAction(ActionType::CLIP_INSTANCE_EDIT);
	}

	if (isUIModeActive(UI_MODE_MIDI_LEARN)) {
		view.endMIDILearn();
	}
}

/// redraw OLED and 7SEG displays
void ArrangerView::renderDisplay() {
	renderUIsForOled();
}

/// enter clip view
void ArrangerView::transitionToClipView(const InstanceView& clipInstance) {

	Clip* clip = clipInstance.clip;
	// it should already be this clip, but if it ever isn't it would be a disaster
	currentSong->setCurrentClip(clip);

	currentSong->persistentView.lastClipInstanceEnteredStartPos = clipInstance.pos;

	uint32_t xZoom = currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];
	while ((xZoom >> 1) * kDisplayWidth >= clip->loopLength()) {
		xZoom >>= 1;
	}
	currentSong->persistentView.xZoom[NAVIGATION_CLIP] = xZoom;

	// If can see whole Clip at zoom level, set scroll to 0
	if (xZoom * kDisplayWidth >= clip->loopLength()) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 0;
	}

	// Otherwise...
	else {
		int32_t newScroll = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] - clipInstance.pos;
		if (newScroll < 0) {
			newScroll = 0;
		}
		else {
			newScroll = (uint32_t)newScroll % (uint32_t)clip->loopLength();
			newScroll = (uint32_t)newScroll / (xZoom * kDisplayWidth) * (xZoom * kDisplayWidth);
		}

		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = newScroll;
	}

	currentUIMode = UI_MODE_EXPLODE_ANIMATION;

	bool onKeyboardScreen = ((clip->type == ClipType::INSTRUMENT) && ((InstrumentClip*)clip)->onKeyboardScreen);

	// when transitioning back to clip, if keyboard view is enabled, it takes precedent
	// over automation and instrument clip views.
	if (clip->onAutomationClipView && !onKeyboardScreen) {
		PadLEDs::explodeAnimationYOriginBig = yPressedEffective << 16;

		// Transition pre-render can happen before AutomationView::opened(). Force clip context so we don't
		// accidentally render stale arranger automation state into the animation store.
		automationView.onArrangerView = false;
		automationView.navSysId = automationView.getNavSysId();
		automationView.setAutomationParamType();

		if (clip->type == ClipType::INSTRUMENT) {
			instrumentClipView.recalculateColours();
			// Automation view reuses instrument clip offscreen rows during explode animations.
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
			waveformRenderer.collapseAnimationToWhichRow = yPressedEffective;

			PadLEDs::setupAudioClipCollapseOrExplodeAnimation((AudioClip*)clip);
		}
	}
	else {
		PadLEDs::explodeAnimationYOriginBig = yPressedEffective << 16;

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

	int64_t xStartBig = getSquareFromPos(clipInstance.pos + start) << 16;

	int64_t clipLengthBig =
	    ((uint64_t)clip->loopLength() << 16) / currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];

	if (clipLengthBig) {
		while (true) {
			int64_t nextPotentialStart = xStartBig + clipLengthBig;
			if ((nextPotentialStart >> 16) > xPressed) {
				break;
			}
			xStartBig = nextPotentialStart;
		}
	}

	PadLEDs::explodeAnimationXStartBig = xStartBig;
	PadLEDs::explodeAnimationXWidthBig =
	    ((uint32_t)(end - start) / currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT]) << 16;

	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::explodeAnimationDirection = 1;
	if ((clip->type == ClipType::AUDIO) && !clip->onAutomationClipView) {
		PadLEDs::renderAudioClipExplodeAnimation(0);
	}
	else {
		PadLEDs::renderExplodeAnimation(0);
	}
	PadLEDs::sendOutSidebarColours(); // They'll have been cleared by the first explode render

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_CLIP_VIEW);
}

// Returns false if error
bool ArrangerView::transitionToArrangementEditor() {

	Sample* sample;

	if (getCurrentClip()->type == ClipType::AUDIO && getCurrentUI() != &automationView) {

		// If no sample, just skip directly there
		if (!getCurrentAudioClip()->sampleHolder.audioFile) {
			changeRootUI(&arrangerView);
			return true;
		}
	}

	Output* output = getCurrentOutput();
	const std::optional<InstanceView> clipInstance = instance_at(
	    *output, instances_on(*output).first_at_or_after(currentSong->persistentView.lastClipInstanceEnteredStartPos));
	if (!clipInstance || clipInstance->clip != getCurrentClip()) {
		return false;
	}

	int32_t start = instrumentClipView.getPosFromSquare(0);
	int32_t end = instrumentClipView.getPosFromSquare(kDisplayWidth);

	currentUIMode = UI_MODE_IMPLODE_ANIMATION;

	memcpy(PadLEDs::imageStore[1], PadLEDs::image, (kDisplayWidth + kSideBarWidth) * kDisplayHeight * sizeof(RGB));
	memcpy(PadLEDs::occupancyMaskStore[1], PadLEDs::occupancyMask, (kDisplayWidth + kSideBarWidth) * kDisplayHeight);
	// Both instrument and automation views need the offscreen instrument rows for a complete collapse into Arranger.
	if (getCurrentClip()->type == ClipType::INSTRUMENT
	    && (getCurrentUI() == &instrumentClipView || getCurrentUI() == &automationView)) {
		instrumentClipView.fillOffScreenImageStores();
	}

	int32_t outputIndex = currentSong->getOutputIndex(output);
	int32_t yDisplay = outputIndex - currentSong->persistentView.arrangementYScroll;
	if (yDisplay < 0) {
		currentSong->persistentView.arrangementYScroll += yDisplay;
		yDisplay = 0;
	}
	else if (yDisplay >= kDisplayHeight) {
		currentSong->persistentView.arrangementYScroll += (yDisplay - kDisplayHeight + 1);
		yDisplay = kDisplayHeight - 1;
	}

	if (getCurrentClip()->type == ClipType::AUDIO && getCurrentUI() != &automationView) {
		waveformRenderer.collapseAnimationToWhichRow = yDisplay;

		PadLEDs::setupAudioClipCollapseOrExplodeAnimation(getCurrentAudioClip());
	}
	else {
		PadLEDs::explodeAnimationYOriginBig = yDisplay << 16;
	}

	int64_t clipLengthBig =
	    ((uint64_t)getCurrentClip()->loopLength() << 16) / currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];
	int64_t xStartBig = getSquareFromPos(clipInstance->pos + start) << 16;

	int64_t potentialMidClip = xStartBig + (clipLengthBig >> 1);

	int32_t numExtraRepeats = (uint32_t)(clipInstance->length - 1) / (uint32_t)getCurrentClip()->loopLength();

	int64_t midClipDistanceFromMidDisplay;

	for (int32_t i = 0; i < numExtraRepeats; i++) {
		if (i == 0) {
			midClipDistanceFromMidDisplay = potentialMidClip - ((kDisplayWidth >> 1) << 16);
			if (midClipDistanceFromMidDisplay < 0) {
				midClipDistanceFromMidDisplay = -midClipDistanceFromMidDisplay;
			}
		}

		int64_t nextPotentialStart = xStartBig + clipLengthBig;
		potentialMidClip = nextPotentialStart + (clipLengthBig >> 1);

		int64_t newMidClipDistanceFromMidDisplay = potentialMidClip - ((kDisplayWidth >> 1) << 16);
		if (newMidClipDistanceFromMidDisplay < 0) {
			newMidClipDistanceFromMidDisplay = -newMidClipDistanceFromMidDisplay;
		}

		if (newMidClipDistanceFromMidDisplay >= midClipDistanceFromMidDisplay) {
			break;
		}
		xStartBig = nextPotentialStart;
		midClipDistanceFromMidDisplay = newMidClipDistanceFromMidDisplay;
	}

	PadLEDs::explodeAnimationXStartBig = xStartBig;
	PadLEDs::explodeAnimationXWidthBig = ((end - start) / currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT])
	                                     << 16;

	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::explodeAnimationDirection = -1;

	// clear sidebar for instrumentClipView, automationClipView, and keyboardScreen
	if (getCurrentUI() != &audioClipView) {
		PadLEDs::clearSideBar();
	}

	PadLEDs::explodeAnimationTargetUI = this;
	uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, 35);

	doingAutoScrollNow = false; // May get changed back at new scroll pos soon

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_ARRANGER_VIEW);

	return true;
}

// Wait.... kinda extreme that this seems to be able to happen during card routine even... is that dangerous?
// Seems to return whether it managed to put it in a new, valid position.
bool ArrangerView::putDraggedClipInstanceInNewPosition(Output* newOutputToDragInto) {

	uint32_t xScroll = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];
	int32_t xMovement = xScroll - pressedClipInstanceXScrollWhenLastInValidPosition;

	std::optional<InstanceView> clipInstance = pressed_instance();
	if (!clipInstance) {
		return false;
	}
	Clip* clip = clipInstance->clip;
	const deluge::project::InstanceId id = clipInstance->id;
	// Whether an instance the target row holds is the dragged one itself
	const auto is_self = [&](const std::optional<InstanceView>& other) {
		return other && newOutputToDragInto == pressedClipInstanceOutput && other->id == id;
	};

	// If Output still the same
	if (newOutputToDragInto == pressedClipInstanceOutput) {

		// If back to original (well, last valid) scroll pos too, nothing to do
		if (!xMovement) {
			pressedClipInstanceIsInValidPosition = true;
			return true;
		}
	}

	// Or if Output not the same
	else {
		if (clip) {
			if (newOutputToDragInto->type != OutputType::AUDIO
			    || pressedClipInstanceOutput->type != OutputType::AUDIO) {
itsInvalid:
				pressedClipInstanceIsInValidPosition = false;
				blinkOn = false;
				uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kFastFlashTime);
				return false;
			}

			else if (currentSong->doesOutputHaveActiveClipInSession(newOutputToDragInto)) {
				goto itsInvalid;
			}

			// Its track's input feeds a clip recording; instances left behind would play a clip of another track
			else if (clip->getCurrentlyRecordingLinearly()
			         || other_instances_of(*pressedClipInstanceOutput, *clip, id)) {
				goto itsInvalid;
			}
		}
	}

	int32_t newStartPos = clipInstance->pos + xMovement;

	// If moved left beyond 0
	if (newStartPos < 0) {
		goto itsInvalid;
	}

	// If moved right beyond numerical limit
	if (newStartPos > kMaxSequenceLength - clipInstance->length) {
		goto itsInvalid;
	}

	// See what's before
	int32_t iPrev = instances_on(*newOutputToDragInto).first_at_or_after(newStartPos) - 1;
	const std::optional<InstanceView> prevClipInstance = instance_at(*newOutputToDragInto, iPrev);
	if (!is_self(prevClipInstance)) {
		if (prevClipInstance) {
			if (newOutputToDragInto->recordingInArrangement) {
				if (newStartPos <= arrangement.getLivePos()) {
					goto itsInvalid;
				}
			}
			else {
				if (prevClipInstance->pos + prevClipInstance->length > newStartPos) {
					goto itsInvalid;
				}
			}
		}
	}

	// See what's after
	int32_t iNext = iPrev + 1;
	const std::optional<InstanceView> nextClipInstance = instance_at(*newOutputToDragInto, iNext);
	if (!is_self(nextClipInstance)) {
		if (nextClipInstance && nextClipInstance->pos < newStartPos + clipInstance->length) {
			goto itsInvalid;
		}
	}

	// Unless the order of elements and the Output both stay, the instance is taken out of its old place and put into
	// the new one
	const bool movesInArray =
	    newOutputToDragInto != pressedClipInstanceOutput || (!is_self(prevClipInstance) && !is_self(nextClipInstance));

	pressedClipInstanceIsInValidPosition = true;

	int32_t length = clipInstance->length;

	if (clip) {
		arrangement.rowEdited(pressedClipInstanceOutput, clipInstance->pos, clipInstance->pos + length, clip, nullptr);
	}

	{
		// One move, in its row or to another: the instance keeps its id. A clip changing track goes with it in the same
		// step, so undo puts both back
		// The render sees the instance and its clip on the same track, before both Edits or after
		AudioEngine::AudioTickHold hold;
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::MoveInstance edit{track_of(*pressedClipInstanceOutput), id, track_of(*newOutputToDragInto),
		                                 newStartPos};
		(void)deluge::edits::apply(ctx, edit, kInstanceStep);
		clipInstance = instance_on(*newOutputToDragInto, id);
		if (!clipInstance) {
			pressedClipInstanceIsInValidPosition = false;
			return false; // the move failed and changed nothing: the instance is where it was, still held by its id
		}
		if (clip != nullptr && newOutputToDragInto != pressedClipInstanceOutput) {
			deluge::edits::SetClipTrack to_track{deluge::project::ClipId{clip->id()}, track_of(*newOutputToDragInto)};
			if (deluge::edits::apply(ctx, to_track, kInstanceStep) != Error::NONE) {
				// The checks above make this a record bug: the instance goes back, and the place shows invalid
				const int32_t from_pos = clipInstance->pos - xMovement;
				deluge::edits::MoveInstance back{track_of(*newOutputToDragInto), id,
				                                 track_of(*pressedClipInstanceOutput), from_pos};
				(void)deluge::edits::apply(ctx, back, kInstanceStep);
				if (const std::optional<InstanceView> restored = instance_on(*pressedClipInstanceOutput, id)) {
					arrangement.rowEdited(pressedClipInstanceOutput, from_pos, from_pos + length, nullptr, &*restored);
				}
				pressedClipInstanceIsInValidPosition = false;
				blinkOn = false;
				uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kFastFlashTime);
				return false;
			}
			view.setActiveModControllableTimelineCounter(clip);
		}
	}

	if (movesInArray) {
		pressedClipInstanceOutput = newOutputToDragInto; // the held pad's instance is on its new row
	}

	if (clip) {
		arrangement.rowEdited(newOutputToDragInto, clipInstance->pos, clipInstance->pos + length, nullptr,
		                      &*clipInstance);
	}

	pressedClipInstanceXScrollWhenLastInValidPosition = xScroll;
	rememberInteractionWithClipInstance(yPressedEffective, *clipInstance);

	uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
	return true;
}

// Returns which rows couldn't be rendered
// occupancyMask can be NULL
uint32_t ArrangerView::doActualRender(int32_t xScroll, uint32_t xZoom, uint32_t whichRows, RGB* image,
                                      uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t renderWidth,
                                      int32_t imageWidth) {
	uint32_t whichRowsCouldntBeRendered = 0;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (whichRows & (1 << yDisplay)) {
			uint8_t* occupancyMaskThisRow = nullptr;
			if (occupancyMask) {
				occupancyMaskThisRow = occupancyMask[yDisplay];
			}

			bool success = renderRow(modelStack, yDisplay, xScroll, xZoom, image, occupancyMaskThisRow, renderWidth);
			if (!success) {
				whichRowsCouldntBeRendered |= (1 << yDisplay);
			}
		}

		image += imageWidth;
	}

	return whichRowsCouldntBeRendered;
}

bool ArrangerView::renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                  uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) {
	if (!image) {
		return true;
	}

	PadLEDs::renderingLock = true;

	uint32_t whichRowsCouldntBeRendered =
	    doActualRender(currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT],
	                   currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT], whichRows, &image[0][0],
	                   occupancyMask, kDisplayWidth, kDisplayWidth + kSideBarWidth);

	// Add negative region indicator when dragging clip instances left to the start
	if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW)
	    && currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] < 0) {

		// Light up all columns that represent negative time positions with standard dim grey
		for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
			for (int32_t xDisplay = 0; xDisplay < getSquareFromPos(0); xDisplay++) {
				image[yDisplay][xDisplay] = colours::grey;
			}
		}
	}

	PadLEDs::renderingLock = false;

	if (whichRowsCouldntBeRendered && image == PadLEDs::image) {
		uiNeedsRendering(this, whichRowsCouldntBeRendered, 0);
	}

	return true;
}

// Returns false if can't because in card routine
// occupancyMask can be NULL
bool ArrangerView::renderRow(ModelStack* modelStack, int32_t yDisplay, int32_t xScroll, uint32_t xZoom,
                             RGB* imageThisRow, uint8_t thisOccupancyMask[], int32_t renderWidth) {

	Output* output = outputsOnScreen[yDisplay];

	if (!output) {

		const RGB* imageEnd = imageThisRow + renderWidth;

		for (; imageThisRow < imageEnd; imageThisRow++) {
			*(imageThisRow) = colours::black;
		}

		// Occupancy mask doesn't need to be cleared in this case
		return true;
	}

	int32_t ignoreI = -2;
	bool drawGhostClipInstanceHere = false;
	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW && !pressedClipInstanceIsInValidPosition) {
		if (yPressedEffective == yDisplay) {
			drawGhostClipInstanceHere = true;
		}
		if (output == pressedClipInstanceOutput) {
			ignoreI = pressed_instance_index().value_or(-2);
		}
	}

	bool success =
	    renderRowForOutput(modelStack, output, xScroll, xZoom, imageThisRow, thisOccupancyMask, renderWidth, ignoreI);
	if (!success) {
		return false;
	}

	const std::optional<InstanceView> ghost = drawGhostClipInstanceHere ? pressed_instance() : std::nullopt;
	if (ghost) {

		int32_t xMovement = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT]
		                    - pressedClipInstanceXScrollWhenLastInValidPosition;
		const std::optional<InstanceView>& clipInstance = ghost;
		int32_t newStartPos = clipInstance->pos + xMovement;
		int32_t newEndPos = newStartPos + clipInstance->length;

		bool rightOnSquare;
		int32_t newStartSquare = getSquareFromPos(newStartPos, &rightOnSquare);
		int32_t newEndSquare = getSquareEndFromPos(newEndPos);

		newStartSquare = std::max(newStartSquare, 0_i32);
		newEndSquare = std::min(newEndSquare, renderWidth);

		if (blinkOn) {
			imageThisRow[newStartSquare] = instance_colour(*clipInstance);
			int32_t lengthInSquares = newEndSquare - newStartSquare;
			if (lengthInSquares >= 2) {
				imageThisRow[newStartSquare + 3] = imageThisRow[newStartSquare].forTail();
			}
			for (int32_t x = newStartSquare + 2; x < newEndSquare; x++) {
				imageThisRow[x] = imageThisRow[newStartSquare + 3];
			}

			if (!rightOnSquare) {
				imageThisRow[newStartSquare] = imageThisRow[newStartSquare].forBlur();
			}
		}
		else {
			for (auto* it = &imageThisRow[newStartSquare];
			     it != &imageThisRow[newStartSquare] + (newEndSquare - newStartSquare); it++) {
				*it = colours::black;
			}
		}
	}

	return true;
}

// Lock rendering before calling this
// Returns false if can't because in card routine
// occupancyMask can be NULL
bool ArrangerView::renderRowForOutput(ModelStack* modelStack, Output* output, int32_t xScroll, uint32_t xZoom,
                                      RGB* image, uint8_t occupancyMask[], int32_t renderWidth, int32_t ignoreI) {

	RGB* imageNow = image;
	RGB* const imageEnd = image + renderWidth;

	// this is constant and zero - so does nothing?
	int32_t firstXDisplayNotLeftOf0 = 0;

	const InstanceList instances = instances_on(*output);
	if (instances.empty()) {
		while (imageNow < imageEnd) {
			*(imageNow++) = colours::black;
		}
		return true;
	}

	// the valies in searchTerms are always identical to the values in squareEndPos
	// how many of squareEndPos' values searchTerms holds is restricted by renderWidth
	int32_t squareEndPos[kMaxImageStoreWidth];
	int32_t searchTerms[kMaxImageStoreWidth];

	for (int32_t xDisplay = firstXDisplayNotLeftOf0; xDisplay < renderWidth; xDisplay++) {
		squareEndPos[xDisplay] = getPosFromSquare(xDisplay + 1, xScroll, xZoom);
	}

	for (int32_t xDisplay = firstXDisplayNotLeftOf0; xDisplay < renderWidth; xDisplay++) {
		searchTerms[xDisplay] = instances.first_at_or_after(squareEndPos[xDisplay]);
	}

	int32_t farLeftPos = getPosFromSquare(firstXDisplayNotLeftOf0, xScroll, xZoom);
	int32_t squareStartPos = farLeftPos;

	int32_t xDisplay = firstXDisplayNotLeftOf0;

	goto squareStartPosSet;

	do {
		squareStartPos = squareEndPos[xDisplay - 1];

squareStartPosSet:
		int32_t i = searchTerms[xDisplay] - 1; // Do "LESS"
		if (i == ignoreI) {
			i--;
		}
		const std::optional<InstanceView> clipInstance =
		    i >= 0 && i < instances.size() ? std::optional{instances[i]} : std::nullopt;

		if (clipInstance) {
			RGB colour = instance_colour(*clipInstance);

			// If Instance starts exactly on square or somewhere within square, draw "head".
			// We don't do the "blur" colour in arranger - it looks too white and would be confused with white/unique
			// instances

			// first square, draw head
			if (clipInstance->pos >= squareStartPos) {
				image[xDisplay] = colour;
			}
			// following squares
			else {
				// get the end of the clip instance
				int32_t instanceEnd = clipInstance->pos + clipInstance->length;
				// for currently recording clips, get the playhead
				if (output->recordingInArrangement && clipInstance->clip
				    && clipInstance->clip->getCurrentlyRecordingLinearly()) {
					instanceEnd = arrangement.getLivePos();
				}

				// if this clip goes beyond just the first square
				if (instanceEnd > squareStartPos) {

					// See how many squares long
					int32_t squareEnd = xDisplay;
					do {
						squareStartPos = squareEndPos[squareEnd];
						squareEnd++;
					} while (instanceEnd > squareStartPos && squareEnd < renderWidth
					         && searchTerms[squareEnd] - 1 == i);

					// Draw either the blank, non-existent Clip if this Instance doesn't have one...
					// Or the real Clip - for all squares in the Instance
					for (auto* it = &image[xDisplay]; it != &image[xDisplay] + (squareEnd - xDisplay); it++) {
						if (!clipInstance->clip) {
							// Arranger only clip instances created from a section clip (hold clip + turn Select) don't
							// have a clip until the pad is released. Their "clip preview" gets drawn here
							image[xDisplay] = colour.dim(4);
						}
						else {
							int32_t relativeSquarePos; // square's position relative to start of clip instance
							if (xDisplay == 0) {
								relativeSquarePos = (farLeftPos - clipInstance->pos);
							}
							else {
								relativeSquarePos = (squareEndPos[xDisplay - 1] - clipInstance->pos);
							}

							float multipleOfLoopLength = static_cast<float>(relativeSquarePos)
							                             / static_cast<float>(clipInstance->clip->loopLength());

							bool isLoopStart = std::floor(multipleOfLoopLength) == multipleOfLoopLength;

							if (isLoopStart) {
								if (clipInstance->clip->isArrangementOnlyClip()) {
									*it = (image[xDisplay] = colour.dim(2));
								}
								else {
									*it = (image[xDisplay] = colour.dim(3));
								}
							}
							else {
								if (clipInstance->clip->isArrangementOnlyClip()) {
									*it = (image[xDisplay] = colour.dim(4));
								}
								else {
									*it = (image[xDisplay] = colour.forBlur().dim(3));
								}
							}
						}
						xDisplay++;
					}

					xDisplay = squareEnd - 1;
				}
				// we haven't reached the next clipInstance yet
				else {
					image[xDisplay] = colours::black;
				}
			}
		}
		// no clipInstance
		else {
			image[xDisplay] = colours::black;
		}

		xDisplay++;
	} while (xDisplay < renderWidth);

	AudioEngine::logAction("Instrument::renderRow end");
	return true;
}

ActionResult ArrangerView::timerCallback() {
	switch (currentUIMode) {
	case UI_MODE_HOLDING_ARRANGEMENT_ROW:
		if (!pressedClipInstanceIsInValidPosition) {
			blinkOn = !blinkOn;

			uiNeedsRendering(this, 1 << yPressedEffective, 0);

			uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kFastFlashTime);
		}
		break;

	case UI_MODE_NONE:
		if (Buttons::isButtonPressed(deluge::hid::button::RECORD)) {
			currentUIMode = UI_MODE_VIEWING_RECORD_ARMING;
			PadLEDs::reassessGreyout(false);
		case UI_MODE_VIEWING_RECORD_ARMING:
			// use root UI in case this is called from performance view
			requestRendering(getRootUI(), 0, 0xFFFFFFFF);
			blinkOn = !blinkOn;
			uiTimerManager.setTimer(TimerName::UI_SPECIFIC, kFastFlashTime);
		}
		break;
	default:
		break;
	}

	return ActionResult::DEALT_WITH;
}

void ArrangerView::selectEncoderAction(int8_t offset) {

	Output* output = outputsOnScreen[yPressedEffective];

	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW) {

		actionOnDepress = false;

		if (!pressedClipInstanceIsInValidPosition) {
			return;
		}

		std::optional<InstanceView> clipInstance = pressed_instance();
		if (!clipInstance) {
			return;
		}

		// If an arrangement-only Clip, can't do anything
		if (clipInstance->clip && clipInstance->clip->section() == 255) {
			return;
		}

		// Picks next clip, scroll direction is passed by "offset"
		// Returns NULL at either end of the list of clips, which indicates the need for a white clip
		Clip* newClip = currentSong->getNextSessionClipWithOutput(offset, output, clipInstance->clip);

		// If no other Clips to switch to...
		if (newClip == clipInstance->clip) {
			return;
			// Looks like this never happens?
		}

		// Notify the arrangement that the existing clip will be removed
		if (clipInstance->clip) {
			arrangement.rowEdited(output, clipInstance->pos, clipInstance->pos + clipInstance->length,
			                      clipInstance->clip, nullptr);
		}

		int32_t newLength;

		// No newClip means this will become a white clip
		if (!newClip) {
			// which will have the same length as the original clip instance
			newLength = desiredLength;
		}

		else {
			// choosing a section clip will reset the clip instance length to the length of that section clip
			newLength = newClip->loopLength();
		}

		// Make sure it's not too long
		const std::optional<InstanceView> nextClipInstance = instance_after_pressed();
		if (nextClipInstance) {
			int32_t maxLength = nextClipInstance->pos - clipInstance->pos;

			if (newLength > maxLength) {
				newLength = maxLength;
			}
		}
		if (newLength > kMaxSequenceLength - clipInstance->pos) {
			newLength = kMaxSequenceLength - clipInstance->pos;
		}
		// log action
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::SetInstanceClip edit{track_of(*output), clipInstance->id, clip_id_of(newClip), newLength};
		(void)deluge::edits::apply(ctx, edit, kInstanceStep);
		clipInstance = pressed_instance();
		if (!clipInstance) {
			return;
		}
		// notify the arrangement that this clip instance will be added
		arrangement.rowEdited(output, clipInstance->pos, clipInstance->pos + clipInstance->length, nullptr,
		                      &*clipInstance);

		interactWithClipInstance(output, yPressedEffective, *clipInstance);

		uiNeedsRendering(this, 1 << yPressedEffective, 0);
	}

	else if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) {
		navigateThroughPresets(offset);
	}

	else if (currentUIMode == UI_MODE_NONE) {

		if (playbackHandler.playbackState) {
			if (currentPlaybackMode == &session) {
				if (session.launchEventAtSwungTickCount && session.switchToArrangementAtLaunchEvent) {
					sessionEditNumRepeatsTilLaunch(offset);
				}
			}

			else { // Arrangement playback
				if (offset < 0 && playbackHandler.stopOutputRecordingAtLoopEnd) {
					playbackHandler.stopOutputRecordingAtLoopEnd = false;
					renderDisplay();
				}
			}
		}
	}
}

void ArrangerView::modEncoderAction(int32_t whichModEncoder, int32_t offset) {

	TimelineView::modEncoderAction(whichModEncoder, offset);
}

void ArrangerView::navigateThroughPresets(int32_t offset) {
	Output* output = outputsOnScreen[yPressedEffective];
	if (output->type == OutputType::AUDIO) {
		auto ao = (AudioOutput*)output;
		deluge::edits::scrollAudioModeFor(*ao, offset);
		return;
	}

	endAudition(output);

	// Song::navigateThroughPresetsForInstrument() branches internally: MIDI/CV just re-channels the
	// existing Instrument and reads no card, so it stays synchronous.
	if (output->type == OutputType::MIDI_OUT || output->type == OutputType::CV) {
		completeNavigateThroughPresets(offset, output, yPressedEffective);
		return;
	}

	deluge::storage::PresetRequest request{
	    .consumer = deluge::storage::PresetConsumer::ArrangerNavigate,
	    .outputType = output->type,
	    .availability = Availability::INSTRUMENT_UNUSED,
	    .offset = offset,
	    .doBlink = true,
	    .yPressed = yPressedEffective,
	    .oldInstrument = (Instrument*)output,
	};
	// A dropped gesture leaves the row on the preset it already had; nothing to undo, and the next
	// encoder tick dispatches again. See PresetAcquirer::dispatch()'s doc.
	(void)deluge::gui::presetAcquirer.dispatch(request);
}

// Synth/Kit arrive here from InstrumentLoad once the acquisition has landed, with `acquired` set;
// MIDI/CV are called inline with it null.
void ArrangerView::completeNavigateThroughPresets(int32_t offset, Output* output, int32_t yPressed,
                                                  const deluge::storage::AcquireResult* acquired) {
	output = (acquired != nullptr)
	             ? currentSong->applyNavigateThroughPresets(static_cast<Instrument*>(output), *acquired)
	             : currentSong->navigateThroughPresetsForInstrument(output, offset);

	outputsOnScreen[yPressed] = output;

	view.setActiveModControllableTimelineCounter(output->getActiveClip());

	// If the user released the audition pad before this completed, exitSubModeWithoutAction() has
	// already run endAudition() and cleared currentUIMode -- nothing will ever end a note started
	// here. Same if a later press moved the audition to a different row: currentUIMode matches again,
	// but this snapshot's row is stale. Both are re-checked here, not at dispatch, because either can
	// change while the acquisition is out.
	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION && yPressedEffective == yPressed) {
		beginAudition(output);
	}
}

void ArrangerView::changeOutputType(OutputType newOutputType) {

	Output* output = outputsOnScreen[yPressedEffective];
	Instrument* oldInstrument = (Instrument*)output;
	OutputType oldOutputType = oldInstrument->type;

	if (oldOutputType == newOutputType) {
		return;
	}

	actionLogger.deleteAllLogs(); // Can't undo past this!

	endAudition(oldInstrument);

	// MIDI and CV allocate a non-audio instrument and read no card, so they stay synchronous --
	// dispatching them would defer this gesture behind a storage round-trip for nothing.
	// Only Synth/Kit reaches the directory.
	if (newOutputType == OutputType::MIDI_OUT || newOutputType == OutputType::CV) {
		completeChangeOutputType(newOutputType, oldInstrument, yPressedEffective);
		return;
	}

	deluge::storage::PresetRequest request{
	    .consumer = deluge::storage::PresetConsumer::ArrangerChangeType,
	    .outputType = newOutputType,
	    .availability = Availability::INSTRUMENT_UNUSED,
	    .yPressed = yPressedEffective,
	    .oldInstrument = oldInstrument,
	};
	// A dropped gesture leaves the row on its existing Instrument -- endAudition() above already ran,
	// which is what a released pad would have done anyway. See PresetAcquirer::dispatch()'s doc.
	(void)deluge::gui::presetAcquirer.dispatch(request);
}

// Synth/Kit arrive here from InstrumentLoad once the acquisition has landed, with `acquired` set;
// MIDI/CV are called inline with it null, and Song::changeOutputType() does its own branch on output type.
void ArrangerView::completeChangeOutputType(OutputType newOutputType, Instrument* oldInstrument, int32_t yPressed,
                                            const deluge::storage::AcquireResult* acquired) {
	Instrument* newInstrument = (acquired != nullptr) ? currentSong->applyChangeOutputType(oldInstrument, *acquired)
	                                                  : currentSong->changeOutputType(oldInstrument, newOutputType);
	if (!newInstrument) {
		return;
	}

	outputsOnScreen[yPressed] = newInstrument;

	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);
	indicator_leds::setLedState(IndicatorLED::CV, false);
	view.displayOutputName(newInstrument);
	view.setActiveModControllableTimelineCounter(newInstrument->getActiveClip());

	// See completeNavigateThroughPresets() for why both checks are needed: a release before this
	// completed already ran endAudition() and cleared currentUIMode, and a later press could have
	// moved the audition to a different row -- either way, starting a note here would never be ended.
	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION && yPressedEffective == yPressed) {
		beginAudition(newInstrument);
	}
}

void ArrangerView::changeOutputToAudio() {

	Output* oldOutput = outputsOnScreen[yPressedEffective];
	if (oldOutput->type == OutputType::AUDIO) {
		return;
	}

	if (!instances_on(*oldOutput).empty()) {
cant:
		display->displayPopup(deluge::l10n::get(
		    deluge::l10n::String::STRING_FOR_INSTRUMENTS_WITH_CLIPS_CANT_BE_TURNED_INTO_AUDIO_TRACKS));
		return;
	}

	InstrumentClip* instrumentClip = (InstrumentClip*)currentSong->getClipWithOutput(oldOutput);
	int32_t clipIndex = -1;

	if (instrumentClip) {
		if (instrumentClip->containsAnyNotes()) {
			goto cant;
		}
		if (currentSong->getClipWithOutput(oldOutput, false, instrumentClip)) {
			goto cant; // Make sure not more than 1 Clip
		}

		// replaceInstrumentClipWithAudioClip() swaps it in place in sessionClips, so it has to be in there. An
		// arrangement-only Clip isn't, and would otherwise be written to index -1.
		clipIndex = currentSong->live.clips.session_clips.getIndexForClip(instrumentClip);
		if (clipIndex == -1) {
			if (ALPHA_OR_BETA_VERSION) {
				FREEZE_WITH_ERROR("E266");
			}
			goto cant;
		}

		// We'll do some other specific stuff below
	}

	actionLogger.deleteAllLogs(); // Can't undo past this!

	endAudition(oldOutput);
	oldOutput->cutAllSound();

	AudioOutput* newOutput;
	Clip* newClip = nullptr;

	// If the old Output had a Clip that we're going to replace too...
	if (instrumentClip) {
		newClip = currentSong->replaceInstrumentClipWithAudioClip(instrumentClip, clipIndex);

		if (!newClip) {
			display->displayError(Error::INSUFFICIENT_RAM);
			return;
		}

		newOutput = (AudioOutput*)newClip->output;
		currentSong->persistentView.arrangementYScroll--;
	}

	// Or if no old Clip, we just simply make a new Output here and don't worry about Clips
	else {

		// Suss output
		newOutput = currentSong->createNewAudioOutput(oldOutput);
		if (!newOutput) {
			display->displayError(Error::INSUFFICIENT_RAM);
			return;
		}

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

		newOutput->setupWithoutActiveClip(modelStack);
	}

	outputsOnScreen[yPressedEffective] = newOutput;

	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);
	indicator_leds::setLedState(IndicatorLED::CV, false);
	view.displayOutputName(newOutput);
	view.setActiveModControllableTimelineCounter(newClip);
}

static const uint32_t horizontalEncoderScrollUIModes[] = {UI_MODE_HOLDING_ARRANGEMENT_ROW, 0};

ActionResult ArrangerView::horizontalEncoderAction(int32_t offset) {

	// Encoder button pressed...
	if (isUIModeActiveExclusively(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)) {

		if (!Buttons::isShiftButtonPressed()) {

			int32_t oldXZoom = currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];

			int32_t zoomMagnitude = -offset;

			// Constrain to zoom limits
			if (zoomMagnitude < 0) {
				if (oldXZoom <= 3) {
					return ActionResult::DEALT_WITH;
				}
				currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT] >>= 1;
			}
			else {
				if (oldXZoom >= getMaxZoom()) {
					return ActionResult::DEALT_WITH;
				}
				currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT] <<= 1;
			}

			int32_t oldScroll = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];

			int32_t newScroll;
			uint32_t newZoom = currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];

			if (arrangement.hasPlaybackActive() && doingAutoScrollNow) {
				int32_t actualCurrentPos = arrangement.getLivePos();
				int32_t howFarIn = actualCurrentPos - oldScroll;
				newScroll = actualCurrentPos - increaseMagnitude(howFarIn, zoomMagnitude);
				if (newScroll < 0) {
					newScroll = 0;
				}
			}
			else {
				newScroll = oldScroll;
			}

			int32_t screenWidth = newZoom * kDisplayWidth;
			if (newScroll > kMaxSequenceLength - screenWidth) {
				newScroll = kMaxSequenceLength - screenWidth;
			}

			newScroll = (uint32_t)(newScroll + (newZoom >> 1)) / newZoom * newZoom; // Rounding

			initiateXZoom(zoomMagnitude, newScroll, oldXZoom);
			displayZoomLevel();
		}
	}

	// Or shift presssed - extend or delete time
	else if (Buttons::isShiftButtonPressed()) {

		// Disallow while arranger playback active - we'd be battling autoscroll and stuff
		if (isNoUIModeActive()) {

			if (arrangement.hasPlaybackActive()) {
				indicator_leds::indicateAlertOnLed(IndicatorLED::PLAY);
			}
			else {

				int32_t scroll_amount = offset * currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];

				// If expanding, make sure we don't exceed length limit
				if (offset >= 0 && static_cast<int32_t>(getMaxLength()) > kMaxSequenceLength - scroll_amount) {
					return ActionResult::DEALT_WITH;
				}

				ActionType actionType =
				    (offset >= 0) ? ActionType::ARRANGEMENT_TIME_EXPAND : ActionType::ARRANGEMENT_TIME_CONTRACT;

				Action* action = actionLogger.getNewAction(actionType, ActionAddition::ALLOWED);

				if (action
				    && (action->xScrollArranger[BEFORE] != currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT]
				        || action->xZoomArranger[BEFORE]
				               != currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT])) {
					action = actionLogger.getNewAction(actionType, ActionAddition::NOT_ALLOWED);
				}

				shiftAutomationHorizontally(offset, scroll_amount, action);

				shiftClipsHorizontally(offset, scroll_amount, action);

				lastInteractedPos += scroll_amount;

				uiNeedsRendering(this, 0xFFFFFFFF, 0);
			}
		}
	}

	// Encoder button not pressed - we'll just scroll (and possibly drag a instance horizontally)
	else if (isUIModeWithinRange(horizontalEncoderScrollUIModes)) {

		actionOnDepress = false;

		// When dragging a clip instance, allow temporary negative scroll to continue leftward movement
		// but stop it once the clip instance is at 0
		bool can_drag_clip_instance = false;

		if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW)) {

			if (const std::optional<InstanceView> held = pressed_instance()) {
				int32_t xMovement = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT]
				                    - pressedClipInstanceXScrollWhenLastInValidPosition;
				int32_t dragged_clip_position = held->pos + xMovement;
				can_drag_clip_instance = (dragged_clip_position > 0);
			}
		}

		if (can_drag_clip_instance || currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] > 0 || offset > 0) {
			// Allow movement left if we are above zero when either dragging or scrolling.
			// This will always stop scrolling at zero, but dragging might let the clip instance go one
			// square below zero if it is for example at a half step offset. But it will blink and then snap back to
			// the last valid square (with the offset preserved), so that lets you know it's not exactly at zero.
			// Also allows movement right so we don't get stuck at zero. The right side limit is in the function.
			return horizontalScrollOneSquare(offset);
		}
		return ActionResult::DEALT_WITH;
	}

	return ActionResult::DEALT_WITH;
}

// This function will shift automation horizontally at a specific point in time by inserting / deleting time
void ArrangerView::shiftAutomationHorizontally(int32_t offset, int32_t scroll_amount, Action* action) {
	ParamCollectionSummary* unpatchedParamsSummary = currentSong->paramManager.getUnpatchedParamSetSummary();
	UnpatchedParamSet* unpatchedParams = (UnpatchedParamSet*)unpatchedParamsSummary->paramCollection;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithParamCollection* modelStackWithUnpatchedParams =
	    currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory)
	        ->addParamCollection(unpatchedParams, unpatchedParamsSummary);

	if (offset >= 0) {
		// No action (it couldn't be allocated) means nothing to hang the consequence on: the insert isn't undoable then
		void* consMemory =
		    (action != nullptr) ? deluge::memory::alloc_sdram(sizeof(ConsequenceArrangerParamsTimeInserted)) : nullptr;
		if (consMemory) {
			ConsequenceArrangerParamsTimeInserted* consequence = new (consMemory) ConsequenceArrangerParamsTimeInserted(
			    currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT], scroll_amount);
			action->addConsequence(consequence);
		}
		else if (action != nullptr) {
			actionLogger.note_record_failed();
		}
		unpatchedParams->insertTime(modelStackWithUnpatchedParams,
		                            currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT], scroll_amount);
	}
	else {
		if (action) {
			unpatchedParams->backUpAllAutomatedParamsToAction(action, modelStackWithUnpatchedParams);
		}
		unpatchedParams->deleteTime(modelStackWithUnpatchedParams,
		                            currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT], -scroll_amount);
	}
}

// This function will shift clips horizontally at a specific point in time by inserting / deleting time
void ArrangerView::shiftClipsHorizontally(int32_t offset, int32_t scroll_amount, Action* action) {
	const int32_t from = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	for (Output* thisOutput = currentSong->live.media.first_output; thisOutput; thisOutput = thisOutput->next) {
		const int32_t i = instances_on(*thisOutput).first_at_or_after(from);

		if (offset < 0) {
			// Contracting time: the instances it would move to before the window go (each read again after the
			// removal before it)
			for (std::optional<InstanceView> going = instance_at(*thisOutput, i);
			     going && going->pos + scroll_amount < from; going = instance_at(*thisOutput, i)) {
				deleteClipInstance(thisOutput, going->id, action);
			}
			// Then the previous instance's tail goes, only if the moved ones would eat into it. Perhaps it'd make
			// more sense to cut the tail off regardless, but pre-V4 firmware left it there, and that probably
			// helps users.
			const InstanceList instances = instances_on(*thisOutput);
			if (i > 0 && i < instances.size()) {
				const InstanceView previous = instances[i - 1];
				const int32_t max_length = instances[i].pos + scroll_amount - previous.pos;
				if (previous.length > max_length) {
					deluge::edits::ResizeInstance edit{track_of(*thisOutput), previous.id, max_length};
					(void)deluge::edits::apply(ctx, edit, action);
				}
			}
		}

		// The rest move together
		if (i < instances_on(*thisOutput).size()) {
			deluge::edits::ShiftInstances edit{track_of(*thisOutput), from, scroll_amount};
			(void)deluge::edits::apply(ctx, edit, action);
		}
	}
}

ActionResult ArrangerView::horizontalScrollOneSquare(int32_t direction) {
	actionOnDepress = false;

	uint32_t xZoom = currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];

	int32_t scroll_amount = direction * static_cast<int32_t>(xZoom);

	bool dragging_clip_instance = isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW);

	// Only apply normal scroll constraints when not dragging to allow temporary negative
	// window position so that clip instances can be dragged all the way to the start
	if (!dragging_clip_instance) {
		scroll_amount = std::max(scroll_amount, -currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT]);
	}

	// Calculate max scroll bounds
	int32_t max_scroll = static_cast<int32_t>(getMaxLength()) - 1 + static_cast<int32_t>(xZoom);
	int32_t screen_width = static_cast<int32_t>(xZoom) << kDisplayWidthMagnitude;
	max_scroll = std::clamp(max_scroll, int32_t{0}, kMaxSequenceLength - screen_width);

	int32_t new_x_scroll = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] + scroll_amount;

	// Apply maximum scroll limit
	if (new_x_scroll > max_scroll) {
		new_x_scroll = (max_scroll / static_cast<int32_t>(xZoom)) * static_cast<int32_t>(xZoom);
	}

	if (new_x_scroll != currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT]) {

		currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] = new_x_scroll;

		if (dragging_clip_instance) {
			// might have to get shifted left or right to a valid position
			putDraggedClipInstanceInNewPosition(outputsOnScreen[yPressedEffective]);
		}

		uiNeedsRendering(this, 0xFFFFFFFF, 0);
		reassessWhetherDoingAutoScroll();
	}

	// Display scroll position, but handle potential negative scroll values during dragging
	if (dragging_clip_instance && currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] < 0) {
		// It can't handle negative values, so just display the 0 position (1:1:1)
		displayNumberOfBarsAndBeats(0, kDisplayWidth, true, "");
	}
	else {
		displayScrollPos();
	}

	return ActionResult::DEALT_WITH;
}

// No need to check whether playback active before calling - we check for that here.
void ArrangerView::reassessWhetherDoingAutoScroll(int32_t pos) {

	doingAutoScrollNow = false;

	if (!currentSong->persistentView.arrangerAutoScrollModeActive || !arrangement.hasPlaybackActive()) {
		return;
	}

	if (pos == -1) {
		pos = arrangement.getLivePos();
	}
	doingAutoScrollNow = (pos >= getPosFromSquare(0) && pos < getPosFromSquare(kDisplayWidth));

	if (doingAutoScrollNow) {
		autoScrollNumSquaresBehind = getSquareFromPos(pos);
	}
}

ActionResult ArrangerView::verticalScrollOneSquare(int32_t direction) {
	if (direction >= 0) { // Up
		if (currentSong->persistentView.arrangementYScroll >= currentSong->getNumOutputs() - 1) {
			return ActionResult::DEALT_WITH;
		}
	}
	else { // Down
		if (currentSong->persistentView.arrangementYScroll <= 1 - kDisplayHeight) {
			return ActionResult::DEALT_WITH;
		}
	}

	Output* output;

	// prevent dragging clip instance vertically, since it won't work anyways
	if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW)) {
		return ActionResult::DEALT_WITH;
	}

	// If an output is selected for dragging by holding the audition pad,
	// limit scrolling to within bounds of arrangement rows
	if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION)) {
		if (yPressedEffective != yPressedActual) {
			return ActionResult::DEALT_WITH;
		}

		output = outputsOnScreen[yPressedEffective];

		if (direction >= 0) { // Up
			if (output->next == nullptr) {
				return ActionResult::DEALT_WITH;
			}
		}
		else { // Down
			if (currentSong->live.media.first_output == output) {
				return ActionResult::DEALT_WITH;
			}
		}

		actionLogger.deleteAllLogs();

		currentSong->persistentView.arrangementYScroll += direction;

		// Drag selected output against the scroll
		currentSong->moveOutput(output, direction);
	}
	else {
		currentSong->persistentView.arrangementYScroll += direction;
	}

	repopulateOutputsOnScreen();

	if (isUIModeActive(UI_MODE_VIEWING_RECORD_ARMING)) {
		PadLEDs::reassessGreyout(true);
	}

	return ActionResult::DEALT_WITH;
}

static const uint32_t verticalEncoderUIModes[] = {UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION,
                                                  UI_MODE_HOLDING_ARRANGEMENT_ROW, UI_MODE_VIEWING_RECORD_ARMING, 0};

ActionResult ArrangerView::verticalEncoderAction(int32_t offset) {

	if (Buttons::isButtonPressed(deluge::hid::button::Y_ENC)) {
		if (currentUIMode == UI_MODE_NONE) {
			currentSong->commandTranspose(offset);
		}
	}
	else if (isUIModeWithinRange(verticalEncoderUIModes)) {
		return verticalScrollOneSquare(offset);
	}

	return ActionResult::DEALT_WITH;
}

void ArrangerView::setNoSubMode() {
	// If we were dragging a clip instance left and have a negative scroll position, snap back to 0
	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW
	    && currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] < 0) {
		currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] = 0;
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}

	currentUIMode = UI_MODE_NONE;
	if (doingAutoScrollNow) {
		reassessWhetherDoingAutoScroll(); // Maybe stop auto-scrolling. But don't start.
	}
	setLedStates();
}

static const uint32_t autoScrollUIModes[] = {UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON,
                                             UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION, UI_MODE_HORIZONTAL_ZOOM,
                                             UI_MODE_STEM_EXPORT, 0};

void ArrangerView::graphicsRoutine() {
	UI* ui = getCurrentUI();

	deluge::gui::shell_host::updateCompressorLeds();

	view.potentiallyRenderAndSendVUMeter();

	sessionDisplayPotentialTempoChange(this);

	if (PadLEDs::flashCursor != FLASH_CURSOR_OFF) {

		int32_t newTickSquare;

		if (!arrangement.hasPlaybackActive() || currentUIMode == UI_MODE_EXPLODE_ANIMATION
		    || currentUIMode == UI_MODE_IMPLODE_ANIMATION || playbackHandler.ticksLeftInCountIn) {
			newTickSquare = 255;
		}
		else {
			int32_t actualCurrentPos = arrangement.getLivePos();

			// If doing auto scroll...
			if (doingAutoScrollNow && isUIModeWithinRange(autoScrollUIModes)) {

				int32_t newScrollPos = (actualCurrentPos / currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT]
				                        - autoScrollNumSquaresBehind)
				                       * currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];

				// If now is the time to scroll to a different position (usually one square)...
				if (newScrollPos != currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT]) {
					bool wasLessThanZero = (newScrollPos < 0);
					if (wasLessThanZero) {
						newScrollPos = 0;
					}

					currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] = newScrollPos;
					if (wasLessThanZero) {
						autoScrollNumSquaresBehind = getSquareFromPos(actualCurrentPos);
					}

					if (PadLEDs::flashCursor == FLASH_CURSOR_FAST) {
						PadLEDs::clearTickSquares();  // Make sure new fast flashes get sent out
						mustRedrawTickSquares = true; // Make sure this gets sent below here
					}
					if (currentUIMode != UI_MODE_HORIZONTAL_ZOOM) {
						uiNeedsRendering(ui, 0xFFFFFFFF, 0);
					}
				}
			}

			newTickSquare = getSquareFromPos(actualCurrentPos);

			if (newTickSquare < 0 || newTickSquare >= kDisplayWidth) {
				newTickSquare = 255;
				doingAutoScrollNow = false;
			}
		}

		// If tick square changed (or we decided it has to be redrawn anyway)...
		if (newTickSquare != lastTickSquare || mustRedrawTickSquares) {

			uint8_t tickSquares[kDisplayHeight];
			uint8_t colours[kDisplayHeight];

			for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
				Output* output = outputsOnScreen[yDisplay];
				tickSquares[yDisplay] =
				    (currentSong->getAnyOutputsSoloingInArrangement() && (!output || !output->soloingInArrangementMode))
				        ? 255
				        : newTickSquare;
				colours[yDisplay] =
				    (output && output->recordingInArrangement) ? 2 : (output && output->mutedInArrangementMode ? 1 : 0);

				if (arrangement.hasPlaybackActive() && currentUIMode != UI_MODE_EXPLODE_ANIMATION
				    && currentUIMode != UI_MODE_IMPLODE_ANIMATION) {

					// If linear recording to this Output, re-render it
					if (output && output->recordingInArrangement) {
						uiNeedsRendering(ui, (1 << yDisplay), 0);
					}
				}
			}

			PadLEDs::setTickSquares(tickSquares, colours);
			lastTickSquare = newTickSquare;
		}
	}

	mustRedrawTickSquares = false;
}

void ArrangerView::refresh_held_row_mod_target() {
	// currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION guarantees yPressedEffective is a
	// valid row index into outputsOnScreen (set alongside entering this mode, clamped to range) --
	// same invariant every other unguarded outputsOnScreen[yPressedEffective] access in this file
	// relies on. The row's output can still be null, so it's guarded explicitly before use.
	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION && yPressedEffective >= 0
	    && yPressedEffective < kDisplayHeight) {
		if (Output* output = outputsOnScreen[yPressedEffective]) {
			pointKnobsAtRow(*output);
		}
	}
}

static const uint32_t autoScrollPlaybackEndUIModes[] = {UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION,
                                                        UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON, 0};

void ArrangerView::autoScrollOnPlaybackEnd() {

	if (doingAutoScrollNow && isUIModeWithinRange(autoScrollPlaybackEndUIModes)
	    && !Buttons::isButtonPressed(deluge::hid::button::X_ENC)) {
		// Don't do it if they're instantly restarting playback again

		uint32_t xZoom = currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];
		int32_t newScrollPos =
		    ((uint32_t)(arrangement.playbackStartedAtPos + (xZoom >> 1)) / xZoom - autoScrollNumSquaresBehind) * xZoom;

		if (newScrollPos < 0) {
			newScrollPos = 0;
		}

		// If that actually puts us back to near where we were scrolled to when playback began (which it usually will),
		// just go back there exactly. Added in response to Michael noting that if you do an UNDO and then also stop
		// playback while recording e.g. MIDI to arranger, it scrolls backwards twice (if you have "follow" on).
		// Actually it seems that in that situation, undoing (probably due to other mechanics that get enacted) won't
		// let it take you further than 1 screen back from the play-cursor
		// - which just means that this is "extra" effective I guess.
		if (newScrollPos > xScrollWhenPlaybackStarted - (xZoom >> kDisplayWidthMagnitude)
		    || newScrollPos < xScrollWhenPlaybackStarted + (xZoom >> kDisplayWidthMagnitude)) {
			newScrollPos = xScrollWhenPlaybackStarted;
		}

		int32_t scrollDifference = newScrollPos - currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];

		if (scrollDifference) {

			// If allowed to do a nice scrolling animation...
			if (currentUIMode == UI_MODE_NONE && getCurrentUI() == this && !PadLEDs::renderingLock) {
				bool worthDoingAnimation = initiateXScroll(newScrollPos);
				if (!worthDoingAnimation) {
					goto sharpJump;
				}
			}

			// Otherwise, just jump sharply
			else {
sharpJump:
				currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] = newScrollPos;
				uiNeedsRendering(this, 0xFFFFFFFF, 0);
			}
		}
	}
}

// Returns false if too few squares to bother with animation
bool ArrangerView::initiateXScroll(int32_t newScrollPos) {
	int32_t distanceToScroll = newScrollPos - currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];
	if (distanceToScroll < 0) {
		distanceToScroll = -distanceToScroll;
	}
	int32_t squaresToScroll = distanceToScroll / currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];
	if (squaresToScroll <= 1) {
		return false;
	}
	if (squaresToScroll > kDisplayWidth) {
		squaresToScroll = kDisplayWidth;
	}
	TimelineView::initiateXScroll(newScrollPos, squaresToScroll);

	return true;
}

uint32_t ArrangerView::getMaxLength() {

	uint32_t maxEndPos = 0;
	for (Output* thisOutput = currentSong->live.media.first_output; thisOutput; thisOutput = thisOutput->next) {

		if (thisOutput->recordingInArrangement) {
			int32_t livePos = arrangement.getLivePos();
			if (livePos > 0) { // Only consider positive positions
				maxEndPos = std::max(maxEndPos, static_cast<uint32_t>(livePos));
			}
		}

		const InstanceList instances = instances_on(*thisOutput);
		if (!instances.empty()) {
			const InstanceView lastInstance = instances[instances.size() - 1];
			uint32_t endPos = static_cast<uint32_t>(lastInstance.pos + lastInstance.length);
			maxEndPos = std::max(maxEndPos, endPos);
		}
	}

	return maxEndPos;
}

uint32_t ArrangerView::getMaxZoom() {
	uint32_t max_length = getMaxLength();

	if (max_length
	    < (kDefaultArrangerZoom << currentSong->project.transport.inside_world_tick_magnitude) * kDisplayWidth) {
		return (kDefaultArrangerZoom << currentSong->project.transport.inside_world_tick_magnitude);
	}

	uint32_t this_length = kDisplayWidth * 3;
	while (this_length < max_length) {
		this_length <<= 1;
	}

	if (this_length < (kMaxSequenceLength >> 1)) {
		this_length <<= 1;
	}

	int32_t max_zoom = this_length >> kDisplayWidthMagnitude;

	return max_zoom;
}

void ArrangerView::tellMatrixDriverWhichRowsContainSomethingZoomable() {
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		PadLEDs::transitionTakingPlaceOnRow[yDisplay] =
		    (outputsOnScreen[yDisplay] && !instances_on(*outputsOnScreen[yDisplay]).empty());
	}
}

void ArrangerView::scrollFinished() {
	TimelineView::scrollFinished();
	reassessWhetherDoingAutoScroll();
}

void ArrangerView::notifyPlaybackBegun() {
	mustRedrawTickSquares = true;
	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) {
		endAudition(outputsOnScreen[yPressedEffective], true);
	}
}

bool ArrangerView::getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) {
	if (currentUIMode == UI_MODE_VIEWING_RECORD_ARMING) {
		*cols = 0xFFFFFFFD;
		*rows = 0;
		for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
			if (outputsOnScreen[yDisplay] && !outputsOnScreen[yDisplay]->armedForRecording) {
				*rows |= (1 << yDisplay);
			}
		}
		return true;
	}
	else {
		return false;
	}
}

uint32_t ArrangerView::getGreyedOutRowsNotRepresentingOutput(Output* output) {
	uint32_t rows = 0xFFFFFFFF;
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (outputsOnScreen[yDisplay] == output) {
			rows &= ~(1 << yDisplay);
			break;
		}
	}
	return rows;
}

void ArrangerView::playbackEnded() {
	if (currentPlaybackMode == &arrangement) {
		autoScrollOnPlaybackEnd();
	}

	if (getCurrentUI() == &arrangerView) { // Why do we need to check this?
		renderDisplay();
	}
}

void ArrangerView::clipNeedsReRendering(Clip* clip) {

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		Output* output = outputsOnScreen[yDisplay];
		if (output == clip->output) {
			// In a perfect world we'd see if the Clip is actually horizontally scrolled on-screen
			uiNeedsRendering(this, (1 << yDisplay), 0);
			break;
		}
	}
}

bool ArrangerView::holdingRow() const {
	return isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) || isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW);
}

Clip* ArrangerView::getClipForSelection() {
	Clip* clip = nullptr;
	// if you're in arranger view, check if you're pressing a clip or holding audition pad to control that clip
	if (const std::optional<InstanceView> touched = last_interacted_instance();
	    isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW) && touched) {
		clip = touched->clip;
	}
	else if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION)) {
		Output* output = outputsOnScreen[yPressedEffective];
		clip = currentSong->getClipWithOutput(output);
	}
	return clip;
}

void ArrangerView::requestRendering(UI* ui, uint32_t whichMainRows, uint32_t whichSideRows) {
	if (ui == &performanceView) {
		// don't re-render main pads in performance view
		uiNeedsRendering(ui, 0, whichSideRows);
	}
	else if (ui == &arrangerView) {
		uiNeedsRendering(ui, whichMainRows, whichSideRows);
	}
}
