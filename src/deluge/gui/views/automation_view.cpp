/*
 * Copyright (c) 2023 Sean Ditny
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

#include "gui/views/automation_view.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/colour/colour.h"
#include "gui/colour/palette.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/pad_shortcut_blink.h"
#include "gui/ui/rename/rename_midi_cc_ui.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_automation_glue.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation/editor_layout/mod_controllable.h"
#include "gui/views/automation/editor_layout/note.h"
#include "gui/views/instrument_clip_helpers.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "gui/views/timeline_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/encoders.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "instruments/classic/engine_params.h"
#include "io/debug/log.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/midi/midi_transpose.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/cable_model.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clear_note_row.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/delete_param_automation.h"
#include "model/edits/edit.h"
#include "model/edits/note_address_for.h"
#include "model/edits/param_address_for.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/row_stack.h"
#include "model/sample/sample.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_node.h"
#include "modulation/params/param_set.h"
#include "modulation/params/param_targets.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "storage/audio/audio_file_holder.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/flash_storage.h"
#include "storage/multi_range/multi_range.h"
#include "storage/storage_manager.h"
#include "util/cfunctions.h"
#include "util/comparison.h"
#include "util/functions.h"
#include "util/menu_entry.h"
#include "util/sound_menu_open.h"
#include <new>
#include <string.h>

using namespace deluge;

namespace params = deluge::modulation::params;
namespace note_edit = deluge::gui::ui::note_edit;
using deluge::bridge::OwnerPlugin;
using deluge::bridge::runtimePairOf;
using deluge::bridge::RuntimeParam;
using deluge::modulation::params::kNoParamID;
using deluge::modulation::params::ParamType;
using deluge::project::ParamTarget;
using deluge::project::PluginParam;

using namespace deluge::gui;

namespace {

/// @brief The row of the note a note-repeat edit acts on: the held note's (the edit wants exactly one held).
[[nodiscard]] std::optional<project::RowAddress> held_note_row() {
	const auto targets = note_edit::note_targets();
	return targets.empty() ? std::nullopt : std::optional<project::RowAddress>{targets[0].row};
}

/// @brief SHIFT and the vertical encoder: with an audition held, a kit's auditioned rows' colours (a melodic clip's
///        whole clip), once the turn is not blocked; with no UI mode, the whole clip's colour.
void shift_colour(InstrumentClip& clip, int32_t offset) {
	bool whole_clip = currentUIMode == UI_MODE_NONE;
	uint32_t rows = 0;
	if (isUIModeActive(UI_MODE_AUDITIONING)) {
		note_edit::mark_row_edited();
		if (!note_edit::turns_blocked(note_edit::Axis::VERTICAL)) {
			if (clip.output->type == OutputType::KIT) {
				rows = views::clip_shift_auditioned_row_colours(offset);
			}
			else {
				whole_clip = true;
			}
		}
	}
	if (whole_clip) {
		deluge::gui::shell_host::clip_edits().shift_colour({.clip_id = clip.id()}, offset);
		views::clip_recalculate_colours();
		rows = 0xFFFFFFFF;
	}
	if (rows != 0) {
		uiNeedsRendering(getRootUI(), rows, rows);
	}
}

} // namespace

// Set true to use the MIDI Follow shortcut layout instead of the sequential CC overview.
constexpr bool kUseMIDIFollowAutomationOverview = false;

const uint32_t auditionPadActionUIModes[] = {UI_MODE_NOTES_PRESSED,
                                             UI_MODE_AUDITIONING,
                                             UI_MODE_HORIZONTAL_SCROLL,
                                             UI_MODE_RECORD_COUNT_IN,
                                             UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON,
                                             0};

const uint32_t editPadActionUIModes[] = {UI_MODE_NOTES_PRESSED, UI_MODE_AUDITIONING, 0};

const uint32_t editPadReleaseUIModes[] = {UI_MODE_NOTES_PRESSED,
                                          UI_MODE_AUDITIONING,
                                          UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON,
                                          UI_MODE_QUANTIZE,
                                          UI_MODE_SCALE_MODE_BUTTON_PRESSED,
                                          0};

const uint32_t mutePadActionUIModes[] = {UI_MODE_NOTES_PRESSED, UI_MODE_AUDITIONING, 0};

const uint32_t verticalScrollUIModes[] = {UI_MODE_NOTES_PRESSED, UI_MODE_AUDITIONING, UI_MODE_RECORD_COUNT_IN, 0};

constexpr int32_t kNumNonGlobalParamsForAutomation = params::kSoundParamsForAutomation.size();
constexpr int32_t kNumGlobalParamsForAutomation = params::kGlobalParamsForAutomation.size();

namespace {

/// The song's selected lane on @p stack, or nullptr when the song has no selection.
ModelStackWithAutoParam* songLane(ModelStackWithThreeMainThings* stack) {
	return currentSong->selectedParam ? currentSong->getModelStackWithParam(stack, currentSong->selectedParam->target)
	                                  : nullptr;
}

/// Portamento, which a kit row's automation leaves out.
constexpr ParamTarget kPortamento =
    deluge::project::engine_target(deluge::instruments::classic::param::kPortamento.value);

/// The sound whose params @p clip's automation names: its synth, or its kit's selected sound drum; null for none.
::Sound* soundOf(Clip* clip) {
	if (clip->output->type == OutputType::SYNTH) {
		return static_cast<SoundInstrument*>(clip->output);
	}
	Drum* drum = clip->output->type == OutputType::KIT ? static_cast<Kit*>(clip->output)->selected_drum() : nullptr;
	return drum != nullptr && drum->type == DrumType::SOUND ? static_cast<SoundDrum*>(drum) : nullptr;
}

/// What @p sound's automation offers in @p target's place (automationTargetFor).
std::optional<ParamTarget> offered(const ::Sound* sound, const ParamTarget& target) {
	return automationTargetFor(sound != nullptr ? std::optional{sound->getSynthMode()} : std::nullopt, target);
}

/// The runtime param a sound's target names.
RuntimeParam soundParam(ParamTarget target) {
	return *deluge::bridge::runtimeParamOf(OwnerPlugin::INSTRUMENT, target);
}

/// The runtime param a global effectable's target names.
RuntimeParam globalParam(ParamTarget target) {
	return *deluge::bridge::runtimeParamOf(OwnerPlugin::GLOBAL_EFFECTABLE, target);
}

/// The index of a pad-grid cell's param of @p kind, or kNoParamID when the cell has none of that kind.
int32_t cellIndex(const std::optional<RuntimeParam>& cell, params::Kind kind) {
	return cell && cell->kind == kind ? cell->index : static_cast<int32_t>(kNoParamID);
}

/// The runtime param of a pad-grid cell, if the cell has one.
std::optional<RuntimeParam> cellParam(OwnerPlugin owner, const std::optional<ParamTarget>& cell) {
	return cell ? deluge::bridge::runtimeParamOf(owner, *cell) : std::nullopt;
}

} // namespace

namespace automation_view {
bool cableExists(Clip& clip, int32_t cableParamId) {
	ParamManagerForTimeline* paramManager = clip.getCurrentParamManager();
	PatchCableSet* set = paramManager != nullptr ? paramManager->getPatchCableSetAllowJibberish() : nullptr;
	if (set == nullptr) {
		return false;
	}
	PatchSource source;
	deluge::synth::CableTarget destination;
	PatchCableSet::dissectParamId(cableParamId, &destination, &source);
	// The model's list (the set's, bound to the model): an edit shows here before the player follows it
	return deluge::edits::cables::index_in(set->cableList(), source, destination).has_value();
}
} // namespace automation_view

namespace {

/// Whether @p paramID is the cable of one of a sound's grid shortcuts (vibrato, sidechain volume).
bool isShortcutCable(int32_t paramID) {
	for (const auto& column : params::kSoundParamShortcuts) {
		for (const std::optional<ParamTarget>& cell : column) {
			if (cellIndex(cellParam(OwnerPlugin::INSTRUMENT, cell), params::Kind::PatchCable) == paramID) {
				return true;
			}
		}
	}
	return false;
}

} // namespace

// shortcuts for toggling interpolation and pad selection mode
constexpr uint8_t kInterpolationShortcutX = 0;
constexpr uint8_t kInterpolationShortcutY = 6;
constexpr uint8_t kPadSelectionShortcutX = 0;
constexpr uint8_t kPadSelectionShortcutY = 7;

PLACE_SDRAM_BSS AutomationView automationView{};

AutomationView::AutomationView() {
	// initialize automation view specific variables
	interpolation = true;
	interpolationBefore = false;
	interpolationAfter = false;
	// used to set parameter shortcut blinking
	parameterShortcutBlinking = false;
	// used to set interpolation shortcut blinking
	interpolationShortcutBlinking = false;
	// used to set pad selection shortcut blinking
	padSelectionShortcutBlinking = false;
	// used to enter pad selection mode
	padSelectionOn = false;
	multiPadPressSelected = false;
	multiPadPressActive = false;
	leftPadSelectedX = kNoSelection;
	leftPadSelectedY = kNoSelection;
	rightPadSelectedX = kNoSelection;
	rightPadSelectedY = kNoSelection;
	lastPadSelectedKnobPos = kNoSelection;
	onArrangerView = false;
	onMenuView = false;
	navSysId = NAVIGATION_CLIP;

	initMIDICCShortcutsForAutomation();
	midiCCShortcutsLoaded = false;

	automationParamType = AutomationParamType::PER_SOUND;

	probabilityChanged = false;
	timeSelectKnobLastReleased = 0;
}

void AutomationView::initMIDICCShortcutsForAutomation() {
	for (int x = 0; x < kDisplayWidth; x++) {
		for (int y = 0; y < kDisplayHeight; y++) {
			midiCCShortcutsForAutomation[x][y] = automationMIDICCShortcut(midiFollow, x, y);
		}
	}
}

std::optional<ParamTarget> automationTargetFor(std::optional<SynthMode> mode, const ParamTarget& target) {
	if (!mode || target.space != deluge::project::ParamSpace::ENGINE) {
		return target;
	}
	const std::optional<deluge::plugin::ParamId> playing =
	    deluge::instruments::classic::playing_target(*mode, target.id);
	if (!playing) {
		return std::nullopt;
	}
	return ParamTarget{.space = target.space, .id = *playing};
}

uint32_t automationMIDICCShortcut(const MidiFollow& follow, int32_t x, int32_t y) {
	if (x == 14 && y == 7) {
		return CC_NUMBER_PITCH_BEND;
	}
	if (x == 15 && y == 0) {
		return CC_NUMBER_AFTERTOUCH;
	}
	if (x == 15 && y == 7) {
		return CC_NUMBER_Y_AXIS;
	}
	const std::optional<ParamTarget>& cell = params::kSoundParamShortcuts[x][y];
	std::optional<uint8_t> ccNumber = cell ? follow.ccOf(OwnerPlugin::INSTRUMENT, *cell) : std::nullopt;
	return ccNumber ? *ccNumber : kNoParamID;
}

// Fill the grid in CC order, reserving the usual X, Y and Z expression shortcuts.
uint32_t AutomationView::getMIDICCForAutomation(int32_t x, int32_t y) const {
	if (kUseMIDIFollowAutomationOverview) {
		return midiCCShortcutsForAutomation[x][y];
	}
	if (x == 14 && y == 7) {
		return CC_NUMBER_PITCH_BEND;
	}
	if (x == 15 && y == 7) {
		return CC_NUMBER_Y_AXIS;
	}
	if (x == 15 && y == 0) {
		return CC_NUMBER_AFTERTOUCH;
	}
	// Z occupies the last pad of the bottom row. X and Y are after the final CC.
	uint32_t cc = y * kDisplayWidth + x - (y > 0 ? 1 : 0);
	return cc < kNumRealCCNumbers ? cc : kNoParamID;
}

// called everytime you open up the automation view
bool AutomationView::opened() {
	initializeView();

	openedInBackground();

	focusRegained();

	return true;
}

void AutomationView::initializeView() {
	navSysId = getNavSysId();

	if (!midiCCShortcutsLoaded) {
		initMIDICCShortcutsForAutomation();
		midiCCShortcutsLoaded = true;
	}

	// grab the default setting for interpolation
	interpolation = FlashStorage::automationInterpolate;

	// re-initialize pad selection mode (so you start with the default automation editor)
	initPadSelection();

	// let the view know if we're dealing with an automation parameter or a note parameter
	setAutomationParamType();

	if (!onArrangerView) {
		// only applies to instrument clips (an audio clip has no instrument clip, so nothing here applies to it)
		InstrumentClip* clip = getCurrentInstrumentClip();
		if (clip) {
			Output* output = clip->output;
			OutputType outputType = output->type;

			// check if we for some reason, left the automation view, then switched clip types, then came back in
			// if you did that...reset the parameter selection and save the current parameter type selection
			// so we can check this again next time it happens
			if (outputType != clip->lastSelectedOutputType) {
				if (inAutomationEditor()) {
					initParameterSelection();
				}

				clip->lastSelectedOutputType = outputType;
			}

			// if we're in a kit, we want to make sure the param selected is valid for current context
			// e.g. only UNPATCHED_GLOBAL param kind's can be used with Kit Affect Entire enabled. An arp param is the
			// kit's own arp's and a drum's alike, so it leaves the setting as it is.
			if (outputType == OutputType::KIT && clip->selectedParam
			    && clip->selectedParam->target.space != deluge::project::ParamSpace::ARP
			    && clip->selectedParam->target.space != deluge::project::ParamSpace::MIDI_CC) {
				clip->affectEntire = clip->selectedParam->plugin == OwnerPlugin::GLOBAL_EFFECTABLE;
			}

			// if you're not in note editor, turn led off if it's on
			if (clip->wrapEditing) {
				indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, inNoteEditor());
			}

			// if we're in the note editor and we're in a kit,
			// check that the selected row is in sync with the selected drum
			if (inNoteEditor() && outputType == OutputType::KIT) {
				potentiallyVerticalScrollToSelectedDrum(clip, output);
			}
		}
	}
}

// Initializes some stuff to begin a new editing session
void AutomationView::focusRegained() {
	take_note_edits();
	if (onArrangerView) {
		indicator_leds::setLedState(IndicatorLED::BACK, false);
		indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
		currentSong->persistentView.affectEntire = true;
		view.focusRegained();
		view.setActiveModControllableTimelineCounter(currentSong);
	}
	else {
		ClipView::focusRegained();

		Clip* clip = getCurrentClip();
		if (clip->type == ClipType::AUDIO) {
			indicator_leds::setLedState(IndicatorLED::BACK, false);
			indicator_leds::setLedState(IndicatorLED::AFFECT_ENTIRE, true);
			view.focusRegained();
			view.setActiveModControllableTimelineCounter(clip);
		}
		else {
			// check if patch cable previously selected is still valid
			// if not we'll reset parameter selection and go back to overview
			if (runtimePairOf(clip->selectedParam).kind == params::Kind::PatchCable) {
				const bool patchCableExists =
				    automation_view::cableExists(*clip, runtimePairOf(clip->selectedParam).index);
				// a shortcut cable stays selected without its cable: the view draws its lane, and an edit makes it
				if (!patchCableExists && !isShortcutCable(runtimePairOf(clip->selectedParam).index)) {
					initParameterSelection();
				}
			}
			note_edit::set_silent(false); // Necessary?
			InstrumentClipMinder::focusRegained();
			views::clip_set_led_states();
		}
	}

	// don't reset shortcut blinking if were still in the menu
	if (getCurrentUI() == &automationView) {
		// blink timer got reset by view.focusRegained() above
		parameterShortcutBlinking = false;
		interpolationShortcutBlinking = false;
		padSelectionShortcutBlinking = false;
		note_edit::stop_blink();
		// remove patch cable blink frequencies
		padShortcutBlink.resetSources();
		// possibly restablish parameter shortcut blinking (if parameter is selected)
		blinkShortcuts();
	}
}

void AutomationView::openedInBackground() {
	take_note_edits();
	Clip* clip = getCurrentClip();

	if (!onArrangerView) {
		// used when you're in song view / arranger view / keyboard view
		//(so it knows to come back to automation view)
		clip->onAutomationClipView = true;

		if (clip->type == ClipType::INSTRUMENT) {
			((InstrumentClip*)clip)->onKeyboardScreen = false;

			views::clip_recalculate_colours();
		}
	}

	bool renderingToStore = (currentUIMode == UI_MODE_ANIMATION_FADE);

	AudioEngine::logAction("AutomationView::beginSession 2");

	if (renderingToStore) {
		renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[kDisplayHeight], &PadLEDs::occupancyMaskStore[kDisplayHeight],
		               true);
		if (onArrangerView) {
			arrangerView.renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[kDisplayHeight],
			                           &PadLEDs::occupancyMaskStore[kDisplayHeight]);
		}
		else {
			clip->renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[kDisplayHeight],
			                    &PadLEDs::occupancyMaskStore[kDisplayHeight]);
		}
	}
	else {
		uiNeedsRendering(&automationView);
	}

	// setup interpolation shortcut blinking when entering automation view from menu
	if (onMenuView && interpolation) {
		blinkInterpolationShortcut();
	}
}

// used for the play cursor
void AutomationView::graphicsRoutine() {
	if (onArrangerView) {
		arrangerView.graphicsRoutine();
	}
	else {
		if (getCurrentClip()->type == ClipType::AUDIO) {
			audioClipGraphicsRoutine();
		}
		else {
			views::clip_graphics_routine();
		}
	}
	// if we changed probability, then a pop-up may be currently stuck on display
	// if more than half a second has past since last knob turn, cancel the pop-up
	if (probabilityChanged
	    && ((uint32_t)(AudioEngine::audioSampleTimer - timeSelectKnobLastReleased) >= (kSampleRate / 2))) {
		display->cancelPopup();
		probabilityChanged = false;
	}
}

// used to return whether Automation View is in the AUTOMATION_ARRANGER_VIEW UI Type, AUTOMATION_INSTRUMENT_CLIP_VIEW or
// AUTOMATION_AUDIO_CLIP_VIEW UI Type
UIType AutomationView::getUIContextType() {
	if (onArrangerView) {
		return UIType::ARRANGER;
	}
	else {
		if (getCurrentClip()->type == ClipType::AUDIO) {
			return UIType::AUDIO_CLIP;
		}
		else {
			return UIType::INSTRUMENT_CLIP;
		}
	}
}

// rendering
bool AutomationView::possiblyRefreshAutomationEditorGrid(Clip* clip, params::Kind paramKind, int32_t paramID) {
	bool doRefreshGrid = false;
	if (clip && !automationView.onArrangerView) {
		if ((runtimePairOf(clip->selectedParam).index == paramID)
		    && (runtimePairOf(clip->selectedParam).kind == paramKind)) {
			doRefreshGrid = true;
		}
	}
	else if (automationView.onArrangerView) {
		if ((runtimePairOf(currentSong->selectedParam).index == paramID)
		    && (runtimePairOf(currentSong->selectedParam).kind == paramKind)) {
			doRefreshGrid = true;
		}
	}
	if (doRefreshGrid) {
		uiNeedsRendering(&automationView);
		return true;
	}
	return false;
}

// called whenever you call uiNeedsRendering(&automationView) somewhere else
// used to render automation overview, automation editor
// used to setup the shortcut blinking
bool AutomationView::renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) {

	if (!image) {
		return true;
	}

	if (!occupancyMask) {
		return true;
	}

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return true;
	}

	PadLEDs::renderingLock = true;

	Clip* clip = getCurrentClip();
	if (!onArrangerView && clip->type == ClipType::INSTRUMENT) {
		views::clip_recalculate_colours();
	}

	// erase current occupancy mask as it will be refreshed
	memset(occupancyMask, 0, sizeof(uint8_t) * kDisplayHeight * (kDisplayWidth + kSideBarWidth));

	performActualRender(image, occupancyMask, currentSong->persistentView.xScroll[navSysId],
	                    currentSong->persistentView.xZoom[navSysId], kDisplayWidth, kDisplayWidth + kSideBarWidth,
	                    drawUndefinedArea);

	PadLEDs::renderingLock = false;

	return true;
}

// determines whether you should render the automation editor, automation overview or just render some love <3
void AutomationView::performActualRender(RGB image[][kDisplayWidth + kSideBarWidth],
                                         uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t xScroll,
                                         uint32_t xZoom, int32_t renderWidth, int32_t imageWidth,
                                         bool drawUndefinedArea) {

	Clip* clip = getCurrentClip();
	Output* output = clip->output;
	OutputType outputType = output->type;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = nullptr;
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings = nullptr;
	ModelStackWithAutoParam* modelStackWithParam = nullptr;
	ModelStackWithNoteRow* modelStackWithNoteRow = nullptr;
	int32_t effectiveLength = 0;
	SquareInfo rowSquareInfo[kDisplayWidth];

	if (onArrangerView) {
		modelStackWithThreeMainThings = currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
		modelStackWithParam = songLane(modelStackWithThreeMainThings);
	}
	else {
		modelStackWithTimelineCounter = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		modelStackWithParam = getModelStackWithParamForClip(modelStackWithTimelineCounter, clip, false);
		if (inNoteEditor()) {
			modelStackWithNoteRow = ((InstrumentClip*)clip)
			                            ->getNoteRowOnScreen(views::clip_selected_row_y(),
			                                                 modelStackWithTimelineCounter); // don't create
			effectiveLength = modelStackWithNoteRow->getLoopLength();
			if (modelStackWithNoteRow->getNoteRowAllowNull()) {
				NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();
				noteRow->getRowSquareInfo(effectiveLength, rowSquareInfo);
			}
		}
	}

	if (!inNoteEditor()) {
		effectiveLength = getEffectiveLength(modelStackWithTimelineCounter);
	}

	params::Kind kind = params::Kind::None;
	bool isBipolar = false;

	// if we have a valid model stack with param
	// get the param Kind and param bipolar status
	// so that it can be passed through the automation editor rendering
	// calls below
	if (modelStackWithParam && (modelStackWithParam->autoParam || laneAwaitsCable(modelStackWithParam))) {
		kind = modelStackWithParam->paramCollection->getParamKind();
		isBipolar = deluge::modulation::params::isParamBipolar(kind, modelStackWithParam->paramId);
	}

	for (int32_t xDisplay = 0; xDisplay < kDisplayWidth; xDisplay++) {
		// only render if:
		// you're on arranger view
		// you're not in a CV clip type
		// you're not in a kit where you haven't selected a drum and you haven't selected affect entire either
		// you're not in a kit where no sound drum has been selected and you're not editing velocity
		// you're in a kit where midi or CV sound drum has been selected and you're editing velocity
		if (onArrangerView
		    || !(outputType == OutputType::KIT && !getAffectEntire() && !((Kit*)output)->selected_drum())) {
			bool isMIDICVDrum = false;
			if (outputType == OutputType::KIT && !getAffectEntire()) {
				isMIDICVDrum = (((Kit*)output)->selected_drum()
				                && ((((Kit*)output)->selected_drum()->type == DrumType::MIDI)
				                    || (((Kit*)output)->selected_drum()->type == DrumType::GATE)));
			}

			// if parameter has been selected, show Automation Editor
			if (inAutomationEditor() && !isMIDICVDrum) {
				automationEditorLayoutModControllable.renderAutomationEditor(
				    modelStackWithParam, clip, image, occupancyMask, renderWidth, xScroll, xZoom, effectiveLength,
				    xDisplay, drawUndefinedArea, kind, isBipolar);
			}

			// if note parameter has been selected, show Note Editor
			else if (inNoteEditor()) {
				automationEditorLayoutNote.renderNoteEditor(modelStackWithNoteRow, (InstrumentClip*)clip, image,
				                                            occupancyMask, renderWidth, xScroll, xZoom, effectiveLength,
				                                            xDisplay, drawUndefinedArea, rowSquareInfo[xDisplay]);
			}

			// if not editing a parameter, show Automation Overview
			else {
				renderAutomationOverview(modelStackWithTimelineCounter, modelStackWithThreeMainThings, clip, outputType,
				                         image, occupancyMask, xDisplay, isMIDICVDrum);
			}
		}
		else {
			PadLEDs::clearColumnWithoutSending(xDisplay);
		}
	}
}

// renders automation overview
void AutomationView::renderAutomationOverview(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                              ModelStackWithThreeMainThings* modelStackWithThreeMainThings, Clip* clip,
                                              OutputType outputType, RGB image[][kDisplayWidth + kSideBarWidth],
                                              uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t xDisplay,
                                              bool isMIDICVDrum) {
	bool singleSoundDrum = (outputType == OutputType::KIT && !getAffectEntire()) && !isMIDICVDrum;
	bool affectEntireKit = (outputType == OutputType::KIT && getAffectEntire());
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {

		RGB& pixel = image[yDisplay][xDisplay];

		if (!isMIDICVDrum) {
			ModelStackWithAutoParam* modelStackWithParam = nullptr;

			if (!onArrangerView && (outputType == OutputType::SYNTH || singleSoundDrum)) {
				if (const std::optional<ParamTarget>& cell = params::kSoundParamShortcuts[xDisplay][yDisplay]) {
					// don't make portamento available for automation in kit rows, nor a parked engine's params
					const std::optional<ParamTarget> target = offered(soundOf(clip), *cell);
					if (((outputType == OutputType::KIT) && (*cell == kPortamento)) || !target) {
						pixel = colours::black; // erase pad
						continue;
					}
					modelStackWithParam =
					    laneFor(modelStackWithTimelineCounter, clip, OwnerPlugin::INSTRUMENT, *target);
				}
				// expression params, so sounds or midi/cv, or a single drum
				else if (std::optional<ParamTarget> expression = params::expressionShortcut(xDisplay, yDisplay)) {
					modelStackWithParam =
					    laneFor(modelStackWithTimelineCounter, clip, OwnerPlugin::INSTRUMENT, *expression);
				}
			}

			else if ((onArrangerView || (outputType == OutputType::AUDIO) || affectEntireKit)) {
				if (const std::optional<ParamTarget>& cell = params::kGlobalParamShortcuts[xDisplay][yDisplay]) {
					const RuntimeParam cellParam = globalParam(*cell);
					const int32_t paramID = cellParam.index;
					const bool isArp = cellParam.kind == params::Kind::Arp;
					if (onArrangerView) {
						// don't make pitch adjust, sidechain or the arp available for automation in arranger
						if ((paramID == params::UNPATCHED_PITCH_ADJUST)
						    || (paramID == params::UNPATCHED_SIDECHAIN_SHAPE)
						    || (paramID == params::UNPATCHED_SIDECHAIN_VOLUME) || isArp) {
							pixel = colours::black; // erase pad
							continue;
						}
						modelStackWithParam = currentSong->getModelStackWithParam(modelStackWithThreeMainThings, *cell);
					}
					else {
						if (outputType == OutputType::AUDIO && isArp) {
							pixel = colours::black; // erase pad
							continue;
						}
						modelStackWithParam =
						    laneFor(modelStackWithTimelineCounter, clip, OwnerPlugin::GLOBAL_EFFECTABLE, *cell);
					}
				}
			}

			else if (outputType == OutputType::MIDI_OUT) {
				if (getMIDICCForAutomation(xDisplay, yDisplay) != kNoParamID) {
					modelStackWithParam = getModelStackWithParamForClip(modelStackWithTimelineCounter, clip, false,
					                                                    getMIDICCForAutomation(xDisplay, yDisplay));
				}
			}
			else if (outputType == OutputType::CV) {
				if (std::optional<ParamTarget> expression = params::expressionShortcut(xDisplay, yDisplay)) {
					modelStackWithParam =
					    laneFor(modelStackWithTimelineCounter, clip, OwnerPlugin::INSTRUMENT, *expression);
				}
			}

			if (modelStackWithParam && modelStackWithParam->autoParam) {
				// highlight pad white if the parameter it represents is currently automated
				if (modelStackWithParam->autoParam->isAutomated(*modelStackWithParam->doc())) {
					pixel = {
					    .r = 130,
					    .g = 120,
					    .b = 130,
					};
				}

				else if (!onArrangerView && outputType == OutputType::MIDI_OUT && !kUseMIDIFollowAutomationOverview
				         && getMIDICCForAutomation(xDisplay, yDisplay) < kNumRealCCNumbers) {
					// Restore the original overview's green-to-red CC gradient.
					uint32_t cc = getMIDICCForAutomation(xDisplay, yDisplay);
					uint8_t colourOffset = (cc * 51) / (kNumRealCCNumbers - 1);
					pixel = {.r = static_cast<uint8_t>(2 + colourOffset),
					         .g = static_cast<uint8_t>(53 - colourOffset),
					         .b = 2};
				}
				else {
					pixel = colours::grey;
				}

				occupancyMask[yDisplay][xDisplay] = 64;
			}
			// a shortcut cable that does not exist yet is offered as an unautomated param, as `main` (which makes the
			// cable on sight) shows it
			else if (laneAwaitsCable(modelStackWithParam)) {
				pixel = colours::grey;
				occupancyMask[yDisplay][xDisplay] = 64;
			}
			else {
				pixel = colours::black; // erase pad
			}
		}
		else {
			pixel = colours::black; // erase pad
		}
	}
}

// occupancyMask now optional
void AutomationView::renderUndefinedArea(int32_t xScroll, uint32_t xZoom, int32_t lengthToDisplay,
                                         RGB image[][kDisplayWidth + kSideBarWidth],
                                         uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t imageWidth,
                                         TimelineView* timelineView, bool tripletsOnHere, int32_t xDisplay) {
	// If the visible pane extends beyond the end of the Clip, draw it as grey
	int32_t greyStart = timelineView->getSquareFromPos(lengthToDisplay - 1, nullptr, xScroll, xZoom) + 1;

	if (greyStart < 0) {
		greyStart = 0; // This actually happened in a song of Marek's, due to another bug, but best to check
		               // for this
	}

	if (greyStart <= xDisplay) {
		for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
			image[yDisplay][xDisplay] = colours::grey;
			occupancyMask[yDisplay][xDisplay] = 64;
		}
	}

	if (tripletsOnHere && timelineView->supportsTriplets()) {
		for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
			if (!timelineView->isSquareDefined(xDisplay, xScroll, xZoom)) {
				image[yDisplay][xDisplay] = colours::grey;

				if (occupancyMask) {
					occupancyMask[yDisplay][xDisplay] = 64;
				}
			}
		}
	}
}

// defers to arranger, audio clip or instrument clip sidebar render functions
// depending on the active clip
bool AutomationView::renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (onArrangerView) {
		return arrangerView.renderSidebar(whichRows, image, occupancyMask);
	}
	else {
		return getCurrentClip()->renderSidebar(whichRows, image, occupancyMask);
	}
}

void AutomationView::clipNeedsReRendering(Clip* clip) {
	// When on the arranger's automation, we're not displaying a Clip at all.
	if (!onArrangerView && clip == getCurrentClip()) {
		uiNeedsRendering(this);
	}
}

/*render's what is displayed on OLED or 7SEG screens when in Automation View

On Automation Overview:

- on OLED it renders "Automation Overview"
- on 7Seg it renders AUTO

On Automation Editor:

- on OLED it renders Parameter Name, Automation Status and Parameter Value (for selected Pad or the
current value for the Parameter for the last selected Mod Position)
- on 7SEG it renders Parameter name if no pad is selected or mod encoder is turned. If selecting pad it
displays the pads value for as long as you hold the pad. if turning mod encoder, it displays value while
turning mod encoder. after value displaying is finished, it displays scrolling parameter name again.

This function replaces the two functions that were previously called:

DisplayParameterValue
DisplayParameterName */

void AutomationView::renderDisplay(int32_t knobPosLeft, int32_t knobPosRight, bool modEncoderAction) {
	// don't refresh display if we're not current in the automation view UI
	// (e.g. if you're editing automation while in the menu)
	if (getCurrentUI() != &automationView) {
		return;
	}

	Clip* clip = getCurrentClip();
	Output* output = clip->output;
	OutputType outputType = output->type;

	// if you're not in a MIDI instrument clip, convert the knobPos to the same range as the menu (0-50)
	if (inAutomationEditor() && (onArrangerView || outputType != OutputType::MIDI_OUT)) {
		params::Kind lastSelectedParamKind = params::Kind::None;
		int32_t lastSelectedParamID = params::kNoParamID;
		if (onArrangerView) {
			lastSelectedParamKind = runtimePairOf(currentSong->selectedParam).kind;
			lastSelectedParamID = runtimePairOf(currentSong->selectedParam).index;
		}
		else {
			lastSelectedParamKind = runtimePairOf(clip->selectedParam).kind;
			lastSelectedParamID = runtimePairOf(clip->selectedParam).index;
		}
		if (knobPosLeft != kNoSelection) {
			knobPosLeft = view.calculateKnobPosForDisplay(lastSelectedParamKind, lastSelectedParamID, knobPosLeft);
		}
		if (knobPosRight != kNoSelection) {
			knobPosRight = view.calculateKnobPosForDisplay(lastSelectedParamKind, lastSelectedParamID, knobPosRight);
		}
	}

	deluge::hid::display::oled_canvas::Canvas& canvas = hid::display::OLED::main;
	hid::display::OLED::clearMainImage();

	if (onAutomationOverview()) {
		renderAutomationOverviewDisplay(canvas, output, outputType);
	}
	else {
		if (inAutomationEditor()) {
			automationEditorLayoutModControllable.renderAutomationEditorDisplay(canvas, clip, outputType, knobPosLeft,
			                                                                    knobPosRight);
		}
		else {
			automationEditorLayoutNote.renderNoteEditorDisplay(canvas, (InstrumentClip*)clip, outputType, knobPosLeft,
			                                                   knobPosRight);
		}
	}

	deluge::hid::display::OLED::markChanged();
}

void AutomationView::renderAutomationOverviewDisplay(deluge::hid::display::oled_canvas::Canvas& canvas, Output* output,
                                                     OutputType outputType) {
	// align string to vertically to the centre of the display
#if OLED_MAIN_HEIGHT_PIXELS == 64
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 24;
#else
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 15;
#endif

	// display Automation Overview
	char const* overviewText;
	if (!onArrangerView && (outputType == OutputType::KIT && !getAffectEntire() && !((Kit*)output)->selected_drum())) {
		overviewText = l10n::get(l10n::String::STRING_FOR_SELECT_A_ROW_OR_AFFECT_ENTIRE);
		deluge::hid::display::OLED::drawPermanentPopupLookingText(overviewText);
	}
	else {
		overviewText = l10n::get(l10n::String::STRING_FOR_AUTOMATION_OVERVIEW);
		canvas.drawStringCentred(overviewText, yPos, kTextSpacingX, kTextSpacingY);
	}
}

// adjust the LED meters and update the display

/*updated function for displaying automation when playback is enabled (called from ui_timer_manager).
Also used internally in the automation instrument clip view for updating the display and led
indicators.*/

void AutomationView::displayAutomation(bool padSelected, bool updateDisplay) {
	if ((!padSelectionOn && !isUIModeActive(UI_MODE_NOTES_PRESSED)) || padSelected) {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];

		ModelStackWithAutoParam* modelStackWithParam = nullptr;

		if (onArrangerView) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);

			modelStackWithParam = songLane(modelStackWithThreeMainThings);
		}
		else {
			ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

			Clip* clip = getCurrentClip();

			modelStackWithParam = getModelStackWithParamForClip(modelStack, clip, false);
		}

		if (modelStackWithParam && modelStackWithParam->autoParam) {

			if (modelStackWithParam->getTimelineCounter() == view.knobTimelineCounter()) {

				int32_t knobPos = getAutomationParameterKnobPos(modelStackWithParam, view.modPos()) + kKnobPosOffset;

				bool displayValue = updateDisplay;

				// update value on the screen when playing back automation
				// don't update value displayed if there's no automation unless instructed to update display
				// don't update value displayed when playback is stopped
				if (displayValue) {
					renderDisplay(knobPos);
				}
				// on 7SEG re-render parameter name under certain circumstances
				// e.g. when entering pad selection mode, when stopping playback
				else {
					renderDisplay();
				}

				setAutomationKnobIndicatorLevels(modelStackWithParam, knobPos, knobPos);
			}
		}
	}
}

// button action

ActionResult AutomationView::buttonAction(hid::Button b, bool on) {
	using namespace hid::button;

	// Sean todo: need to refactor this to handle different automation view types more cleanly and safely

	Clip* clip = getCurrentClip();
	bool isAudioClip = clip->type == ClipType::AUDIO;

	// these button actions are not used in the arranger or audio clip automation view
	// (in arranger view the current clip is just whichever clip was last entered, so don't act on it)
	if (onArrangerView || isAudioClip) {
		if (b == SCALE_MODE || b == KIT || b == SYNTH || b == MIDI || b == CV) {
			return ActionResult::DEALT_WITH;
		}
		// audio clips have no keyboard view (keyboard in arranger goes to performance view)
		if (b == KEYBOARD && !onArrangerView) {
			return ActionResult::DEALT_WITH;
		}
	}

	OutputType outputType = clip->output->type;

	// Scale mode button
	if (b == SCALE_MODE) {
		return views::clip_scale_button(on);
	}

	// Song view button
	else if (b == SESSION_VIEW) {
		handleSessionButtonAction(clip, on);
	}

	// Keyboard button
	else if (b == KEYBOARD) {
		handleKeyboardButtonAction(on);
	}

	// Clip button - exit mode
	// if you're holding shift or holding an audition pad while pressed clip, don't exit out of
	// automation view reset parameter selection and short blinking instead
	else if (b == CLIP_VIEW) {
		handleClipButtonAction(on, isAudioClip);
	}

	// Auto scrolling
	// Or Cross Screen Note Editing in Note Editor
	// Does not currently work for Automation
	else if (b == CROSS_SCREEN_EDIT) {
		// toggle auto scroll or cross screen editing
		if (onArrangerView || inNoteEditor()) {
			handleCrossScreenButtonAction(on);
		}
		// don't toggle for automation editing
		else {
			return ActionResult::DEALT_WITH;
		}
	}

	// when switching clip type, reset parameter selection and shortcut blinking
	else if (b == KIT) {
		handleKitButtonAction(outputType, on);
	}

	// when switching clip type, reset parameter selection and shortcut blinking
	else if (b == SYNTH && currentUIMode != UI_MODE_HOLDING_SAVE_BUTTON
	         && currentUIMode != UI_MODE_HOLDING_LOAD_BUTTON) {
		handleSynthButtonAction(outputType, on);
	}

	// when switching clip type, reset parameter selection and shortcut blinking
	else if (b == MIDI) {
		handleMidiButtonAction(outputType, on);
	}

	// when switching clip type, reset parameter selection and shortcut blinking
	else if (b == CV) {
		handleCVButtonAction(outputType, on);
	}

	// Horizontal encoder button
	// Not relevant for arranger view
	else if (b == X_ENC) {
		if (handleHorizontalEncoderButtonAction(on, isAudioClip)) {
			goto passToOthers;
		}
	}

	// if holding horizontal encoder button down and pressing back clear automation
	// if you're on automation overview, clear all automation
	// if you're in the automation editor, clear the automation for the parameter in focus
	else if (b == BACK && currentUIMode == UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON) {
		if (handleBackAndHorizontalEncoderButtonComboAction(clip, on)) {
			goto passToOthers;
		}
	}

	// Vertical encoder button
	// Not relevant for audio clip
	else if (b == Y_ENC && !isAudioClip) {
		handleVerticalEncoderButtonAction(on);
	}

	// Select encoder
	// if you're not pressing shift and press down on the select encoder, enter sound menu
	else if (!Buttons::isShiftButtonPressed() && b == SELECT_ENC) {
		handleSelectEncoderButtonAction(on);
	}

	else {
passToOthers:
		// if you're entering settings menu
		if (on && (b == SELECT_ENC) && Buttons::isShiftButtonPressed()) {
			if (padSelectionOn) {
				initPadSelection();
			}
		}

		uiNeedsRendering(&automationView);

		ActionResult result;
		if (onArrangerView) {
			result = TimelineView::buttonAction(b, on);
		}
		else if (isAudioClip) {
			result = ClipMinder::buttonAction(b, on);
		}
		else {
			result = InstrumentClipMinder::buttonAction(b, on);
		}
		if (result == ActionResult::NOT_DEALT_WITH) {
			result = ClipView::buttonAction(b, on);
		}

		// when you press affect entire, the parameter selection needs to reset
		// do this here because affect entire state may have just changed
		if (on && b == AFFECT_ENTIRE) {
			// Overview releases use physical pad rows, not the note rows stored by Velocity Editor.
			if (inNoteEditor()) {
				views::clip_end_all_edit_pad_presses();
			}
			initParameterSelection();
			blinkShortcuts();
		}

		return result;
	}

	if (on && (b != KEYBOARD && b != CLIP_VIEW && b != SESSION_VIEW)) {
		uiNeedsRendering(&automationView);
	}

	return ActionResult::DEALT_WITH;
}

// called by button action if b == SESSION_VIEW
void AutomationView::handleSessionButtonAction(Clip* clip, bool on) {
	// if shift is pressed, go back to automation overview
	if (on && Buttons::isShiftButtonPressed()) {
		// Note edits store the selected note row, not the physical pad row used by overview releases.
		// End them while leaving the editor, before discarding that context.
		if (inNoteEditor()) {
			views::clip_end_all_edit_pad_presses();
		}
		initParameterSelection();
		blinkShortcuts();
		uiNeedsRendering(&automationView);
	}
	// go back to song / arranger view
	else if (on && (currentUIMode == UI_MODE_NONE || (currentUIMode == UI_MODE_NOTES_PRESSED && padSelectionOn))) {
		if (padSelectionOn) {
			// Song / Arranger View cannot release the automation editor's held pads.
			endAutomationEditPadPresses();
			initPadSelection();
		}
		// automation arranger view transitioning back to arranger view
		if (onArrangerView) {
			changeRootUI(&arrangerView);
		}
		// automation clip view transitioning back to arranger or session view
		else {
			ClipMinder::transitionToArrangerOrSession();
		}
		resetShortcutBlinking();
	}
}

// called by button action if b == KEYBOARD
void AutomationView::handleKeyboardButtonAction(bool on) {
	if (on && (currentUIMode == UI_MODE_NONE || (currentUIMode == UI_MODE_NOTES_PRESSED && padSelectionOn))) {
		if (padSelectionOn) {
			// Keyboard / Performance View cannot release the automation editor's held pads.
			endAutomationEditPadPresses();
			initPadSelection();
		}
		if (onArrangerView) {
			performanceViewOpenedByKeyboard();
			changeRootUI(&performanceView);
		}
		else {
			changeRootUI(&keyboardScreen);
		}
		// reset blinking if you're leaving automation view for keyboard view
		// blinking will be reset when you come back
		resetShortcutBlinking();
	}
}

// called by button action if b == CLIP_VIEW
void AutomationView::handleClipButtonAction(bool on, bool isAudioClip) {
	// if audition pad or shift is pressed, go back to automation overview
	if (on && (currentUIMode == UI_MODE_AUDITIONING || Buttons::isShiftButtonPressed())) {
		// Note edits store the selected note row, not the physical pad row used by overview releases.
		// End them while leaving the editor, before discarding that context.
		if (inNoteEditor()) {
			views::clip_end_all_edit_pad_presses();
		}
		initParameterSelection();
		blinkShortcuts();
		uiNeedsRendering(&automationView);
	}
	// go back to arranger view or clip view
	else if (on && (currentUIMode == UI_MODE_NONE || (currentUIMode == UI_MODE_NOTES_PRESSED && padSelectionOn))) {
		if (padSelectionOn) {
			endAutomationEditPadPresses();
			initPadSelection();
		}
		// automation arranger view transitioning back to arranger view
		if (onArrangerView) {
			changeRootUI(&arrangerView);
		}
		// automation audio clip view transitioning back to audio clip view
		else if (isAudioClip) {
			changeRootUI(&audioClipView);
		}
		// automation instrument clip view transitioning back to instrument clip view
		else {
			deluge::gui::shell_host::open_instrument_clip();
		}
		resetShortcutBlinking();
	}
}

// call by button action if b == CROSS_SCREEN_EDIT
void AutomationView::handleCrossScreenButtonAction(bool on) {
	if (!on && currentUIMode == UI_MODE_NONE) {
		// if another button wasn't pressed while cross screen was held
		if (Buttons::considerCrossScreenReleaseForCrossScreenMode) {
			if (onArrangerView) {
				deluge::gui::shell_host::set_arrangement_follow_mode(
				    !currentSong->persistentView.arrangerAutoScrollModeActive);
			}
			else {
				InstrumentClip* clip = getCurrentInstrumentClip();
				if (clip) {
					if (clip->wrapEditing) {
						clip->wrapEditing = false;
					}
					else {
						clip->wrapEditLevel = currentSong->persistentView.xZoom[NAVIGATION_CLIP] * kDisplayWidth;
						// Ensure that there are actually multiple screens to edit across
						if (clip->wrapEditLevel < clip->loopLength()) {
							clip->wrapEditing = true;
						}
						// If in we're in the note editor, we can check if the note row has multiple screens
						else if (inNoteEditor()) {
							alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
							ModelStackWithTimelineCounter* modelStack =
							    currentSong->setupModelStackWithCurrentClip(modelStackMemory);
							ModelStackWithNoteRow* modelStackWithNoteRow =
							    clip->getNoteRowOnScreen(views::clip_selected_row_y(),
							                             modelStack); // don't create
							if (clip->wrapEditLevel < modelStackWithNoteRow->getLoopLength()) {
								clip->wrapEditing = true;
							}
						}
					}

					setLedStates();
				}
			}
		}
	}
}

// called by button action if b == KIT
void AutomationView::handleKitButtonAction(OutputType outputType, bool on) {
	if (on && (currentUIMode == UI_MODE_NONE || (currentUIMode == UI_MODE_NOTES_PRESSED && padSelectionOn))) {
		// if you're going to create a new instrument or change output type,
		// reset selection
		initParameterSelection();
		blinkShortcuts();

		views::clip_instrument_change(OutputType::KIT);
	}
}

// called by button action if b == SYNTH
void AutomationView::handleSynthButtonAction(OutputType outputType, bool on) {
	if (on && (currentUIMode == UI_MODE_NONE || (currentUIMode == UI_MODE_NOTES_PRESSED && padSelectionOn))) {
		// if you're going to create a new instrument or change output type,
		// reset selection
		initParameterSelection();
		blinkShortcuts();

		views::clip_instrument_change(OutputType::SYNTH);
	}
}

// called by button action if b == MIDI
void AutomationView::handleMidiButtonAction(OutputType outputType, bool on) {
	if (on && (currentUIMode == UI_MODE_NONE || (currentUIMode == UI_MODE_NOTES_PRESSED && padSelectionOn))) {
		// if you're going to change output type,
		// reset selection
		initParameterSelection();
		blinkShortcuts();

		views::clip_change_output_type(OutputType::MIDI_OUT);
	}
}

// called by button action if b == CV
void AutomationView::handleCVButtonAction(OutputType outputType, bool on) {
	if (on && (currentUIMode == UI_MODE_NONE || (currentUIMode == UI_MODE_NOTES_PRESSED && padSelectionOn))) {
		// if you're going to change output type,
		// reset selection
		initParameterSelection();
		blinkShortcuts();

		views::clip_change_output_type(OutputType::CV);
	}
}
// called by button action if b == X_ENC
bool AutomationView::handleHorizontalEncoderButtonAction(bool on, bool isAudioClip) {
	// Always let TimelineView clear the held-encoder mode, regardless of shortcut modifiers.
	if (!on) {
		if (isUIModeActive(UI_MODE_AUDITIONING)) {
			note_edit::horizontal_released();
		}
		return true;
	}

	// copy / paste automation (same shortcut used for notes)
	if (Buttons::isButtonPressed(deluge::hid::button::LEARN)) {
		if (inAutomationEditor()) {
			Clip* clip = getCurrentClip();
			OutputType outputType = clip->output->type;

			// Shift pastes into the lane, which may need its cable; otherwise this copies from it.
			const bool pasting = Buttons::isShiftButtonPressed();
			alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = nullptr;
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings = nullptr;
			ModelStackWithAutoParam* modelStackWithParam = nullptr;

			if (onArrangerView) {
				modelStackWithThreeMainThings = currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
				modelStackWithParam = songLane(modelStackWithThreeMainThings);
			}
			else {
				modelStackWithTimelineCounter = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
				modelStackWithParam = getModelStackWithParamForClip(modelStackWithTimelineCounter, clip, pasting);
			}
			int32_t effectiveLength = getEffectiveLength(modelStackWithTimelineCounter);

			int32_t xScroll = currentSong->persistentView.xScroll[navSysId];
			int32_t xZoom = currentSong->persistentView.xZoom[navSysId];

			if (pasting) {
				// paste within Automation Editor
				automationEditorLayoutModControllable.pasteAutomation(modelStackWithParam, clip, effectiveLength,
				                                                      xScroll, xZoom);
			}
			else {
				// copy within Automation Editor
				automationEditorLayoutModControllable.copyAutomation(modelStackWithParam, clip, xScroll, xZoom);
			}
		}
		return false;
	}
	else if (onArrangerView) {
		return true;
	}
	else if (isAudioClip) {
		// removing time stretching by re-calculating clip length based on length of audio sample
		if (on && Buttons::isButtonPressed(deluge::hid::button::Y_ENC) && currentUIMode == UI_MODE_NONE) {
			setAudioClipLengthToSampleLength(*static_cast<AudioClip*>(getCurrentClip()));
			return false;
		}
		// if shift is pressed then we're resizing the clip without time stretching
		else if (Buttons::isShiftButtonPressed()) {
			return false;
		}
		return true;
	}
	// If user wants to "multiply" Clip contents
	else if (on && Buttons::isShiftButtonPressed() && !isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)
	         && !onAutomationOverview()) {
		if (isNoUIModeActive()) {
			// Zoom to max if we weren't already there...
			if (!zoomToMax()) {
				// Or if we didn't need to do that, double Clip length
				(void)deluge::gui::shell_host::double_clip_length({.clip_id = getCurrentClip()->id()});
			}
			else {
				displayZoomLevel();
			}
		}
		// Whether or not we did the "multiply" action above, we need to be in this UI mode, e.g. for
		// rotating individual NoteRow
		enterUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON);
	}

	// Otherwise...
	else {
		return true;
	}
	return false;
}

// called by button action if b == back and UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON
bool AutomationView::handleBackAndHorizontalEncoderButtonComboAction(Clip* clip, bool on) {
	// only allow clearing of a clip if you're on the automation overview
	if (on && onAutomationOverview()) {
		if (clip->type == ClipType::AUDIO || onArrangerView) {
			// clear all arranger automation
			if (onArrangerView) {
				Action* action = actionLogger.getNewAction(ActionType::ARRANGEMENT_CLEAR, ActionAddition::NOT_ALLOWED);

				alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
				ModelStackWithThreeMainThings* modelStack =
				    currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
				currentSong->paramManager.deleteAllAutomation(action, modelStack);
			}
			// clear all audio clip automation
			else {
				// clear automation, don't clear sample and mpe
				deluge::edits::Context clipCtx{*currentSong, currentSong->project};
				deluge::edits::ClearClip clearEdit{*deluge::edits::clipAddressFor(*clip), /*clearAutomation=*/true,
				                                   /*clearSequenceAndMPE=*/false};
				(void)deluge::edits::apply(clipCtx, clearEdit,
				                           deluge::edits::StepOpening{.type = ActionType::CLIP_CLEAR,
				                                                      .addition = ActionAddition::NOT_ALLOWED});
			}
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_AUTOMATION_CLEARED));

			return false;
		}
		return true;
	}
	else if (on && inAutomationEditor()) {
		// delete automation of current parameter selected

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];

		ModelStackWithAutoParam* modelStackWithParam = nullptr;

		if (onArrangerView) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
			modelStackWithParam = songLane(modelStackWithThreeMainThings);
		}
		else {
			ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
			modelStackWithParam = getModelStackWithParamForClip(modelStack, clip, false);
		}

		if (modelStackWithParam && modelStackWithParam->autoParam) {
			deluge::edits::Context editCtx{*currentSong, currentSong->project};
			if (const std::optional<deluge::project::ParamAddress> editAddress =
			        deluge::edits::addressFor(*modelStackWithParam)) {
				deluge::edits::DeleteParamAutomation edit{*editAddress, ActionAddition::NOT_ALLOWED,
				                                          deluge::edits::SetParamValue::Resolve::EXACT};
				deluge::edits::apply(editCtx, edit);
			}

			display->displayPopup(l10n::get(l10n::String::STRING_FOR_AUTOMATION_DELETED));

			displayAutomation(padSelectionOn, true);
		}
	}
	else if (on && inNoteEditor()) {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);

		// don't create note row if it doesn't exist
		ModelStackWithNoteRow* modelStackWithNoteRow =
		    ((InstrumentClip*)clip)->getNoteRowOnScreen(views::clip_selected_row_y(), modelStack);

		if (modelStackWithNoteRow->getNoteRowAllowNull()) {
			// don't clear automation, do clear notes and mpe
			if (const std::optional<deluge::project::NoteRowAddress> address =
			        deluge::edits::noteRowAddressFor(*modelStackWithNoteRow)) {
				deluge::edits::Context clearCtx{*currentSong, currentSong->project};
				deluge::edits::ClearNoteRow clearEdit{*address, /*clearAutomation=*/false,
				                                      /*clearSequenceAndMPE=*/true};
				(void)deluge::edits::apply(clearCtx, clearEdit,
				                           deluge::edits::StepOpening{.type = ActionType::CLIP_CLEAR,
				                                                      .addition = ActionAddition::NOT_ALLOWED});
			}

			display->displayPopup(l10n::get(l10n::String::STRING_FOR_NOTES_CLEARED));
		}
	}
	return false;
}

// handle by button action if b == Y_ENC
void AutomationView::handleVerticalEncoderButtonAction(bool on) {
	if (on) {
		if (inNoteEditor()) {
			if (isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)) {
				// Just pop up number - don't do anything
				if (const std::optional<project::RowAddress> row = held_note_row()) {
					deluge::gui::shell_host::change_note_repeat(*row, 0);
				}
			}
			else if (isUIModeActiveExclusively(UI_MODE_AUDITIONING)) {
				// Just pop up number - don't do anything
				if (const std::optional<project::RowAddress> row = note_edit::selected_row()) {
					deluge::gui::shell_host::change_euclidean_events(*row, 0);
				}
			}
		}
	}
}

// called by button action if b == SELECT_ENC and shift button is not pressed
void AutomationView::handleSelectEncoderButtonAction(bool on) {
	if (on && (currentUIMode == UI_MODE_NONE || (currentUIMode == UI_MODE_NOTES_PRESSED && padSelectionOn))) {
		initParameterSelection();
		uiNeedsRendering(&automationView);

		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
			return;
		}

		// Site 7 of `gui/ui/menu_entry.cpp`'s table. Under `UI_MODE_NOTES_PRESSED` (pad selection on, a pad
		// held) `setup(clip)` opens the note editor on an instrument clip; `src/ui/scenes` may not read the UI mode, so
		// the mode is named here, as `setup()` infers it: the undo log wiped, a kit's affect-entire left on. An audio
		// clip, or the arranger's null clip, opens the root it opens under `UI_MODE_NONE`.
		// `onArrangerView` is both halves of the mapping at once: it is why the clip is null, and it is
		// `!rootUIIsClipMinderScreen()` -- the automation view is a clip minder only when it is over a clip. With a
		// null clip `setup()` opens the song root, and `sessionViewRoot` stays false because `getRootUI()` is the
		// automation view, not the session view.
		Clip* clip = onArrangerView ? nullptr : getCurrentClip();
		const bool kitGlobalFx =
		    (getCurrentOutputType() == OutputType::KIT) && getCurrentInstrumentClip()->affectEntire;
		const bool noteEditor =
		    currentUIMode == UI_MODE_NOTES_PRESSED && clip != nullptr && clip->type == ClipType::INSTRUMENT;
		(void)deluge::gui::ui::openMenu(
		    clip, /*sourceIndex=*/0, /*performanceView=*/false, /*sessionOrArrangerRoot=*/onArrangerView,
		    /*sessionViewRoot=*/false, kitGlobalFx, deluge::gui::ui::MenuNode::ContextRoot,
		    noteEditor ? deluge::gui::ui::NoteMode::NoteEditorFromUiMode : deluge::gui::ui::NoteMode::None);
	}
}

// pad action
// handles shortcut pad action for automation (e.g. when you press shift + pad on the grid)
// everything else is pretty much the same as instrument clip view
ActionResult AutomationView::padAction(int32_t x, int32_t y, int32_t velocity) {
	Clip* clip = getCurrentClip();

	if (clip->type == ClipType::AUDIO) {
		if (x >= kDisplayWidth) {
			return ActionResult::DEALT_WITH;
		}
	}

	// don't interact with sidebar if VU Meter is displayed
	if (onArrangerView && x >= kDisplayWidth && view.knobFocus().vu_meter) {
		return ActionResult::DEALT_WITH;
	}

	Output* output = clip->output;
	OutputType outputType = output->type;

	// if we're in a midi clip, with a midi cc selected and we press the name shortcut
	// while holding shift, then enter the rename midi cc UI
	if (outputType == OutputType::MIDI_OUT) {
		if (velocity && Buttons::isShiftButtonPressed() && x == 11 && y == 5) {
			if (!onAutomationOverview()) {
				// Keep releases in Automation View until all held edits and other UI modes have ended.
				if (isNoUIModeActive()) {
					openUI(&renameMidiCCUI);
				}
				return ActionResult::DEALT_WITH;
			}
		}
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = nullptr;
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings = nullptr;
	ModelStackWithAutoParam* modelStackWithParam = nullptr;
	ModelStackWithNoteRow* modelStackWithNoteRow = nullptr;
	NoteRow* noteRow = nullptr;
	int32_t effectiveLength = 0;
	SquareInfo squareInfo;

	if (onArrangerView) {
		modelStackWithThreeMainThings = currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
		modelStackWithParam = songLane(modelStackWithThreeMainThings);
	}
	else {
		modelStackWithTimelineCounter = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		modelStackWithParam = getModelStackWithParamForClip(modelStackWithTimelineCounter, clip, true);
		if (inNoteEditor()) {
			modelStackWithNoteRow = ((InstrumentClip*)clip)
			                            ->getNoteRowOnScreen(views::clip_selected_row_y(),
			                                                 modelStackWithTimelineCounter); // don't create
			// does note row exist?
			if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
				// if you're in note editor and note row doesn't exist, create it
				// don't create note rows that don't exist in kits because those are empty kit rows
				if (outputType != OutputType::KIT) {
					(void)deluge::gui::shell_host::create_note_row(
					    {.clip = project::ClipId{clip->id()},
					     .pitch = static_cast<int16_t>(static_cast<InstrumentClip*>(clip)->getYNoteFromYDisplay(
					         views::clip_selected_row_y(), currentSong))});
					modelStackWithNoteRow = static_cast<InstrumentClip*>(clip)->getNoteRowOnScreen(
					    views::clip_selected_row_y(), modelStackWithTimelineCounter);
				}
			}

			if (modelStackWithNoteRow->getNoteRowAllowNull()) {
				effectiveLength = modelStackWithNoteRow->getLoopLength();
				noteRow = modelStackWithNoteRow->getNoteRow();
				noteRow->getSquareInfo(x, effectiveLength, squareInfo);
			}
		}
	}

	if (!inNoteEditor()) {
		effectiveLength = getEffectiveLength(modelStackWithTimelineCounter);
	}

	// Edit pad action...
	if (x < kDisplayWidth) {
		return handleEditPadAction(modelStackWithParam, modelStackWithNoteRow, noteRow, clip, output, outputType,
		                           effectiveLength, x, y, velocity, squareInfo);
	}
	// mute / status pad action
	else if (x == kDisplayWidth) {
		return handleMutePadAction(modelStackWithTimelineCounter, (InstrumentClip*)clip, output, outputType, y,
		                           velocity);
	}
	// Audition pad action
	else {
		if (x == kDisplayWidth + 1) {
			return handleAuditionPadAction((InstrumentClip*)clip, output, outputType, y, velocity);
		}
	}

	return ActionResult::DEALT_WITH;
}

// called by pad action when pressing a pad in the main grid (x < kDisplayWidth)
ActionResult AutomationView::handleEditPadAction(ModelStackWithAutoParam* modelStackWithParam,
                                                 ModelStackWithNoteRow* modelStackWithNoteRow, NoteRow* noteRow,
                                                 Clip* clip, Output* output, OutputType outputType,
                                                 int32_t effectiveLength, int32_t x, int32_t y, int32_t velocity,
                                                 SquareInfo& squareInfo) {

	// A pad can still be held when Shift+Clip / Shift+Song returns to the overview.
	// Retire its registered press even though there is no longer a parameter to edit.
	if (!velocity && onAutomationOverview()) {
		for (uint8_t i = 0; i < note_edit::kSlots; i++) {
			if (const std::optional<note_edit::Press> press = note_edit::at(i);
			    press && press->x == x && press->y == y) {
				views::clip_end_edit_pad_press(i);
				views::clip_check_all_edit_pad_presses_ended();
				break;
			}
		}
		return ActionResult::DEALT_WITH;
	}

	if (onArrangerView && isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION)) {
		return ActionResult::DEALT_WITH;
	}

	// potentially enter or refresh note velocity editor if you're in an instrument clip, holding audition pad and
	// pressing PatchSource::Velocity shortcut
	if (velocity && !onArrangerView && clip->type == ClipType::INSTRUMENT && isUIModeActive(UI_MODE_AUDITIONING)
	    && deluge::gui::shell_host::velocity_shortcut_at(x, y)) {
		// don't enter if we're in a kit with affect entire enabled
		if (!(outputType == OutputType::KIT && getAffectEntire())) {
			// Automation edits store physical pad rows, which note-editor releases cannot match.
			if (inAutomationEditor()) {
				endAutomationEditPadPresses();
			}
			if (outputType == OutputType::KIT) {
				potentiallyVerticalScrollToSelectedDrum((InstrumentClip*)clip, output);
			}
			initParameterSelection(false);
			set_param_type(AutomationParamType::NOTE_VELOCITY);
			clip->lastSelectedParamShortcutX = x;
			clip->lastSelectedParamShortcutY = y;
			blinkShortcuts();
			renderDisplay();
			uiNeedsRendering(&automationView);
			// if you're in note editor, turn led on
			if (((InstrumentClip*)clip)->wrapEditing) {
				indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, true);
			}
		}
		return ActionResult::DEALT_WITH;
	}

	int32_t xScroll = currentSong->persistentView.xScroll[navSysId];
	int32_t xZoom = currentSong->persistentView.xZoom[navSysId];

	// if the user wants to change the parameter they are editing using Shift + Pad shortcut
	// or change the parameter they are editing by press on a shortcut pad on automation overview
	// or they want to enable/disable interpolation
	// or they want to enable/disable pad selection mode
	if (shortcutPadAction(modelStackWithParam, clip, output, outputType, effectiveLength, x, y, velocity, xScroll,
	                      xZoom, squareInfo)) {
		return ActionResult::DEALT_WITH;
	}

	// regular automation / note editing action
	// Holding the horizontal encoder blocks new presses, but must not swallow releases of existing ones.
	const uint32_t* allowedModes = velocity ? editPadActionUIModes : editPadReleaseUIModes;
	// Enabling triplets can make a held pad's column undefined; its release must still end the press.
	if (isUIModeWithinRange(allowedModes) && (!velocity || isSquareDefined(x, xScroll, xZoom))) {
		if (inAutomationEditor()) {
			automationEditorLayoutModControllable.automationEditPadAction(modelStackWithParam, clip, x, y, velocity,
			                                                              effectiveLength, xScroll, xZoom);
		}
		else if (inNoteEditor()) {
			if (noteRow) {
				automationEditorLayoutNote.noteEditPadAction(modelStackWithNoteRow, noteRow, (InstrumentClip*)clip, x,
				                                             y, velocity, effectiveLength, squareInfo);
			}
		}
	}
	return ActionResult::DEALT_WITH;
}

/// handles shortcut pad actions, including:
/// 1) toggle interpolation on / off
/// 2) select parameter on automation overview
/// 3) select parameter using shift + shortcut pad
/// 4) select parameter using audition + shortcut pad
bool AutomationView::shortcutPadAction(ModelStackWithAutoParam* modelStackWithParam, Clip* clip, Output* output,
                                       OutputType outputType, int32_t effectiveLength, int32_t x, int32_t y,
                                       int32_t velocity, int32_t xScroll, int32_t xZoom, SquareInfo& squareInfo) {
	if (velocity) {
		bool shortcutPress = false;
		if (Buttons::isShiftButtonPressed()
		    || (isUIModeActive(UI_MODE_AUDITIONING) && !FlashStorage::automationDisableAuditionPadShortcuts)) {

			if (!inNoteEditor()) {
				// toggle interpolation on / off
				// not relevant for note editor because interpolation doesn't apply to note params
				if ((x == kInterpolationShortcutX && y == kInterpolationShortcutY)) {
					return automationEditorLayoutModControllable.toggleAutomationInterpolation();
				}
				// toggle pad selection on / off
				// not relevant for note editor because pad selection mode was deemed unnecessary
				else if (inAutomationEditor() && (x == kPadSelectionShortcutX && y == kPadSelectionShortcutY)) {
					return automationEditorLayoutModControllable.toggleAutomationPadSelectionMode(
					    modelStackWithParam, effectiveLength, xScroll, xZoom);
				}
			}

			shortcutPress = true;
		}
		// this means you are selecting a parameter / entering or refreshing note editor
		if (shortcutPress || onAutomationOverview()) {
			// don't change parameters this way if we're in the menu
			if (getCurrentUI() == &automationView) {
				// make sure the context is valid for selecting a parameter
				// can't select a parameter in a kit if you haven't selected a drum
				if (onArrangerView
				    || !(outputType == OutputType::KIT && !getAffectEntire() && !((Kit*)output)->selected_drum())
				    || (outputType == OutputType::KIT && getAffectEntire())) {

					handleParameterSelection(clip, output, outputType, x, y);

					// if you're in not in note editor, turn led off if it's on
					if (((InstrumentClip*)clip)->wrapEditing) {
						indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, inNoteEditor());
					}
				}
			}

			return true;
		}
	}
	return false;
}

// called by shortcutPadAction when it is determined that you are selecting a parameter on automation
// overview or by using a grid shortcut combo
void AutomationView::handleParameterSelection(Clip* clip, Output* output, OutputType outputType, int32_t xDisplay,
                                              int32_t yDisplay) {
	// potentially select a regular automatable parameter
	if (!onArrangerView
	    && (outputType == OutputType::SYNTH
	        || (outputType == OutputType::KIT && !getAffectEntire() && ((Kit*)output)->selected_drum()
	            && ((Kit*)output)->selected_drum()->type == DrumType::SOUND))
	    && params::kSoundParamShortcuts[xDisplay][yDisplay]) {
		const ParamTarget cell = *params::kSoundParamShortcuts[xDisplay][yDisplay];
		// don't allow automation of portamento in kit's, nor of a parked engine's params
		const std::optional<ParamTarget> target = offered(soundOf(clip), cell);
		if (((outputType == OutputType::KIT) && (cell == kPortamento)) || !target) {
			return; // no parameter selected, don't re-render grid;
		}

		// if you are in a synth or a kit instrumentClip and the shortcut is valid, set current selected
		// ParamID
		const RuntimeParam selected = soundParam(*target);
		clip->selectedParam = deluge::bridge::pluginParamOf(selected.kind, selected.index);
		if (selected.kind == params::Kind::PatchCable) {
			// a cable shortcut has one source, nearest the param in the cable word
			clip->lastSelectedPatchSource =
			    static_cast<PatchSource>((static_cast<uint32_t>(selected.index) >> 8) & 0xFF);
		}

		if (runtimePairOf(clip->selectedParam).kind != params::Kind::PatchCable) {
			getLastSelectedNonGlobalParamArrayPosition(clip);
		}
	}

	// if you are in arranger, an audio clip, or a kit clip with affect entire enabled
	else if ((onArrangerView || (outputType == OutputType::AUDIO)
	          || (outputType == OutputType::KIT && getAffectEntire()))
	         && params::kGlobalParamShortcuts[xDisplay][yDisplay]) {

		const RuntimeParam selected = globalParam(*params::kGlobalParamShortcuts[xDisplay][yDisplay]);
		params::Kind paramKind = selected.kind;
		int32_t paramID = selected.index;

		// don't allow automation of pitch adjust, sidechain or the arp in arranger, nor the arp on an audio clip
		if (onArrangerView
		    && ((paramID == params::UNPATCHED_PITCH_ADJUST) || (paramID == params::UNPATCHED_SIDECHAIN_SHAPE)
		        || (paramID == params::UNPATCHED_SIDECHAIN_VOLUME) || paramKind == params::Kind::Arp)) {
			return; // no parameter selected, don't re-render grid;
		}
		else if (outputType == OutputType::AUDIO && paramKind == params::Kind::Arp) {
			return; // no parameter selected, don't re-render grid;
		}

		if (onArrangerView) {
			currentSong->selectedParam = deluge::bridge::pluginParamOf(paramKind, paramID);
		}
		else {
			clip->selectedParam = deluge::bridge::pluginParamOf(paramKind, paramID);
		}

		getLastSelectedGlobalParamArrayPosition(clip);
	}

	else if (outputType == OutputType::MIDI_OUT && getMIDICCForAutomation(xDisplay, yDisplay) != kNoParamID) {

		// if you are in a midi clip and the shortcut is valid, set the current selected ParamID
		clip->selectedParam = deluge::project::midi_cc_param(getMIDICCForAutomation(xDisplay, yDisplay));
	}
	// expression params, so sounds or midi/cv, or a single drum
	else if ((util::one_of(outputType, {OutputType::MIDI_OUT, OutputType::CV, OutputType::SYNTH})
	          // selected a single sound drum
	          || ((outputType == OutputType::KIT && !getAffectEntire() && ((Kit*)output)->selected_drum()
	               && ((Kit*)output)->selected_drum()->type == DrumType::SOUND)))
	         && params::expressionShortcut(xDisplay, yDisplay)) {
		const RuntimeParam selected = soundParam(*params::expressionShortcut(xDisplay, yDisplay));
		clip->selectedParam = deluge::bridge::pluginParamOf(selected.kind, selected.index);
	}

	else {
		return; // no parameter selected, don't re-render grid;
	}

	// save the selected parameter ID's shortcut pad x,y coords so that you can setup the shortcut blink
	if (onArrangerView) {
		currentSong->lastSelectedParamShortcutX = xDisplay;
		currentSong->lastSelectedParamShortcutY = yDisplay;
	}
	else {
		clip->lastSelectedParamShortcutX = xDisplay;
		clip->lastSelectedParamShortcutY = yDisplay;
	}

	resetParameterShortcutBlinking();
	if (inNoteEditor()) {
		// Note edits use the selected note row; parameter edits release by physical pad row.
		// Finish held note edits before switching to the parameter editor.
		views::clip_end_all_edit_pad_presses();
		set_param_type(AutomationParamType::PER_SOUND);
		views::clip_reset_selected_row_blinking();
	}
	blinkShortcuts();
	displayAutomation(true);
	view.setModLedStates();
	uiNeedsRendering(&automationView);
	// turn off cross screen LED in automation editor
	if (clip && clip->type == ClipType::INSTRUMENT && ((InstrumentClip*)clip)->wrapEditing) {
		indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, false);
	}
}

// called by pad action when pressing a pad in the mute column (x = kDisplayWidth)
ActionResult AutomationView::handleMutePadAction(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                                 InstrumentClip* instrumentClip, Output* output, OutputType outputType,
                                                 int32_t y, int32_t velocity) {
	if (onArrangerView) {
		return arrangerView.handleStatusPadAction(y, velocity, &automationView);
	}
	else {
		if (currentUIMode == UI_MODE_MIDI_LEARN) [[unlikely]] {
			deluge::gui::shell_host::learn_mute_pad(views::clip_row_address_at(y), velocity != 0);
			return ActionResult::DEALT_WITH;
		}
		else if (isUIModeWithinRange(mutePadActionUIModes) && velocity) {
			if (inAutomationEditor()) {
				ModelStackWithNoteRow* modelStackWithNoteRow =
				    instrumentClip->getNoteRowOnScreen(y, modelStackWithTimelineCounter);

				// if we're in a kit, and you press a mute pad
				// check if it's a mute pad corresponding to the current selected drum
				// if not, change the drum selection, refresh parameter selection and go back to automation overview
				if (outputType == OutputType::KIT) {
					if (modelStackWithNoteRow->getNoteRowAllowNull()) {
						Drum* drum = modelStackWithNoteRow->getNoteRow()->drum;
						if (((Kit*)output)->selected_drum() != drum) {
							if (!getAffectEntire()) {
								initParameterSelection();
							}
						}
					}
				}
			}

			deluge::gui::shell_host::press_row_mute_pad(views::clip_row_address_at(y));
		}
	}
	return ActionResult::DEALT_WITH;
}

// called by pad action when pressing a pad in the audition column (x = kDisplayWidth + 1)
ActionResult AutomationView::handleAuditionPadAction(InstrumentClip* instrumentClip, Output* output,
                                                     OutputType outputType, int32_t y, int32_t velocity) {
	if (onArrangerView) {
		if (onAutomationOverview()) {
			return arrangerView.handleAuditionPadAction(y, velocity, &automationView);
		}
	}
	else {
		// "Learning" to this audition pad:
		if (isUIModeActiveExclusively(UI_MODE_MIDI_LEARN)) [[unlikely]] {
			if (getCurrentUI() == &automationView) {
				deluge::gui::shell_host::learn_audition_pad(views::clip_row_address_at(y), velocity != 0);
				return ActionResult::DEALT_WITH;
			}
		}

		else if (currentUIMode == UI_MODE_HOLDING_SAVE_BUTTON && velocity) [[unlikely]] {
			// a pitch row (a melodic clip) has no kit row to save
			if (const project::RowAddress row = views::clip_row_address_at(y);
			    std::holds_alternative<project::NoteRowAddress>(row)) {
				(void)deluge::gui::shell_host::save_kit_row(std::get<project::NoteRowAddress>(row));
			}
			return ActionResult::DEALT_WITH;
		}

		// Actual basic audition pad press:
		else if (!velocity || isUIModeWithinRange(auditionPadActionUIModes)) {
			bool silent = Buttons::isShiftButtonPressed();
			if (inNoteEditor() && isUIModeActive(UI_MODE_NOTES_PRESSED)) {
				// Don't change row selection while holding a note, but always release held audition pads.
				if (velocity && views::clip_selected_row_y() != y) {
					return ActionResult::DEALT_WITH;
				}
			}
			// Finish quantizing on release even with a note edit held or after changing editors.
			if (isUIModeActive(UI_MODE_QUANTIZE)) {
				if (velocity == 0) {
					// The release goes to the view that took the press, whichever is the root now.
					const ActionResult released = deluge::gui::ui::audition_release_on(
					    note_edit::audition_owner(static_cast<uint8_t>(y)).value_or(note_edit::Surface::CLIP_GRID),
					    static_cast<uint8_t>(y));
					if (released != ActionResult::DEALT_WITH) {
						return released;
					}
					deluge::gui::shell_host::stop_quantize({.clip_id = instrumentClip->id()});
					return ActionResult::DEALT_WITH;
				}
				silent = true;
			}
			return auditionPadAction(instrumentClip, output, outputType, y, velocity, silent);
		}
	}
	return ActionResult::DEALT_WITH;
}

// audition pad action
// not used with Audio Clip Automation View or Arranger Automation View
ActionResult AutomationView::auditionPadAction(InstrumentClip* clip, Output* output, OutputType outputType,
                                               int32_t yDisplay, int32_t velocity, bool shiftButtonDown) {
	if (playbackHandler.shouldRecordNotesNow()) {
		deluge::modulation::commit_take(*currentSong); // what the render changed in the take, before a row is found
	}
	if (note_edit::row_edited() && !velocity) {
		// in case we were editing quantize/humanize
		actionLogger.closeAction(ActionType::NOTE_NUDGE);
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	bool clipIsActiveOnInstrument = InstrumentClipMinder::makeCurrentClipActiveOnInstrumentIfPossible(modelStack);

	bool isKit = (outputType == OutputType::KIT);

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

	ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip =
	    clip->getNoteRowOnScreen(yDisplay, modelStackWithTimelineCounter);

	Drum* drum = nullptr;

	bool selectedDrumChanged = false;
	bool selectedRowChanged = false;
	bool drawNoteCode = false;

	// If Kit...
	if (isKit) {

		// if we're in a kit, and you press an audition pad
		// check if it's a audition pad corresponding to the current selected drum
		// also check that you're not in affect entire mode
		// if not, change the drum selection, refresh parameter selection and go back to automation
		// overview
		if (modelStackWithNoteRowOnCurrentClip->getNoteRowAllowNull()) {
			drum = modelStackWithNoteRowOnCurrentClip->getNoteRow()->drum;
			Drum* selectedDrum = ((Kit*)output)->selected_drum();
			if (selectedDrum != drum) {
				selectedDrumChanged = true;
			}
		}

		// If NoteRow doesn't exist here, don't try to create one
		else {
			return ActionResult::DEALT_WITH;
		}
	}

	// Or if synth
	else if (outputType == OutputType::SYNTH) {
		views::clip_update_multi_range_menu(velocity, yDisplay, (Instrument*)output);
	}

	views::clip_record_audition_pad(clipIsActiveOnInstrument, velocity, yDisplay, (Instrument*)output, isKit,
	                                modelStackWithTimelineCounter, modelStackWithNoteRowOnCurrentClip, drum);

	NoteRow* noteRowOnActiveClip = views::clip_note_row_on_active_clip(
	    yDisplay, (Instrument*)output, clipIsActiveOnInstrument, modelStackWithNoteRowOnCurrentClip, drum);

	bool doRender = true;

	// If note on...
	if (velocity != 0) {
		const uint8_t selected_y_before = views::clip_selected_row_y();

		// don't draw if you're in note editor because note code is already on the display
		drawNoteCode = !inNoteEditor();

		doRender = views::clip_start_auditioning_row(velocity, yDisplay, shiftButtonDown, isKit, noteRowOnActiveClip,
		                                             drum, drawNoteCode);

		if (!isKit && views::clip_selected_row_y() != selected_y_before) {
			selectedRowChanged = true;
		}
	}

	// Or if auditioning this NoteRow just finished...
	else {
		// Keep the held note edit attached to its row even if other audition pads remain held.
		bool changeRowSelection = !inNoteEditor() || !isUIModeActive(UI_MODE_NOTES_PRESSED);
		views::clip_finish_auditioning_row(yDisplay, modelStackWithNoteRowOnCurrentClip, noteRowOnActiveClip,
		                                   changeRowSelection);
	}

	if (selectedRowChanged || (selectedDrumChanged && (!getAffectEntire() || inNoteEditor()))) {
		if (inNoteEditor()) {
			renderDisplay();
			views::clip_reset_selected_row_blinking();
			views::clip_blink_selected_row(0xFFFFFFFF);
			doRender = false;
		}
		else if (selectedDrumChanged) {
			initParameterSelection();
			uiNeedsRendering(getRootUI());
			doRender = false;
		}
	}

	if (doRender) {
		renderingNeededRegardlessOfUI(0, 1 << yDisplay);
	}

	// draw note code on top of the automation view display which may have just been refreshed
	if (drawNoteCode) {
		views::clip_draw_note_code(yDisplay);
	}

	// This has to happen after the selected drum is set, cos that resets LEDs
	if (!clipIsActiveOnInstrument && velocity) {
		indicator_leds::indicateAlertOnLed(IndicatorLED::SESSION_VIEW);
	}

	return ActionResult::DEALT_WITH;
}

// horizontal encoder actions:
// scroll left / right
// zoom in / out
// adjust clip length
// shift automations left / right
// adjust velocity in note editor
ActionResult AutomationView::horizontalEncoderAction(int32_t offset) {
	if (inAutomationEditor()) {
		// exit multi pad press selection but keep single pad press selection (if it's selected)
		multiPadPressSelected = false;
		rightPadSelectedX = kNoSelection;
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = nullptr;
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings = nullptr;
	ModelStackWithAutoParam* modelStackWithParam = nullptr;

	if (onArrangerView) {
		modelStackWithThreeMainThings = currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
	}
	else {
		modelStackWithTimelineCounter = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	}

	if (!onAutomationOverview()
	    && ((isNoUIModeActive() && Buttons::isButtonPressed(hid::button::Y_ENC))
	        || (isUIModeActiveExclusively(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)
	            && Buttons::isButtonPressed(hid::button::CLIP_VIEW))
	        || (isUIModeActiveExclusively(UI_MODE_AUDITIONING | UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)))) {

		if (inAutomationEditor()) {
			int32_t xScroll = currentSong->persistentView.xScroll[navSysId];
			int32_t xZoom = currentSong->persistentView.xZoom[navSysId];
			int32_t squareSize = getPosFromSquare(1, xScroll, xZoom) - getPosFromSquare(0, xScroll, xZoom);
			int32_t shiftAmount = offset * squareSize;

			if (onArrangerView) {
				modelStackWithParam = songLane(modelStackWithThreeMainThings);
			}
			else {
				Clip* clip = getCurrentClip();
				modelStackWithParam = getModelStackWithParamForClip(modelStackWithTimelineCounter, clip, false);
			}

			int32_t effectiveLength = getEffectiveLength(modelStackWithTimelineCounter);

			shiftAutomationHorizontally(modelStackWithParam, shiftAmount, effectiveLength);

			if (offset < 0) {
				display->displayPopup(l10n::get(l10n::String::STRING_FOR_SHIFT_LEFT));
			}
			else if (offset > 0) {
				display->displayPopup(l10n::get(l10n::String::STRING_FOR_SHIFT_RIGHT));
			}
		}
		else if (inNoteEditor()) {
			if (const std::optional<project::RowAddress> row = note_edit::selected_row()) {
				deluge::gui::shell_host::rotate_note_row(*row, offset);
			}
		}

		return ActionResult::DEALT_WITH;
	}

	// The overview layout is fixed; horizontal scrolling only applies in the editor.
	else if (onAutomationOverview()) {
		return ActionResult::DEALT_WITH;
	}

	// Auditioning but not holding down <> encoder - edit length of just one row
	else if (isUIModeActiveExclusively(UI_MODE_AUDITIONING)) {
		if (const std::optional<project::RowAddress> row = note_edit::selected_row()) {
			deluge::gui::shell_host::change_note_row_length(*row, offset);
		}
		return ActionResult::DEALT_WITH;
	}

	// fine tune note velocity
	// If holding down notes and nothing else is held down, adjust velocity
	else if (inNoteEditor() && isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)) {
		if (automationParamType == AutomationParamType::NOTE_VELOCITY) {
			if (!note_edit::turns_blocked(note_edit::Axis::HORIZONTAL)) {
				deluge::gui::shell_host::change_notes(note_edit::note_targets(),
				                                      {.param = project::NoteParam::VELOCITY, .offset = offset});
				renderDisplay(getCurrentInstrument()->defaultVelocity);
				uiNeedsRendering(&automationView, 0xFFFFFFFF, 0);
			}
		}
		return ActionResult::DEALT_WITH;
	}

	// Shift and x pressed - edit length of audio clip without timestretching
	else if (getCurrentClip()->type == ClipType::AUDIO && isNoUIModeActive()
	         && Buttons::isButtonPressed(deluge::hid::button::X_ENC) && Buttons::isShiftButtonPressed()) {
		return editAudioClipLengthWithoutTimestretching(*static_cast<AudioClip*>(getCurrentClip()), offset);
	}

	// Or, let parent deal with it
	else {
		ActionResult result = ClipView::horizontalEncoderAction(offset);
		return result;
	}
}

// new function created for automation instrument clip view to shift automations of the selected
// parameter previously users only had the option to shift ALL automations together as part of community
// feature i disabled automation shifting in the regular instrument clip view
void AutomationView::shiftAutomationHorizontally(ModelStackWithAutoParam* modelStackWithParam, int32_t offset,
                                                 int32_t effectiveLength) {
	if (modelStackWithParam && modelStackWithParam->autoParam) {
		modelStackWithParam->autoParam->shiftHorizontally(*modelStackWithParam->doc(), offset, effectiveLength);
	}

	uiNeedsRendering(&automationView);
}

// vertical encoder action
// no change compared to instrument clip view version
// not used with Audio Clip Automation View
ActionResult AutomationView::verticalEncoderAction(int32_t offset) {
	if (onArrangerView) {
		if (Buttons::isButtonPressed(deluge::hid::button::Y_ENC)) {
			currentSong->commandTranspose(offset);
		}
		return ActionResult::DEALT_WITH;
	}

	if (getCurrentClip()->type == ClipType::AUDIO) {
		return ActionResult::DEALT_WITH;
	}

	InstrumentClip* clip = getCurrentInstrumentClip();
	OutputType outputType = clip->output->type;

	// If encoder button pressed
	if (Buttons::isButtonPressed(hid::button::Y_ENC)) {
		if (inNoteEditor() && currentUIMode != UI_MODE_NONE) {
			// only allow editing note repeats when selecting a note
			if (isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)) {
				if (const std::optional<project::RowAddress> row = held_note_row()) {
					deluge::gui::shell_host::change_note_repeat(*row, offset);
				}
			}
			// only allow euclidean while holding audition pad
			else if (isUIModeActiveExclusively(UI_MODE_AUDITIONING)) {
				if (const std::optional<project::RowAddress> row = note_edit::selected_row()) {
					deluge::gui::shell_host::change_euclidean_events(*row, offset);
				}
			}
		}
		// If user not wanting to move a noteCode, they want to transpose the key
		else if (!currentUIMode && outputType != OutputType::KIT) {
			(void)deluge::gui::shell_host::transpose_clip_key({.clip_id = clip->id()}, offset);
			// if we're in note editor transposing will the change note selected
			// so we want to re-render the display to show the updated note
			if (inNoteEditor()) {
				renderDisplay();
			}
		}
	}

	// Or, if shift key is pressed
	else if (Buttons::isShiftButtonPressed()) {
		shift_colour(*clip, offset);
	}

	// If neither button is pressed, we'll do vertical scrolling
	else {
		if (isUIModeWithinRange(verticalScrollUIModes)) {
			if ((!note_edit::turns_blocked(note_edit::Axis::VERTICAL)
			     || (!isUIModeActive(UI_MODE_NOTES_PRESSED) && !isUIModeActive(UI_MODE_AUDITIONING)))
			    && (!(isUIModeActive(UI_MODE_NOTES_PRESSED) && inNoteEditor()))) {
				deluge::gui::shell_host::scroll_note_rows({.clip_id = clip->id()}, offset);

				// if we're in note editor scrolling vertically will change note selected
				// so we want to re-render the display to show the updated note
				if (inNoteEditor()) {
					renderDisplay();
				}
			}
		}
	}

	return ActionResult::DEALT_WITH;
}

/// if we're entering note editor, we want the selected drum to be visible and in sync with the selected row
/// so we'll check if the yDisplay of the selectedDrum is in sync with the selected row
/// if they're not in sync, we'll sync them up by performing a vertical scroll
void AutomationView::potentiallyVerticalScrollToSelectedDrum(InstrumentClip* clip, Output* output) {
	int32_t noteRowIndex;
	Drum* selectedDrum = ((Kit*)output)->selected_drum();
	if (selectedDrum) {
		NoteRow* noteRow = clip->getNoteRowForDrum(selectedDrum, &noteRowIndex);
		if (noteRow) {
			int32_t selected_y_scrolled = views::clip_selected_row_y() + clip->yScroll;
			if (noteRowIndex != selected_y_scrolled) {
				int32_t yScrollAdjustment = noteRowIndex - selected_y_scrolled;

				deluge::gui::shell_host::scroll_note_rows({.clip_id = clip->id()}, yScrollAdjustment);
			}
		}
	}
}

// mod encoder action

// used to change the value of a step when you press and hold a pad on the timeline
// used to record live automations in
void AutomationView::modEncoderAction(int32_t whichModEncoder, int32_t offset) {

	// if we're in automation overview or note editor
	// then we want to change the value of the parameter assigned to the mod encoder
	if (!inAutomationEditor()) {
		ClipNavigationTimelineView::modEncoderAction(whichModEncoder, offset);
		return;
	}

	// ok we're on the automation editor, so both mod encoders will edit the currently selected parameter
	// we have two possible actions: step editing or editing current value

	// now we need to setup the model stack with param for the selected parameter in the selected context

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = nullptr;
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings = nullptr;
	ModelStackWithAutoParam* modelStackWithParam = nullptr;

	if (onArrangerView) {
		modelStackWithThreeMainThings = currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
		modelStackWithParam = songLane(modelStackWithThreeMainThings);
	}
	else {
		modelStackWithTimelineCounter = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		Clip* clip = getCurrentClip();
		modelStackWithParam = getModelStackWithParamForClip(modelStackWithTimelineCounter, clip, true);
	}

	// if we don't have a model stack or auto param, then no parameter to edit, so return early
	if (!modelStackWithParam || !modelStackWithParam->autoParam) {
		return;
	}

	int32_t effectiveLength = getEffectiveLength(modelStackWithTimelineCounter);

	// if user holding a node down, or we're in pad selection mode
	// we'll adjust the value of the selected parameter being automated at the step selected
	bool is_step_editing = isUIModeActive(UI_MODE_NOTES_PRESSED) || padSelectionOn;

	if (is_step_editing) {
		if (note_edit::held_long_enough() || padSelectionOn) {

			if (automationEditorLayoutModControllable.automationModEncoderActionForSelectedPad(
			        modelStackWithParam, whichModEncoder, offset, effectiveLength)) {
				return;
			}
		}
	}
	// if playback is enabled and you are recording, you will be able to record in live automations for
	// the selected parameter this code is also executed if you're just changing the current value of
	// the parameter at the current mod position
	else {
		automationEditorLayoutModControllable.automationModEncoderActionForUnselectedPad(
		    modelStackWithParam, whichModEncoder, offset, effectiveLength);
	}

	uiNeedsRendering(&automationView);
}

// used to change gold knob parameter, copy paste automation or to delete automation of the current selected parameter
void AutomationView::modEncoderButtonAction(uint8_t whichModEncoder, bool on) {

	// if we're in automation overview or note editor
	// then we want to allow toggling with mod encoder buttons to change
	// mod encoder selections or copy / paste
	if (!inAutomationEditor()) {
		views::clip_mod_encoder_button(whichModEncoder, on);
		// if we're on automation overview, re-render because we want to show automated params
		if (onAutomationOverview()) {
			uiNeedsRendering(&automationView);
		}
		return;
	}

	// Stutter or MIDI CC assignment may have started before a shortcut selected a parameter.
	if (!on && (isUIModeActive(UI_MODE_STUTTERING) || isUIModeActive(UI_MODE_SELECTING_MIDI_CC))) {
		deluge::gui::ui::root_knobs::push(whichModEncoder, false);
		return;
	}

	// if we're not trying to copy / paste (holding learn) and not trying to delete (holding shift), return
	// if we're releasing mod encoder button action, return (we don't do anything on release)
	bool is_learn_pressed = Buttons::isButtonPressed(hid::button::LEARN);
	bool is_shift_pressed = Buttons::isShiftButtonPressed();
	bool is_copy_action = is_learn_pressed && !is_shift_pressed;
	bool is_paste_action = is_learn_pressed && is_shift_pressed;
	bool is_delete_action = !is_learn_pressed & is_shift_pressed;
	if (!on || (!is_copy_action && !is_paste_action && !is_delete_action)) {
		return;
	}

	// if we got here then we're in automation editor and we want to copy / paste or delete automation

	// now we need to setup the model stack with param for the selected parameter in the selected context

	Clip* clip = getCurrentClip();
	OutputType outputType = clip->output->type;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = nullptr;
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings = nullptr;
	ModelStackWithAutoParam* modelStackWithParam = nullptr;

	if (onArrangerView) {
		modelStackWithThreeMainThings = currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
		modelStackWithParam = songLane(modelStackWithThreeMainThings);
	}
	else {
		modelStackWithTimelineCounter = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		modelStackWithParam = getModelStackWithParamForClip(modelStackWithTimelineCounter, clip, is_paste_action);
	}

	// if we don't have a model stack with param or auto param, then no automation to copy / paste or delete, so return
	if (!modelStackWithParam || !modelStackWithParam->autoParam) {
		return;
	}

	int32_t effectiveLength = getEffectiveLength(modelStackWithTimelineCounter);

	int32_t xScroll = currentSong->persistentView.xScroll[navSysId];
	int32_t xZoom = currentSong->persistentView.xZoom[navSysId];

	// if they want to copy automation...
	if (is_copy_action) {
		automationEditorLayoutModControllable.copyAutomation(modelStackWithParam, clip, xScroll, xZoom);
	}
	// if they want to paste automation
	else if (is_paste_action) {
		automationEditorLayoutModControllable.pasteAutomation(modelStackWithParam, clip, effectiveLength, xScroll,
		                                                      xZoom);
	}
	// if they want to delete automation
	else if (is_delete_action) {
		deluge::edits::Context editCtx{*currentSong, currentSong->project};
		if (const std::optional<deluge::project::ParamAddress> editAddress =
		        deluge::edits::addressFor(*modelStackWithParam)) {
			deluge::edits::DeleteParamAutomation edit{*editAddress, ActionAddition::NOT_ALLOWED,
			                                          deluge::edits::SetParamValue::Resolve::EXACT};
			deluge::edits::apply(editCtx, edit);
		}

		display->displayPopup(l10n::get(l10n::String::STRING_FOR_AUTOMATION_DELETED));

		displayAutomation(padSelectionOn, true);
	}

	// refresh automation editor grid to show copy / pasted automation or deleted automation
	uiNeedsRendering(&automationView);
}

// select encoder action

// used to change the parameter selection and reset shortcut pad settings so that new pad can be blinked
// once parameter is selected
// used to fine tune the values of non-midi parameters
void AutomationView::selectEncoderAction(int8_t offset) {
	if (offset == 0) {
		return;
	}

	// 5x acceleration of select encoder when holding the shift button
	if (Buttons::isButtonPressed(deluge::hid::button::SHIFT)) {
		offset = offset * 5;
	}

	// change midi CC or param ID
	Clip* clip = getCurrentClip();
	Output* output = clip->output;
	OutputType outputType = output->type;

	// if you've selected a mod encoder (e.g. by pressing modEncoderButton) and you're in Automation
	// Overview the currentUIMode will change to Selecting Midi CC. In this case, turning select encoder
	// should allow you to change the midi CC assignment to that modEncoder
	if (currentUIMode == UI_MODE_SELECTING_MIDI_CC) {
		InstrumentClipMinder::selectEncoderAction(offset);
		return;
	}
	// don't allow switching to automation editor if you're holding the audition pad in arranger
	// automation view
	else if (isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION)) {
		return;
	}
	// edit row or note probability or iterance
	else if (inNoteEditor()) {
		// only allow adjusting probability / iterance while holding note
		if (isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)) {
			if (const std::optional<project::NoteParam> param =
			        deluge::gui::shell_host::probability_or_iterance_turn(offset)) {
				deluge::gui::shell_host::change_notes(note_edit::note_targets(),
				                                      {.param = *param, .offset = offset, .through_custom = false});
			}
			timeSelectKnobLastReleased = AudioEngine::audioSampleTimer;
			probabilityChanged = true;
		}
		// only allow adjusting row probability / iterance while holding audition
		else if (isUIModeActiveExclusively(UI_MODE_AUDITIONING)) {
			const std::optional<project::RowParam> param =
			    deluge::gui::shell_host::probability_or_iterance_row_turn(offset);
			if (const std::optional<project::RowAddress> row = note_edit::selected_row(); param && row) {
				deluge::gui::shell_host::change_row(*row, {.param = *param, .offset = offset, .through_custom = false});
			}
			timeSelectKnobLastReleased = AudioEngine::audioSampleTimer;
			probabilityChanged = true;
		}
		return;
	}
	// if you're in a midi clip
	else if (outputType == OutputType::MIDI_OUT) {
		selectMIDICC(offset, clip);
		getLastSelectedParamShortcut(clip);
	}
	// if you're in arranger view or in a non-midi, non-cv clip (e.g. audio, synth, kit)
	else if (onArrangerView || outputType != OutputType::CV) {
		// if you're in a audio clip, a kit with affect entire enabled, or in arranger view
		if (onArrangerView || (outputType == OutputType::AUDIO)
		    || (outputType == OutputType::KIT && getAffectEntire())) {
			selectGlobalParam(offset, clip);
		}
		// if you're a synth or a kit (with affect entire off and a sound drum selected)
		else if (outputType == OutputType::SYNTH
		         || (outputType == OutputType::KIT && ((Kit*)output)->selected_drum()
		             && ((Kit*)output)->selected_drum()->type == DrumType::SOUND)) {
			selectNonGlobalParam(offset, clip);
		}
		// don't have patch cable blinking logic figured out yet
		if (runtimePairOf(clip->selectedParam).kind == params::Kind::PatchCable) {
			clip->lastSelectedParamShortcutX = kNoSelection;
			clip->lastSelectedParamShortcutY = kNoSelection;
		}
		else {
			getLastSelectedParamShortcut(clip);
		}
	}
	// if you're in a CV clip, cycle through the expression params (pitch bend, Y, pressure)
	else if (outputType == OutputType::CV) {
		selectExpressionParam(offset, clip);
		getLastSelectedParamShortcut(clip);
	}
	// function is called for some other reason, do nothing
	else {
		return;
	}

	// update name on display, the LED mod indicators, and refresh the grid
	lastPadSelectedKnobPos = kNoSelection;
	if (multiPadPressSelected && padSelectionOn) {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = nullptr;
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings = nullptr;
		ModelStackWithAutoParam* modelStackWithParam = nullptr;

		if (onArrangerView) {
			modelStackWithThreeMainThings = currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
			modelStackWithParam = songLane(modelStackWithThreeMainThings);
		}
		else {
			modelStackWithTimelineCounter = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
			modelStackWithParam = getModelStackWithParamForClip(modelStackWithTimelineCounter, clip, false);
		}
		int32_t effectiveLength = getEffectiveLength(modelStackWithTimelineCounter);
		int32_t xScroll = currentSong->persistentView.xScroll[navSysId];
		int32_t xZoom = currentSong->persistentView.xZoom[navSysId];
		automationEditorLayoutModControllable.renderAutomationDisplayForMultiPadPress(modelStackWithParam, clip,
		                                                                              effectiveLength, xScroll, xZoom);
	}
	else {
		displayAutomation(true, true);
	}
	resetParameterShortcutBlinking();
	blinkShortcuts();
	view.setModLedStates();
	uiNeedsRendering(&automationView);
}

// used with SelectEncoderAction to get the next arranger / audio clip / kit affect entire parameter
void AutomationView::selectGlobalParam(int32_t offset, Clip* clip) {
	if (onArrangerView) {
		auto idx = getNextSelectedParamArrayPosition(offset, currentSong->lastSelectedParamArrayPosition,
		                                             kNumGlobalParamsForAutomation);
		auto [kind, id] = globalParam(params::kGlobalParamsForAutomation[idx]);
		{
			while ((id == params::UNPATCHED_PITCH_ADJUST || id == params::UNPATCHED_SIDECHAIN_SHAPE
			        || id == params::UNPATCHED_SIDECHAIN_VOLUME || id == params::UNPATCHED_COMPRESSOR_THRESHOLD
			        || kind == params::Kind::Arp)) {

				if (offset < 0) {
					offset -= 1;
				}
				else if (offset > 0) {
					offset += 1;
				}
				idx = getNextSelectedParamArrayPosition(offset, currentSong->lastSelectedParamArrayPosition,
				                                        kNumGlobalParamsForAutomation);
				const RuntimeParam next = globalParam(params::kGlobalParamsForAutomation[idx]);
				kind = next.kind;
				id = next.index;
			}
		}
		currentSong->selectedParam = deluge::bridge::pluginParamOf(kind, id);
		currentSong->lastSelectedParamArrayPosition = idx;
	}
	else if (clip->output->type == OutputType::AUDIO) {
		auto idx = getNextSelectedParamArrayPosition(offset, clip->lastSelectedParamArrayPosition,
		                                             kNumGlobalParamsForAutomation);
		auto [kind, id] = globalParam(params::kGlobalParamsForAutomation[idx]);
		{
			while (kind == params::Kind::Arp) {

				if (offset < 0) {
					offset -= 1;
				}
				else if (offset > 0) {
					offset += 1;
				}
				idx = getNextSelectedParamArrayPosition(offset, clip->lastSelectedParamArrayPosition,
				                                        kNumGlobalParamsForAutomation);
				const RuntimeParam next = globalParam(params::kGlobalParamsForAutomation[idx]);
				kind = next.kind;
				id = next.index;
			}
		}
		clip->selectedParam = deluge::bridge::pluginParamOf(kind, id);
		clip->lastSelectedParamArrayPosition = idx;
	}
	else {
		auto idx = getNextSelectedParamArrayPosition(offset, clip->lastSelectedParamArrayPosition,
		                                             kNumGlobalParamsForAutomation);
		auto [kind, id] = globalParam(params::kGlobalParamsForAutomation[idx]);
		clip->selectedParam = deluge::bridge::pluginParamOf(kind, id);
		clip->lastSelectedParamArrayPosition = idx;
	}
	set_param_type(AutomationParamType::PER_SOUND);
}

// used with SelectEncoderAction to get the next synth or kit non-affect entire param
void AutomationView::selectNonGlobalParam(int32_t offset, Clip* clip) {
	bool foundPatchCable = false;
	// Patch cables follow the regular parameters, so enter their list from the end when
	// scrolling left from the overview, regardless of the previously selected array position.
	if (onAutomationOverview() && offset < 0) {
		foundPatchCable = selectPatchCable(offset, clip);
	}
	// if we previously selected a patch cable, we'll see if there are any more to scroll through
	else if (runtimePairOf(clip->selectedParam).kind == params::Kind::PatchCable) {
		foundPatchCable = selectPatchCable(offset, clip);
		// did we find another patch cable?
		if (!foundPatchCable) {
			// if we haven't found a patch cable, it means we reached beginning or end of patch cable
			// list if we're scrolling right, we'll resume with selecting a regular param from beg of
			// list if we're scrolling left, we'll resume with selecting a regular param from end of
			// list to do so we re-set the last selected param array position

			// scrolling right
			if (offset > 0) {
				clip->lastSelectedParamArrayPosition = kNumNonGlobalParamsForAutomation - 1;
			}
			// scrolling left
			else if (offset < 0) {
				clip->lastSelectedParamArrayPosition = 0;
			}
		}
	}
	// if we didn't find anymore patch cables, then we'll select a regular param from the list
	if (!foundPatchCable) {
		auto idx = getNextSelectedParamArrayPosition(offset, clip->lastSelectedParamArrayPosition,
		                                             kNumNonGlobalParamsForAutomation);
		// A kit row's portamento, and a parked engine's params, are stepped over
		const ::Sound* sound = soundOf(clip);
		const auto skipped = [&](int32_t at) {
			const ParamTarget target = params::kSoundParamsForAutomation[at];
			auto [kind, id] = soundParam(target);
			return ((clip->output->type == OutputType::KIT) && (kind == params::Kind::UnpatchedSound)
			        && (id == params::UNPATCHED_PORTAMENTO))
			       || !offered(sound, target).has_value();
		};
		for (int32_t tries = 0; skipped(idx) && tries < kNumNonGlobalParamsForAutomation; tries++) {
			if (offset < 0) {
				offset -= 1;
			}
			else if (offset > 0) {
				offset += 1;
			}
			idx = getNextSelectedParamArrayPosition(offset, clip->lastSelectedParamArrayPosition,
			                                        kNumNonGlobalParamsForAutomation);
		}

		// did we reach beginning or end of list?
		// if yes, then let's scroll through patch cables
		// but only if we haven't already scrolled through patch cables already above
		if (!onAutomationOverview() && (runtimePairOf(clip->selectedParam).kind != params::Kind::PatchCable)
		    && (((offset > 0) && (idx < clip->lastSelectedParamArrayPosition))
		        || ((offset < 0) && (idx > clip->lastSelectedParamArrayPosition)))) {
			foundPatchCable = selectPatchCable(offset, clip);
		}

		// if we didn't find a patch cable, then we'll resume with scrolling the non-patch cable list
		if (!foundPatchCable) {
			auto [kind, id] = soundParam(offered(soundOf(clip), params::kSoundParamsForAutomation[idx])
			                                 .value_or(params::kSoundParamsForAutomation[idx]));
			clip->selectedParam = deluge::bridge::pluginParamOf(kind, id);
			clip->lastSelectedParamArrayPosition = idx;
		}
	}
	set_param_type(AutomationParamType::PER_SOUND);
}

// iterate through the patch cable list to select the previous or next patch cable
// actual selecting of the patch cable is done in the selectPatchCableAtIndex function
bool AutomationView::selectPatchCable(int32_t offset, Clip* clip) {
	ParamManagerForTimeline* paramManager = clip->getCurrentParamManager();
	if (paramManager) {
		PatchCableSet* set = paramManager->getPatchCableSetAllowJibberish();
		// make sure it's not jiberish
		if (set) {
			// do we have any patch cables?
			if (set->numPatchCables > 0) {
				bool foundCurrentPatchCable = false;
				// scrolling right
				if (offset > 0) {
					// loop from beginning to end of patch cable list
					for (int i = 0; i < set->numPatchCables; i++) {
						// loop through patch cables until we've found a new one and select it
						// adjacent to current found patch cable (if we previously selected one)
						if (selectPatchCableAtIndex(clip, set, i, foundCurrentPatchCable)) {
							return true;
						}
					}
				}
				// scrolling left
				else if (offset < 0) {
					// loop from end to beginning of patch cable list
					for (int i = set->numPatchCables - 1; i >= 0; i--) {
						// loop through patch cables until we've found a new one and select it
						// adjacent to current found patch cable (if we previously selected one)
						if (selectPatchCableAtIndex(clip, set, i, foundCurrentPatchCable)) {
							return true;
						}
					}
				}
			}
		}
	}

	return false;
}

// this function does the actual selecting of a patch cable
// see if the patch cable selected is different from current one selected (or not selected)
// if we havent already selected a patch cable, we'll select this one
// if we selected one previously, we'll see if this one is adjacent to the previous one selected
// if it's adjacent to the previous one selected, we'll select this one
bool AutomationView::selectPatchCableAtIndex(Clip* clip, PatchCableSet* set, int32_t patchCableIndex,
                                             bool& foundCurrentPatchCable) {
	PatchCable* cable = &set->patchCables[patchCableIndex];
	// A cable onto a parked engine's param is not offered
	if (!offered(soundOf(clip),
	             deluge::project::engine_target(
	                 deluge::instruments::classic::flat_param_id(cable->destination.param_index()).value))
	         .has_value()) {
		return false;
	}
	deluge::synth::CableTarget desc = cable->destination;
	// need to add patch cable source to the descriptor so that we can get the paramId from it
	desc = desc.add_source(cable->from);

	// if we've previously selected a patch cable, we want to start scrolling from that patch cable
	// note: the reason why we can't save the patchCableIndex to make finding the previous patch
	// cable selected easier is because the patch cable array gets re-indexed as patch cables get
	// added or removed or values change. Thus you need to search for the previous patch cable to get
	// the updated index and then you can find the adjacent patch cable in the list.
	if (desc.word == runtimePairOf(clip->selectedParam).index) {
		foundCurrentPatchCable = true;
	}
	// if we found the patch cable we previously selected and we found another one
	// or we hadn't selected a patch cable previously and found a patch cable
	// select the one we found
	else if ((foundCurrentPatchCable || (runtimePairOf(clip->selectedParam).kind != params::Kind::PatchCable))
	         && (desc.word != runtimePairOf(clip->selectedParam).index)) {
		clip->lastSelectedPatchSource = cable->from;
		clip->selectedParam = deluge::bridge::pluginParamOf(params::Kind::PatchCable, desc.word);
		return true;
	}
	return false;
}

// used with SelectEncoderAction to get the next CV clip expression param
void AutomationView::selectExpressionParam(int32_t offset, Clip* clip) {
	// Start just outside the list so either direction enters at its respective end.
	int32_t id = offset > 0 ? -1 : 0;
	if (!onAutomationOverview() && runtimePairOf(clip->selectedParam).kind == params::Kind::Expression
	    && runtimePairOf(clip->selectedParam).index < kNumExpressionDimensions) {
		id = static_cast<int32_t>(runtimePairOf(clip->selectedParam).index);
	}
	id = (id + offset) % kNumExpressionDimensions;
	if (id < 0) {
		id += kNumExpressionDimensions;
	}
	clip->selectedParam = deluge::bridge::pluginParamOf(params::Kind::Expression, id);
	set_param_type(AutomationParamType::PER_SOUND);
}

// used with SelectEncoderAction to get the next midi CC
void AutomationView::selectMIDICC(int32_t offset, Clip* clip) {
	// NONE is outside the selectable range and would skip CC 0 when scrolling right.
	const int32_t from =
	    onAutomationOverview() ? (offset > 0 ? kNumCCExpression - 1 : 0) : runtimePairOf(clip->selectedParam).index;
	clip->selectedParam =
	    deluge::project::midi_cc_param(((MIDIInstrument*)clip->output)->getNextSelectableCC(from, offset));
	set_param_type(AutomationParamType::PER_SOUND);
}

// used with SelectEncoderAction to get the next parameter in the list of parameters
int32_t AutomationView::getNextSelectedParamArrayPosition(int32_t offset, int32_t lastSelectedParamArrayPosition,
                                                          int32_t numParams) {
	// Enter at the first or last parameter from the overview. Keep the offset so callers
	// can advance past parameters unavailable in the current context.
	if (onAutomationOverview()) {
		lastSelectedParamArrayPosition = offset > 0 ? -1 : 0;
	}
	int32_t idx = (lastSelectedParamArrayPosition + offset) % numParams;
	if (idx < 0) {
		idx += numParams;
	}
	return idx;
}

// used with Select Encoder action to get the X, Y grid shortcut coordinates of the parameter selected
void AutomationView::getLastSelectedParamShortcut(Clip* clip) {
	bool paramShortcutFound = false;
	const RuntimeParam selected = runtimePairOf(onArrangerView ? currentSong->selectedParam : clip->selectedParam);
	for (int32_t x = 0; x < kDisplayWidth; x++) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			if (onArrangerView) {
				std::optional<RuntimeParam> cell =
				    cellParam(OwnerPlugin::GLOBAL_EFFECTABLE, params::kGlobalParamShortcuts[x][y]);
				if (cellIndex(cell, params::Kind::UnpatchedGlobal) == selected.index) {
					currentSong->lastSelectedParamShortcutX = x;
					currentSong->lastSelectedParamShortcutY = y;
					paramShortcutFound = true;
					break;
				}
			}
			else if (clip->output->type == OutputType::MIDI_OUT) {
				if (getMIDICCForAutomation(x, y) == selected.index) {
					clip->lastSelectedParamShortcutX = x;
					clip->lastSelectedParamShortcutY = y;
					paramShortcutFound = true;
					break;
				}
			}
			else {
				// a cable selection has no shortcut of its own here, even the cables the grid holds
				const params::Kind kind = selected.kind;
				const int32_t id = selected.index;
				const std::optional<ParamTarget>& soundCell = params::kSoundParamShortcuts[x][y];
				std::optional<RuntimeParam> sound =
				    cellParam(OwnerPlugin::INSTRUMENT, soundCell ? offered(soundOf(clip), *soundCell) : std::nullopt);
				std::optional<RuntimeParam> global =
				    cellParam(OwnerPlugin::GLOBAL_EFFECTABLE, params::kGlobalParamShortcuts[x][y]);
				std::optional<RuntimeParam> expression =
				    cellParam(OwnerPlugin::INSTRUMENT, params::expressionShortcut(x, y));
				if ((kind == params::Kind::Patched && cellIndex(sound, kind) == id)
				    || (kind == params::Kind::UnpatchedSound && cellIndex(sound, kind) == id)
				    || (kind == params::Kind::UnpatchedGlobal && cellIndex(global, kind) == id)
				    || (kind == params::Kind::Expression && cellIndex(expression, kind) == id)
				    || (kind == params::Kind::Arp && (cellIndex(sound, kind) == id || cellIndex(global, kind) == id))) {
					clip->lastSelectedParamShortcutX = x;
					clip->lastSelectedParamShortcutY = y;
					paramShortcutFound = true;
					break;
				}
			}
		}
		if (paramShortcutFound) {
			break;
		}
	}
	if (!paramShortcutFound) {
		if (onArrangerView) {
			currentSong->lastSelectedParamShortcutX = kNoSelection;
			currentSong->lastSelectedParamShortcutY = kNoSelection;
		}
		else {
			clip->lastSelectedParamShortcutX = kNoSelection;
			clip->lastSelectedParamShortcutY = kNoSelection;
		}
	}
}

void AutomationView::getLastSelectedParamArrayPosition(Clip* clip) {
	Output* output = clip->output;
	OutputType outputType = output->type;

	// if you're in arranger view or in a non-midi, non-cv clip (e.g. audio, synth, kit)
	if (onArrangerView || outputType != OutputType::CV) {
		// if you're in a audio clip, a kit with affect entire enabled, or in arranger view
		if (onArrangerView || (outputType == OutputType::AUDIO)
		    || (outputType == OutputType::KIT && getAffectEntire())) {
			getLastSelectedGlobalParamArrayPosition(clip);
		}
		// if you're a synth or a kit (with affect entire off and a drum selected)
		else if (outputType == OutputType::SYNTH
		         || (outputType == OutputType::KIT && ((Kit*)output)->selected_drum()
		             && ((Kit*)output)->selected_drum()->type == DrumType::SOUND)) {
			getLastSelectedNonGlobalParamArrayPosition(clip);
		}
	}
}

void AutomationView::getLastSelectedNonGlobalParamArrayPosition(Clip* clip) {
	for (auto idx = 0; idx < kNumNonGlobalParamsForAutomation; idx++) {
		const std::optional<ParamTarget> target = offered(soundOf(clip), params::kSoundParamsForAutomation[idx]);
		if (!target) {
			continue;
		}
		auto [kind, id] = soundParam(*target);

		if ((id == runtimePairOf(clip->selectedParam).index) && (kind == runtimePairOf(clip->selectedParam).kind)) {
			clip->lastSelectedParamArrayPosition = idx;
			break;
		}
	}
}

void AutomationView::getLastSelectedGlobalParamArrayPosition(Clip* clip) {
	for (auto idx = 0; idx < kNumGlobalParamsForAutomation; idx++) {

		auto [kind, id] = globalParam(params::kGlobalParamsForAutomation[idx]);

		if (onArrangerView) {
			if ((id == runtimePairOf(currentSong->selectedParam).index)
			    && (kind == runtimePairOf(currentSong->selectedParam).kind)) {
				currentSong->lastSelectedParamArrayPosition = idx;
				break;
			}
		}
		else {
			if ((id == runtimePairOf(clip->selectedParam).index) && (kind == runtimePairOf(clip->selectedParam).kind)) {
				clip->lastSelectedParamArrayPosition = idx;
				break;
			}
		}
	}
}

// called by melodic_instrument.cpp or kit.cpp
void AutomationView::noteRowChanged(InstrumentClip* clip, NoteRow* noteRow) {
	views::clip_note_row_changed(clip, noteRow);
}

// called by playback_handler.cpp
void AutomationView::notifyPlaybackBegun() {
	if (!onArrangerView && getCurrentClip()->type != ClipType::AUDIO) {
		views::clip_reassess_all_audition_status();
	}
}

// resets the Parameter Selection which sends you back to the Automation Overview screen
// these values are saved on a clip basis
void AutomationView::initParameterSelection(bool updateDisplay) {
	resetShortcutBlinking();
	initPadSelection();

	if (onArrangerView) {
		currentSong->selectedParam.reset();
		currentSong->lastSelectedParamShortcutX = kNoSelection;
		currentSong->lastSelectedParamShortcutY = kNoSelection;
		currentSong->lastSelectedParamArrayPosition = 0;
	}
	else {
		Clip* clip = getCurrentClip();
		clip->selectedParam.reset();
		clip->lastSelectedParamShortcutX = kNoSelection;
		clip->lastSelectedParamShortcutY = kNoSelection;
		clip->lastSelectedPatchSource = PatchSource::None;
		clip->lastSelectedParamArrayPosition = 0;

		// if you're on automation overview, turn led off if it's on
		if (clip->type == ClipType::INSTRUMENT && ((InstrumentClip*)clip)->wrapEditing) {
			indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, false);
		}
	}

	set_param_type(AutomationParamType::PER_SOUND);

	// if we're going back to the Automation Overview, set the display to show "Automation Overview"
	// and update the knob indicator levels to match the master FX button selected
	display->cancelPopup();
	view.setKnobIndicatorLevels();
	view.setModLedStates();
	if (updateDisplay) {
		renderDisplay();
	}
}

void AutomationView::endAutomationEditPadPresses() {
	// Automation records contain value-pad rows, so do not reassess note audition for these rows.
	for (uint8_t i = 0; i < note_edit::kSlots; i++) {
		views::clip_end_edit_pad_press(i);
	}
	views::clip_check_all_edit_pad_presses_ended();
}

// exit pad selection mode, reset pad press statuses
void AutomationView::initPadSelection() {
	padSelectionOn = false;
	multiPadPressSelected = false;
	multiPadPressActive = false;
	middlePadPressSelected = false;
	leftPadSelectedX = kNoSelection;
	rightPadSelectedX = kNoSelection;
	lastPadSelectedKnobPos = kNoSelection;

	resetPadSelectionShortcutBlinking();
}

void AutomationView::initInterpolation() {
	interpolationBefore = false;
	interpolationAfter = false;
}

// get's the modelstack for the parameters that are being edited
// the model stack differs for SYNTH's, KIT's, MIDI, and Audio clip's
ModelStackWithAutoParam* AutomationView::getModelStackWithParamForClip(ModelStackWithTimelineCounter* modelStack,
                                                                       Clip* clip, bool forEdit, int32_t paramID,
                                                                       params::Kind paramKind) {
	// A MIDI output names its lanes by number, whatever the pair's kind.
	if (clip->output->type == OutputType::MIDI_OUT) {
		const int32_t cc = paramID == kNoParamID ? runtimePairOf(clip->selectedParam).index : paramID;
		return getModelStackWithParamForClip(modelStack, clip, forEdit, deluge::project::midi_cc_param(cc));
	}
	const std::optional<PluginParam> param =
	    paramID == kNoParamID ? clip->selectedParam : deluge::bridge::pluginParamOf(paramKind, paramID);
	return param ? getModelStackWithParamForClip(modelStack, clip, forEdit, *param) : nullptr;
}

ModelStackWithAutoParam* AutomationView::getModelStackWithParamForClip(ModelStackWithTimelineCounter* modelStack,
                                                                       Clip* clip, bool forEdit,
                                                                       const PluginParam& param) {
	// In the settings menu the menu's mod controllables aren't set up, so only the sound menu's stack is used.
	return clip->output->getModelStackWithParam(modelStack, clip, param.target, getAffectEntire(),
	                                            deluge::gui::ui::soundMenuOpen(), forEdit);
}

ModelStackWithAutoParam* AutomationView::laneFor(ModelStackWithTimelineCounter* modelStack, Clip* clip,
                                                 OwnerPlugin owner, ParamTarget target) {
	return getModelStackWithParamForClip(modelStack, clip, false, PluginParam{.plugin = owner, .target = target});
}

void AutomationView::selectParam(ModelStackWithAutoParam* modelStack, bool clipMinder, PatchSource patchSource) {
	int32_t knobPos = getAutomationParameterKnobPos(modelStack, view.modPos()) + kKnobPosOffset;
	setAutomationKnobIndicatorLevels(modelStack, knobPos, knobPos);

	int32_t p = modelStack->paramId;
	params::Kind kind = modelStack->paramCollection->getParamKind();

	Clip* clip = getCurrentClip();

	if (clipMinder) {
		clip->selectedParam = deluge::bridge::pluginParamOf(kind, p);
		clip->lastSelectedOutputType = clip->output->type;
		clip->lastSelectedPatchSource = patchSource;
		clip->lastSelectedParamShortcutX = kNoSelection;
		clip->lastSelectedParamShortcutY = kNoSelection;
		clip->lastSelectedParamArrayPosition = 0;
	}
	else {
		currentSong->selectedParam = deluge::bridge::pluginParamOf(kind, p);
		currentSong->lastSelectedParamShortcutX = kNoSelection;
		currentSong->lastSelectedParamShortcutY = kNoSelection;
		currentSong->lastSelectedParamArrayPosition = 0;
		onArrangerView = true;
	}
	// not blinking any shortcuts for patch cables
	// no scroll selection for patch cables
	if (kind != params::Kind::PatchCable) {
		getLastSelectedParamShortcut(clip);
		getLastSelectedParamArrayPosition(clip);
	}

	set_param_type(AutomationParamType::PER_SOUND);
}

bool AutomationView::laneAwaitsCable(const ModelStackWithAutoParam* modelStack) {
	return modelStack != nullptr && modelStack->autoParam == nullptr && modelStack->paramCollection != nullptr
	       && modelStack->paramCollection->getParamKind() == params::Kind::PatchCable;
}

// this function obtains a parameters value and converts it to a knobPos
// the knobPos is used for rendering the current parameter values in the automation editor
// it's also used for obtaining the start and end position values for a multi pad press
// and also used for increasing/decreasing parameter values with the mod encoders
int32_t AutomationView::getAutomationParameterKnobPos(ModelStackWithAutoParam* modelStack, uint32_t squareStart) {
	return automationEditorLayoutModControllable.getAutomationParameterKnobPos(modelStack, squareStart);
}

// sets both knob indicators to the same value when pressing single pad,
// deleting automation, or displaying current parameter value
// multi pad presses don't use this function
void AutomationView::setAutomationKnobIndicatorLevels(ModelStackWithAutoParam* modelStack, int32_t knobPosLeft,
                                                      int32_t knobPosRight) {
	automationEditorLayoutModControllable.setAutomationKnobIndicatorLevels(modelStack, knobPosLeft, knobPosRight);
}

// calculates the length of the arrangement timeline, clip or the length of the kit row
// if you're in a synth clip, kit clip with affect entire enabled or midi clip it returns clip length
// if you're in a kit clip with affect entire disabled and a row selected, it returns kit row length
int32_t AutomationView::getEffectiveLength(ModelStackWithTimelineCounter* modelStack) {
	Clip* clip = getCurrentClip();
	OutputType outputType = clip->output->type;

	int32_t effectiveLength = 0;

	if (onArrangerView) {
		effectiveLength = arrangerView.getMaxLength();
	}
	else if (outputType == OutputType::KIT && !getAffectEntire()) {
		// The selected drum's row's length, or the clip's with no row
		auto* kit = static_cast<Kit*>(clip->output);
		Drum* selected = kit->selected_drum();
		ModelStackWithNoteRow* modelStackWithNoteRow =
		    selected != nullptr && selected->lane()
		        ? deluge::bridge::drum_stack_on(*modelStack, *kit, static_cast<InstrumentClip*>(clip),
		                                        *selected->lane())
		        : nullptr;
		effectiveLength =
		    modelStackWithNoteRow != nullptr ? modelStackWithNoteRow->getLoopLength() : clip->loopLength();
	}
	else {
		// this will differ for a kit when in note row mode
		effectiveLength = clip->loopLength();
	}

	return effectiveLength;
}

uint32_t AutomationView::getMaxLength() {
	if (onArrangerView) {
		return arrangerView.getMaxLength();
	}
	else {
		return getCurrentClip()->getMaxLength();
	}
}

uint32_t AutomationView::getMaxZoom() {
	if (onArrangerView) {
		return arrangerView.getMaxZoom();
	}
	else {
		return getCurrentClip()->getMaxZoom();
	}
}

int32_t AutomationView::getNavSysId() const {
	if (onArrangerView) {
		return NAVIGATION_ARRANGEMENT;
	}
	else {
		return NAVIGATION_CLIP;
	}
}

// used to render automation overview
// used to handle pad actions on automation overview
// used to disable certain actions on the automation overview screen
// e.g. doubling clip length, editing clip length
bool AutomationView::onAutomationOverview() {
	return (!inAutomationEditor() && !inNoteEditor());
}

bool AutomationView::inAutomationEditor() {
	if (onArrangerView) {
		if (runtimePairOf(currentSong->selectedParam).index == params::kNoParamID) {
			return false;
		}
	}
	else if (runtimePairOf(getCurrentClip()->selectedParam).index == params::kNoParamID) {
		return false;
	}

	return true;
}

void AutomationView::setAutomationParamType() {
	AutomationParamType type = AutomationParamType::PER_SOUND;
	if (!onArrangerView && !inAutomationEditor()) {
		Clip* clip = getCurrentClip();
		if (deluge::gui::shell_host::velocity_shortcut_at(clip->lastSelectedParamShortcutX,
		                                                  clip->lastSelectedParamShortcutY)) {
			type = AutomationParamType::NOTE_VELOCITY;
		}
	}
	set_param_type(type);
}

void AutomationView::set_param_type(AutomationParamType type) {
	automationParamType = type;
	take_note_edits();
}

void AutomationView::take_note_edits() {
	if (getRootUI() == this) {
		note_edit::take(inNoteEditor() ? note_edit::Surface::AUTOMATION_NOTES : note_edit::Surface::AUTOMATION_PARAMS);
	}
}

// used to check if we're automating a note row specific param type
// e.g. velocity, probability, poly expression, etc.
bool AutomationView::inNoteEditor() {
	return (automationParamType != AutomationParamType::PER_SOUND);
}

// used to determine the affect entire context
bool AutomationView::getAffectEntire() {
	// arranger view always uses affect entire
	if (onArrangerView) {
		return true;
	}
	// are you in the sound menu for a kit?
	else if (getCurrentOutputType() == OutputType::KIT && deluge::gui::ui::soundMenuOpen()) {
		// if you're in the kit global FX menu, the menu context is the same as if affect entire is enabled
		if (deluge::gui::ui::menuKitGlobalFx()) {
			return true;
		}
		// otherwise you're in the kit row context which is the same as if affect entire is disabled
		else {
			return false;
		}
	}
	// otherwise if you're not in the kit sound menu, use the clip affect entire state; an audio clip always affects
	// its entire clip
	InstrumentClip* clip = getCurrentInstrumentClip();
	return clip == nullptr || clip->affectEntire;
}

void AutomationView::blinkShortcuts() {
	if (getCurrentUI() == &automationView) {
		int32_t lastSelectedParamShortcutX = kNoSelection;
		int32_t lastSelectedParamShortcutY = kNoSelection;
		if (onArrangerView) {
			lastSelectedParamShortcutX = currentSong->lastSelectedParamShortcutX;
			lastSelectedParamShortcutY = currentSong->lastSelectedParamShortcutY;
		}
		else {
			Clip* clip = getCurrentClip();
			lastSelectedParamShortcutX = clip->lastSelectedParamShortcutX;
			lastSelectedParamShortcutY = clip->lastSelectedParamShortcutY;
		}
		// if a Param has been selected for editing, blink its shortcut pad
		if (lastSelectedParamShortcutX != kNoSelection) {
			if (!parameterShortcutBlinking) {
				padShortcutBlink.setup(lastSelectedParamShortcutX, lastSelectedParamShortcutY, 10);
				padShortcutBlink.blink();

				parameterShortcutBlinking = true;
			}
		}
		// unset previously set blink timers if not editing a parameter
		else {
			resetParameterShortcutBlinking();
		}
	}
	if (interpolation && !inNoteEditor()) {
		if (!interpolationShortcutBlinking) {
			blinkInterpolationShortcut();
		}
	}
	else {
		resetInterpolationShortcutBlinking();
	}
	if (padSelectionOn) {
		blinkPadSelectionShortcut();
	}
	else {
		resetPadSelectionShortcutBlinking();
	}
	if (inNoteEditor()) {
		if (!note_edit::blinking()) {
			views::clip_blink_selected_row();
		}
	}
	else {
		views::clip_reset_selected_row_blinking();
	}
}

void AutomationView::resetShortcutBlinking() {
	padShortcutBlink.resetSources();
	resetParameterShortcutBlinking();
	resetInterpolationShortcutBlinking();
	resetPadSelectionShortcutBlinking();
	views::clip_reset_selected_row_blinking();
}

// created this function to undo any existing parameter shortcut blinking so that it doesn't get
// rendered in automation view also created it so that you can reset blinking when a parameter is
// deselected or when you enter/exit automation view
void AutomationView::resetParameterShortcutBlinking() {
	uiTimerManager.unsetTimer(TimerName::SHORTCUT_BLINK);
	parameterShortcutBlinking = false;
}

// created this function to undo any existing interpolation shortcut blinking so that it doesn't get
// rendered in automation view also created it so that you can reset blinking when interpolation is
// turned off or when you enter/exit automation view
void AutomationView::resetInterpolationShortcutBlinking() {
	uiTimerManager.unsetTimer(TimerName::INTERPOLATION_SHORTCUT_BLINK);
	interpolationShortcutBlinking = false;
}

void AutomationView::blinkInterpolationShortcut() {
	PadLEDs::flashMainPad(kInterpolationShortcutX, kInterpolationShortcutY);
	uiTimerManager.setTimer(TimerName::INTERPOLATION_SHORTCUT_BLINK, 3000);
	interpolationShortcutBlinking = true;
}

// used to blink waveform shortcut when in pad selection mode
void AutomationView::resetPadSelectionShortcutBlinking() {
	uiTimerManager.unsetTimer(TimerName::PAD_SELECTION_SHORTCUT_BLINK);
	padSelectionShortcutBlinking = false;
}

void AutomationView::blinkPadSelectionShortcut() {
	PadLEDs::flashMainPad(kPadSelectionShortcutX, kPadSelectionShortcutY);
	uiTimerManager.setTimer(TimerName::PAD_SELECTION_SHORTCUT_BLINK, 3000);
	padSelectionShortcutBlinking = true;
}
