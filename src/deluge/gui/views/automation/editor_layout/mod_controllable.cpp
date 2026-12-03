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

#include "gui/views/automation/editor_layout/mod_controllable.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/automation_lanes.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/views/instrument_clip_helpers.h"
#include "gui/views/view.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "instruments/classic/cables.h"
#include "model/clip/clip.h"
#include "model/edits/edit.h"
#include "model/edits/param_address_for.h"
#include "model/edits/set_param_value.h"
#include "model/instrument/midi_instrument.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "project/interpolation.h"
#include "util/etl_string.h"

using namespace deluge;

// namespace deluge::gui::views::automation::editor_layout {

namespace params = deluge::modulation::params;
namespace note_edit = deluge::gui::ui::note_edit;

using namespace deluge::gui;

using deluge::bridge::runtimePairOf;

namespace {

/// @brief The gold knobs' owner's effects, or nullopt.
std::optional<deluge::model::EffectsOwner> knobOwner() {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* stack = view.knobOwnerStack(memory);
	return stack != nullptr ? deluge::model::effects_owner_of(stack->owner) : std::nullopt;
}

/// The editor's window over its timeline, as the lane edits take it.
deluge::ui::scenes::bind::LaneWindow laneWindow(int32_t xScroll, int32_t xZoom) {
	return {.x_scroll = xScroll,
	        .x_zoom = static_cast<uint32_t>(xZoom),
	        .triplets_on = currentSong->persistentView.tripletsOn,
	        .triplets_level = currentSong->persistentView.tripletsLevel};
}

/// An address naming no lane, for an edit with no param selected: the edits answer it as main answers a missing lane.
constexpr deluge::project::ParamAddress kNoLane =
    deluge::project::ParamAddress::of(deluge::project::OwnerId::clip(UINT32_MAX), {});

} // namespace

using deluge::gui::shell_host::automation::kParamNodeWidth;

// VU meter style colours for the automation editor

const RGB rowColour[kDisplayHeight] = {{0, 255, 0},   {36, 219, 0}, {73, 182, 0}, {109, 146, 0},
                                       {146, 109, 0}, {182, 73, 0}, {219, 36, 0}, {255, 0, 0}};

const RGB rowTailColour[kDisplayHeight] = {{2, 53, 2},  {9, 46, 2},  {17, 38, 2}, {24, 31, 2},
                                           {31, 24, 2}, {38, 17, 2}, {46, 9, 2},  {53, 2, 2}};

const RGB rowBlurColour[kDisplayHeight] = {{71, 111, 71}, {72, 101, 66}, {73, 90, 62}, {74, 80, 57},
                                           {76, 70, 53},  {77, 60, 48},  {78, 49, 44}, {79, 39, 39}};

const RGB rowBipolarDownColour[kDisplayHeight / 2] = {{255, 0, 0}, {182, 73, 0}, {73, 182, 0}, {0, 255, 0}};

const RGB rowBipolarDownTailColour[kDisplayHeight / 2] = {{53, 2, 2}, {38, 17, 2}, {17, 38, 2}, {2, 53, 2}};

const RGB rowBipolarDownBlurColour[kDisplayHeight / 2] = {{79, 39, 39}, {77, 60, 48}, {73, 90, 62}, {71, 111, 71}};

// lookup tables for the values that are set when you press the pads in each row of the grid
const int32_t nonPatchCablePadPressValues[kDisplayHeight] = {0, 18, 37, 55, 73, 91, 110, 128};
const int32_t patchCablePadPressValues[kDisplayHeight] = {-128, -90, -60, -30, 30, 60, 90, 128};

// lookup tables for the min value of each pad's value range used to display automation on each row of the grid
const int32_t nonPatchCableMinPadDisplayValues[kDisplayHeight] = {0, 17, 33, 49, 65, 81, 97, 113};
const int32_t patchCableMinPadDisplayValues[kDisplayHeight] = {-128, -96, -64, -32, 1, 33, 65, 97};

// lookup tables for the max value of each pad's value range used to display automation on each row of the grid
const int32_t nonPatchCableMaxPadDisplayValues[kDisplayHeight] = {16, 32, 48, 64, 80, 96, 112, 128};
const int32_t patchCableMaxPadDisplayValues[kDisplayHeight] = {-97, -65, -33, -1, 32, 64, 96, 128};

// summary of pad ranges and press values (format: MIN < PRESS < MAX)
// patch cable:
// y = 7 ::   97 <  128 < 128
// y = 6 ::   65 <   90 <  96
// y = 5 ::   33 <   60 <  64
// y = 4 ::    1 <   30 <  32
// y = 3 ::  -32 <  -30 <  -1
// y = 2 ::  -64 <  -60 < -33
// y = 1 ::  -96 <  -90 < -65
// y = 0 :: -128 < -128 < -97

// non-patch cable:
// y = 7 :: 113 < 128 < 128
// y = 6 ::  97 < 110 < 112
// y = 5 ::  81 <  91 <  96
// y = 4 ::  65 <  73 <  80
// y = 3 ::  49 <  55 <  64
// y = 2 ::  33 <  37 <  48
// y = 1 ::  17 <  18 <  32
// y = 0 ::  0  <   0 <  16

PLACE_SDRAM_DATA AutomationEditorLayoutModControllable automationEditorLayoutModControllable{};

// gets the length of the clip, renders the pads corresponding to current parameter values set up to the
// clip length renders the undefined area of the clip that the user can't interact with
void AutomationEditorLayoutModControllable::renderAutomationEditor(
    ModelStackWithAutoParam* modelStackWithParam, Clip* clip, RGB image[][kDisplayWidth + kSideBarWidth],
    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t renderWidth, int32_t xScroll, uint32_t xZoom,
    int32_t effectiveLength, int32_t xDisplay, bool drawUndefinedArea, params::Kind kind, bool isBipolar) {
	if (modelStackWithParam && modelStackWithParam->autoParam) {
		renderAutomationColumn(modelStackWithParam, image, occupancyMask, effectiveLength, xDisplay,
		                       modelStackWithParam->autoParam->isAutomated(*modelStackWithParam->doc()), xScroll, xZoom,
		                       kind, isBipolar);
	}
	else if (AutomationView::laneAwaitsCable(modelStackWithParam)) {
		renderAutomationColumn(modelStackWithParam, image, occupancyMask, effectiveLength, xDisplay, false, xScroll,
		                       xZoom, kind, isBipolar);
	}
	if (drawUndefinedArea) {
		renderUndefinedArea(xScroll, xZoom, effectiveLength, image, occupancyMask, renderWidth,
		                    getAutomationView()->toTimelineView(), currentSong->persistentView.tripletsOn, xDisplay);
	}
}

/// render each square in each column of the automation editor grid
void AutomationEditorLayoutModControllable::renderAutomationColumn(
    ModelStackWithAutoParam* modelStackWithParam, RGB image[][kDisplayWidth + kSideBarWidth],
    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t lengthToDisplay, int32_t xDisplay, bool isAutomated,
    int32_t xScroll, int32_t xZoom, params::Kind kind, bool isBipolar) {

	uint32_t squareStart = getMiddlePosFromSquare(xDisplay, lengthToDisplay, xScroll, xZoom);
	int32_t knobPos = getAutomationParameterKnobPos(modelStackWithParam, squareStart) + kKnobPosOffset;

	// iterate through each square
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (isBipolar) {
			renderAutomationBipolarSquare(image, occupancyMask, xDisplay, yDisplay, isAutomated, kind, knobPos);
		}
		else {
			renderAutomationUnipolarSquare(image, occupancyMask, xDisplay, yDisplay, isAutomated, knobPos);
		}
	}
}

/// render column for bipolar params - e.g. pan, pitch, patch cable
void AutomationEditorLayoutModControllable::renderAutomationBipolarSquare(
    RGB image[][kDisplayWidth + kSideBarWidth], uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth],
    int32_t xDisplay, int32_t yDisplay, bool isAutomated, params::Kind kind, int32_t knobPos) {
	RGB& pixel = image[yDisplay][xDisplay];

	int32_t middleKnobPos;

	// for patch cable that has a range of -128 to + 128, the middle point is 0
	if (kind == params::Kind::PATCH_CABLE) {
		middleKnobPos = 0;
	}
	// for non-patch cable that has a range of 0 to 128, the middle point is 64
	else {
		middleKnobPos = 64;
	}

	// if it's bipolar, only render grid rows above or below middle value
	if (((knobPos > middleKnobPos) && (yDisplay < 4)) || ((knobPos < middleKnobPos) && (yDisplay > 3))) {
		pixel = colours::black; // erase pad
		return;
	}

	bool doRender = false;

	// determine whether or not you should render a row based on current value
	if (knobPos != middleKnobPos) {
		if (kind == params::Kind::PATCH_CABLE) {
			if (knobPos > middleKnobPos) {
				doRender = (knobPos >= patchCableMinPadDisplayValues[yDisplay]);
			}
			else {
				doRender = (knobPos <= patchCableMaxPadDisplayValues[yDisplay]);
			}
		}
		else {
			if (knobPos > middleKnobPos) {
				doRender = (knobPos >= nonPatchCableMinPadDisplayValues[yDisplay]);
			}
			else {
				doRender = (knobPos <= nonPatchCableMaxPadDisplayValues[yDisplay]);
			}
		}
	}

	// render automation lane
	if (doRender) {
		if (isAutomated) { // automated, render bright colour
			if (knobPos > middleKnobPos) {
				pixel = rowBipolarDownColour[-yDisplay + 7];
			}
			else {
				pixel = rowBipolarDownColour[yDisplay];
			}
		}
		else { // not automated, render less bright tail colour
			if (knobPos > middleKnobPos) {
				pixel = rowBipolarDownTailColour[-yDisplay + 7];
			}
			else {
				pixel = rowBipolarDownTailColour[yDisplay];
			}
		}
		occupancyMask[yDisplay][xDisplay] = 64;
	}
	else {
		pixel = colours::black; // erase pad
	}

	// pad selection mode, render cursor
	if (getPadSelectionOn() && ((xDisplay == getLeftPadSelectedX()) || (xDisplay == getRightPadSelectedX()))) {
		if (doRender) {
			if (knobPos > middleKnobPos) {
				pixel = rowBipolarDownBlurColour[-yDisplay + 7];
			}
			else {
				pixel = rowBipolarDownBlurColour[yDisplay];
			}
		}
		else {
			pixel = colours::grey;
		}
		occupancyMask[yDisplay][xDisplay] = 64;
	}
}

/// render column for unipolar params (e.g. not pan, pitch, or patch cables)
void AutomationEditorLayoutModControllable::renderAutomationUnipolarSquare(
    RGB image[][kDisplayWidth + kSideBarWidth], uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth],
    int32_t xDisplay, int32_t yDisplay, bool isAutomated, int32_t knobPos) {
	RGB& pixel = image[yDisplay][xDisplay];

	// determine whether or not you should render a row based on current value
	bool doRender = false;
	if (knobPos) {
		doRender = (knobPos >= nonPatchCableMinPadDisplayValues[yDisplay]);
	}

	// render square
	if (doRender) {
		if (isAutomated) { // automated, render bright colour
			pixel = rowColour[yDisplay];
		}
		else { // not automated, render less bright tail colour
			pixel = rowTailColour[yDisplay];
		}
		occupancyMask[yDisplay][xDisplay] = 64;
	}
	else {
		pixel = colours::black; // erase pad
	}

	// pad selection mode, render cursor
	if (getPadSelectionOn() && ((xDisplay == getLeftPadSelectedX()) || (xDisplay == getRightPadSelectedX()))) {
		if (doRender) {
			pixel = rowBlurColour[yDisplay];
		}
		else {
			pixel = colours::grey;
		}
		occupancyMask[yDisplay][xDisplay] = 64;
	}
}

void AutomationEditorLayoutModControllable::renderAutomationEditorDisplay(
    deluge::hid::display::oled_canvas::Canvas& canvas, Clip* clip, OutputType outputType, int32_t knobPosLeft,
    int32_t knobPosRight) {
	// display parameter name
	etl::string<30> parameterName;
	getAutomationParameterName(clip, outputType, parameterName);

#if OLED_MAIN_HEIGHT_PIXELS == 64
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 12;
#else
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 3;
#endif
	canvas.drawStringCentredShrinkIfNecessary(parameterName.c_str(), yPos, kTextSpacingX, kTextSpacingY);

	// display automation status
	yPos = yPos + 12;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* modelStackWithParam = nullptr;

	if (getOnArrangerView()) {
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);

		modelStackWithParam =
		    currentSong->selectedParam
		        ? currentSong->getModelStackWithParam(modelStackWithThreeMainThings, currentSong->selectedParam->target)
		        : nullptr;
	}
	else {
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		modelStackWithParam = getModelStackWithParamForClip(modelStack, clip, false);
	}

	char const* isAutomated = l10n::get(l10n::String::STRING_FOR_AUTOMATION_OFF);

	// check if Parameter is currently automated so that the automation status can be drawn on
	// the screen with the Parameter Name
	if (modelStackWithParam && modelStackWithParam->autoParam) {
		if (modelStackWithParam->autoParam->isAutomated(*modelStackWithParam->doc())) {
			isAutomated = l10n::get(l10n::String::STRING_FOR_AUTOMATION_ON);
		}
	}

	canvas.drawStringCentred(isAutomated, yPos, kTextSpacingX, kTextSpacingY);

	// display parameter value
	yPos = yPos + 12;

	if (knobPosRight != kNoSelection) {
		char bufferLeft[10];
		bufferLeft[0] = 'L';
		bufferLeft[1] = ':';
		bufferLeft[2] = ' ';
		intToString(knobPosLeft, &bufferLeft[3]);
		canvas.drawString(bufferLeft, 0, yPos, kTextSpacingX, kTextSpacingY);

		char bufferRight[10];
		bufferRight[0] = 'R';
		bufferRight[1] = ':';
		bufferRight[2] = ' ';
		intToString(knobPosRight, &bufferRight[3]);
		canvas.drawStringAlignRight(bufferRight, yPos, kTextSpacingX, kTextSpacingY);
	}
	else {
		char buffer[5];
		intToString(knobPosLeft, buffer);
		canvas.drawStringCentred(buffer, yPos, kTextSpacingX, kTextSpacingY);
	}
}

// get's the name of the Parameter being edited so it can be displayed on the screen
void AutomationEditorLayoutModControllable::getAutomationParameterName(Clip* clip, OutputType outputType,
                                                                       etl::istring& parameterName) {
	if (getOnArrangerView() || outputType != OutputType::MIDI_OUT) {
		params::Kind lastSelectedParamKind = params::Kind::NONE;
		int32_t lastSelectedParamID = params::kNoParamID;
		PatchSource lastSelectedPatchSource = PatchSource::NONE;
		if (getOnArrangerView()) {
			lastSelectedParamKind = runtimePairOf(currentSong->selectedParam).kind;
			lastSelectedParamID = runtimePairOf(currentSong->selectedParam).index;
		}
		else {
			lastSelectedParamKind = runtimePairOf(clip->selectedParam).kind;
			lastSelectedParamID = runtimePairOf(clip->selectedParam).index;
			lastSelectedPatchSource = clip->lastSelectedPatchSource;
		}
		if (lastSelectedParamKind == params::Kind::PATCH_CABLE) {
			// a range cable (onto another cable's depth) also names the source of the innermost cable, the one
			// onto the param
			PatchSource source2 = PatchSource::NONE;
			std::optional<deluge::project::ParamTarget> cable = deluge::bridge::targetOf(
			    deluge::bridge::OwnerPlugin::INSTRUMENT, params::Kind::PATCH_CABLE, lastSelectedParamID);
			if (cable) {
				std::optional<deluge::instruments::classic::CableRoute> route =
				    deluge::instruments::classic::cable_route(cable->id);
				if (route && deluge::instruments::classic::is_cable_depth(route->destination)) {
					while (std::optional<deluge::instruments::classic::CableRoute> inner =
					           deluge::instruments::classic::cable_route(route->destination)) {
						route = inner;
					}
					source2 = route->source;
				}
			}

			parameterName.append(sourceToStringShort(lastSelectedPatchSource));

			parameterName.append(" -> ");

			if (source2 != PatchSource::NONE) {
				parameterName.append(sourceToStringShort(source2));
				parameterName.append(" -> ");
			}

			const std::optional<deluge::model::EffectsOwner> owner = knobOwner();
			parameterName.append(params::getPatchedParamShortName(lastSelectedParamID, owner ? &*owner : nullptr));
		}
		else {
			const std::optional<deluge::model::EffectsOwner> owner = knobOwner();
			parameterName.append(deluge::modulation::params::getParamDisplayName(
			    lastSelectedParamKind, lastSelectedParamID, owner ? &*owner : nullptr));
		}
	}
	else {
		((MIDIInstrument*)clip->output)->appendCCName(parameterName, runtimePairOf(clip->selectedParam).index);
	}
}

/// toggle automation interpolation on / off
bool AutomationEditorLayoutModControllable::toggleAutomationInterpolation() {
	if (getInterpolation()) {
		getInterpolation() = false;
		resetInterpolationShortcutBlinking();

		display->displayPopup(l10n::get(l10n::String::STRING_FOR_INTERPOLATION_DISABLED));
	}
	else {
		getInterpolation() = true;
		blinkInterpolationShortcut();

		display->displayPopup(l10n::get(l10n::String::STRING_FOR_INTERPOLATION_ENABLED));
	}
	return true;
}

/// toggle automation pad selection mode on / off
bool AutomationEditorLayoutModControllable::toggleAutomationPadSelectionMode(
    ModelStackWithAutoParam* modelStackWithParam, int32_t effectiveLength, int32_t xScroll, int32_t xZoom) {
	// enter/exit pad selection mode
	if (getPadSelectionOn()) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_PAD_SELECTION_OFF));

		initPadSelection();
		displayAutomation(true, true);
	}
	else {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_PAD_SELECTION_ON));

		getPadSelectionOn() = true;
		blinkPadSelectionShortcut();

		getMultiPadPressSelected() = false;
		getMultiPadPressActive() = false;

		// display only left cursor initially
		getLeftPadSelectedX() = 0;
		getRightPadSelectedX() = kNoSelection;

		uint32_t squareStart = getMiddlePosFromSquare(getLeftPadSelectedX(), effectiveLength, xScroll, xZoom);

		updateAutomationModPosition(modelStackWithParam, squareStart, true, true);
	}
	uiNeedsRendering(getAutomationView());
	return true;
}

// automation edit pad action
// handles single and multi pad presses for automation editing
// holds pad presses in the note-edit session, through the instrument clip view
void AutomationEditorLayoutModControllable::automationEditPadAction(ModelStackWithAutoParam* modelStackWithParam,
                                                                    Clip* clip, int32_t xDisplay, int32_t yDisplay,
                                                                    int32_t velocity, int32_t effectiveLength,
                                                                    int32_t xScroll, int32_t xZoom) {
	// If button down
	if (velocity) {
		// If this is a automation-length-edit press...
		// needed for Automation
		if (note_edit::count() == 1) {

			int32_t firstPadX = 255;
			int32_t firstPadY = 255;

			// Find that original press
			for (uint8_t i = 0; i < note_edit::kSlots; i++) {
				if (const std::optional<note_edit::Press> press = note_edit::at(i)) {

					firstPadX = press->x;
					firstPadY = press->y;

					break;
				}
			}

			if (firstPadX != 255 && firstPadY != 255) {
				if (firstPadX != xDisplay) {
					recordAutomationSinglePadPress(xDisplay, yDisplay);

					getMultiPadPressSelected() = true;
					getMultiPadPressActive() = true;

					// the long press logic calculates and renders the interpolation as if the press was
					// entered in a forward fashion (where the first pad is to the left of the second
					// pad). if the user happens to enter a long press backwards then we fix that entry
					// by re-ordering the pad presses so that it is forward again
					getLeftPadSelectedX() = firstPadX > xDisplay ? xDisplay : firstPadX;
					getLeftPadSelectedY() = firstPadX > xDisplay ? yDisplay : firstPadY;
					getRightPadSelectedX() = firstPadX > xDisplay ? firstPadX : xDisplay;
					getRightPadSelectedY() = firstPadX > xDisplay ? firstPadY : yDisplay;

					// if you're not in pad selection mode, allow user to enter a long press
					if (!getPadSelectionOn()) {
						handleAutomationMultiPadPress(modelStackWithParam, clip, getLeftPadSelectedX(),
						                              getLeftPadSelectedY(), getRightPadSelectedX(),
						                              getRightPadSelectedY(), effectiveLength, xScroll, xZoom);
					}
					else {
						uiNeedsRendering(getAutomationView());
					}

					// set led indicators to left / right pad selection values
					// and update display
					renderAutomationDisplayForMultiPadPress(modelStackWithParam, clip, effectiveLength, xScroll, xZoom,
					                                        xDisplay);
				}
				else {
					getLeftPadSelectedY() = firstPadY;
					getMiddlePadPressSelected() = true;
					goto singlePadPressAction;
				}
			}
		}

		// Or, if this is a regular create-or-select press...
		else {
singlePadPressAction:
			if (recordAutomationSinglePadPress(xDisplay, yDisplay)) {
				getMultiPadPressActive() = false;
				handleAutomationSinglePadPress(modelStackWithParam, clip, xDisplay, yDisplay, effectiveLength, xScroll,
				                               xZoom);
			}
		}
	}

	// Or if pad press ended...
	else {
		// Find the corresponding press, if there is one
		uint8_t i;
		for (i = 0; i < note_edit::kSlots; i++) {
			if (const std::optional<note_edit::Press> press = note_edit::at(i);
			    press && press->y == yDisplay && press->x == xDisplay) {
				break;
			}
		}

		// If we found it...
		if (i < note_edit::kSlots) {
			views::clip_end_edit_pad_press(i);

			views::clip_check_all_edit_pad_presses_ended();
		}

		// outside pad selection mode, exit multi pad press once you've let go of the first pad in the
		// long press
		if (!getPadSelectionOn() && getMultiPadPressSelected() && (currentUIMode != UI_MODE_NOTES_PRESSED)) {
			initPadSelection();
		}
		// switch from long press selection to short press selection in pad selection mode
		else if (getPadSelectionOn() && getMultiPadPressSelected() && !getMultiPadPressActive()
		         && (currentUIMode != UI_MODE_NOTES_PRESSED)
		         && note_edit::now_ms() - note_edit::last_press_ms().value_or(0) < kEditPadTapMs) {

			getMultiPadPressSelected() = false;

			getLeftPadSelectedX() = xDisplay;
			getRightPadSelectedX() = kNoSelection;

			uiNeedsRendering(getAutomationView());
		}

		if (currentUIMode != UI_MODE_NOTES_PRESSED) {
			getLastPadSelectedKnobPos() = kNoSelection;
			if (getMultiPadPressSelected()) {
				renderAutomationDisplayForMultiPadPress(modelStackWithParam, clip, effectiveLength, xScroll, xZoom,
				                                        xDisplay);
			}
			else if (!getPadSelectionOn() && !playbackHandler.isEitherClockActive()) {
				displayAutomation();
			}
		}

		getMiddlePadPressSelected() = false;
	}
}

bool AutomationEditorLayoutModControllable::recordAutomationSinglePadPress(int32_t xDisplay, int32_t yDisplay) {
	// A param pad holds a step of the param's automation, not a note: the press is its place and its time only
	const note_edit::Press press{
	    .x = static_cast<uint8_t>(xDisplay), .y = static_cast<uint8_t>(yDisplay), .pressed_ms = note_edit::now_ms()};
	if (views::clip_begin_edit_pad_press(press).has_value()) {
		enterUIMode(UI_MODE_NOTES_PRESSED);
		return true;
	}
	return false;
}

bool AutomationEditorLayoutModControllable::automationModEncoderActionForSelectedPad(
    ModelStackWithAutoParam* modelStackWithParam, int32_t whichModEncoder, int32_t offset, int32_t effectiveLength) {
	Clip* clip = getCurrentClip();

	if (modelStackWithParam && modelStackWithParam->autoParam) {

		int32_t xDisplay = 0;

		// for a multi pad press, adjust value of first or last pad depending on mod encoder turned
		if (getMultiPadPressSelected()) {
			if (whichModEncoder == 0) {
				xDisplay = getLeftPadSelectedX();
			}
			else if (whichModEncoder == 1) {
				xDisplay = getRightPadSelectedX();
			}
		}

		// if not multi pad press, but in pad selection mode, then just adjust the single selected pad
		else if (getPadSelectionOn()) {
			xDisplay = getLeftPadSelectedX();
		}

		// otherwise if not in pad selection mode, adjust the value of the pad currently being held
		else {
			// find pads that are currently pressed
			for (uint8_t i = 0; i < note_edit::kSlots; i++) {
				if (const std::optional<note_edit::Press> press = note_edit::at(i)) {
					xDisplay = press->x;
				}
			}
		}

		uint32_t squareStart = 0;

		int32_t xScroll = currentSong->persistentView.xScroll[getNavSysId()];
		int32_t xZoom = currentSong->persistentView.xZoom[getNavSysId()];

		// for the second pad pressed in a long press, the square start position is set to the very last
		// nodes position
		if (getMultiPadPressSelected() && (whichModEncoder == 1)) {
			int32_t squareRightEdge = getPosFromSquare(xDisplay + 1, xScroll, xZoom);
			squareStart = std::min(effectiveLength, squareRightEdge) - kParamNodeWidth;
		}
		else {
			squareStart = getPosFromSquare(xDisplay, xScroll, xZoom);
		}

		if (squareStart < effectiveLength) {

			int32_t knobPos = getAutomationParameterKnobPos(modelStackWithParam, squareStart);

			int32_t newKnobPos = calculateAutomationKnobPosForModEncoderTurn(modelStackWithParam, knobPos, offset);

			setAutomationParameterValue(modelStackWithParam, newKnobPos, squareStart, xDisplay, effectiveLength,
			                            xScroll, xZoom, true);

			view.potentiallyMakeItHarderToTurnKnob(whichModEncoder, modelStackWithParam, newKnobPos);

			// once first or last pad in a multi pad press is adjusted, re-render calculate multi pad
			// press based on revised start/ending values
			if (getMultiPadPressSelected()) {

				handleAutomationMultiPadPress(modelStackWithParam, clip, getLeftPadSelectedX(), 0,
				                              getRightPadSelectedX(), 0, effectiveLength, xScroll, xZoom, true);

				renderAutomationDisplayForMultiPadPress(modelStackWithParam, clip, effectiveLength, xScroll, xZoom,
				                                        xDisplay, true);

				return true;
			}
		}
	}

	return false;
}

void AutomationEditorLayoutModControllable::automationModEncoderActionForUnselectedPad(
    ModelStackWithAutoParam* modelStackWithParam, int32_t whichModEncoder, int32_t offset, int32_t effectiveLength) {
	Clip* clip = getCurrentClip();

	if (modelStackWithParam && modelStackWithParam->autoParam) {

		if (modelStackWithParam->getTimelineCounter() == view.knobTimelineCounter()) {

			int32_t knobPos = getAutomationParameterKnobPos(modelStackWithParam, view.modPos());

			int32_t newKnobPos = calculateAutomationKnobPosForModEncoderTurn(modelStackWithParam, knobPos, offset);

			int32_t newValue =
			    modelStackWithParam->paramCollection->knobPosToParamValue(newKnobPos, modelStackWithParam);

			deluge::edits::Context editCtx{*currentSong, currentSong->project};
			if (const std::optional<deluge::project::ParamAddress> editAddress =
			        deluge::edits::addressFor(*modelStackWithParam)) {
				deluge::edits::SetParamValue edit{*editAddress, newValue, static_cast<int32_t>(view.modPos()),
				                                  static_cast<int32_t>(view.modLength()),
				                                  deluge::edits::SetParamValue::Resolve::EXACT};
				deluge::edits::apply(editCtx, edit);
			}

			if (!getOnArrangerView()) {
				modelStackWithParam->getTimelineCounter()->instrumentBeenEdited();
			}

			if (!playbackHandler.isEitherClockActive()
			    || !modelStackWithParam->autoParam->isAutomated(*modelStackWithParam->doc())) {
				int32_t knobPos = newKnobPos + kKnobPosOffset;
				renderDisplay(knobPos, kNoSelection, true);
				setAutomationKnobIndicatorLevels(modelStackWithParam, knobPos, knobPos);
			}

			view.potentiallyMakeItHarderToTurnKnob(whichModEncoder, modelStackWithParam, newKnobPos);

			// midi follow and midi feedback enabled
			// re-send midi cc because learned parameter value has changed
			view.sendMidiFollowFeedback(modelStackWithParam, newKnobPos);
		}
	}
}

void AutomationEditorLayoutModControllable::copyAutomation(ModelStackWithAutoParam* modelStackWithParam, Clip* clip,
                                                           int32_t xScroll, int32_t xZoom) {
	(void)deluge::gui::shell_host::automation_edits().copy(editAddress(modelStackWithParam).value_or(kNoLane),
	                                                       laneWindow(xScroll, xZoom));
}

void AutomationEditorLayoutModControllable::pasteAutomation(ModelStackWithAutoParam* modelStackWithParam, Clip* clip,
                                                            int32_t effectiveLength, int32_t xScroll, int32_t xZoom) {
	if (!deluge::gui::shell_host::automation_edits().paste(editAddress(modelStackWithParam).value_or(kNoLane),
	                                                       laneWindow(xScroll, xZoom))) {
		return;
	}
	if (playbackHandler.isEitherClockActive()) {
		return;
	}
	if (getPadSelectionOn()) {
		if (getMultiPadPressSelected()) {
			renderAutomationDisplayForMultiPadPress(modelStackWithParam, clip, effectiveLength, xScroll, xZoom);
		}
		else {
			uint32_t squareStart = getMiddlePosFromSquare(getLeftPadSelectedX(), effectiveLength, xScroll, xZoom);

			updateAutomationModPosition(modelStackWithParam, squareStart);
		}
	}
	else {
		displayAutomation();
	}
}

// The lane the editor's edits write: the stack's own, or where the stack holds no lane yet (a cable not made), the
// owner's selected param.
std::optional<deluge::project::ParamAddress>
AutomationEditorLayoutModControllable::editAddress(ModelStackWithAutoParam* modelStack) {
	if (modelStack != nullptr && modelStack->autoParam != nullptr) {
		return deluge::edits::addressFor(*modelStack);
	}
	const deluge::ui::scenes::bind::AutomationFacts& facts = deluge::gui::shell_host::automation_facts();
	const deluge::ui::scenes::bind::LaneOwner owner = facts.owner_of(std::nullopt, getOnArrangerView());
	const std::optional<deluge::project::ParamTarget> target = facts.selected(owner);
	if (!target) {
		return std::nullopt;
	}
	return deluge::project::ParamAddress::of(owner.owner, *target, owner.clip_id);
}

uint32_t AutomationEditorLayoutModControllable::getSquareWidth(int32_t square, int32_t effectiveLength, int32_t xScroll,
                                                               int32_t xZoom) {
	int32_t squareRightEdge = getPosFromSquare(square + 1, xScroll, xZoom);
	return std::min(effectiveLength, squareRightEdge) - getPosFromSquare(square, xScroll, xZoom);
}

// when pressing on a single pad, you want to display the value of the middle node within that square
// as that is the most accurate value that represents that square
uint32_t AutomationEditorLayoutModControllable::getMiddlePosFromSquare(int32_t xDisplay, int32_t effectiveLength,
                                                                       int32_t xScroll, int32_t xZoom) {
	uint32_t squareStart = getPosFromSquare(xDisplay, xScroll, xZoom);
	uint32_t squareWidth = getSquareWidth(xDisplay, effectiveLength, xScroll, xZoom);
	if (squareWidth != 3) {
		squareStart = squareStart + (squareWidth / 2);
	}

	return squareStart;
}

// this function obtains a parameters value and converts it to a knobPos
// the knobPos is used for rendering the current parameter values in the automation editor
// it's also used for obtaining the start and end position values for a multi pad press
// and also used for increasing/decreasing parameter values with the mod encoders
int32_t AutomationEditorLayoutModControllable::getAutomationParameterKnobPos(ModelStackWithAutoParam* modelStack,
                                                                             uint32_t squareStart) {
	// obtain value corresponding to the two pads that were pressed in a multi pad press action; a cable that does not
	// exist yet reads zero
	int32_t currentValue =
	    modelStack->autoParam != nullptr ? modelStack->autoParam->getValuePossiblyAtPos(squareStart, modelStack) : 0;
	int32_t knobPos = modelStack->paramCollection->paramValueToKnobPos(currentValue, modelStack);

	return knobPos;
}

// this function writes the new values calculated by the handleAutomationSinglePadPress and
// handleAutomationMultiPadPress functions
void AutomationEditorLayoutModControllable::setAutomationParameterValue(ModelStackWithAutoParam* modelStack,
                                                                        int32_t knobPos, int32_t squareStart,
                                                                        int32_t xDisplay, int32_t effectiveLength,
                                                                        int32_t xScroll, int32_t xZoom,
                                                                        bool modEncoderAction) {
	// for a multi pad press, the beginning and ending pad presses are set with a square width of 3 (1
	// node).
	const int32_t squareWidth = getMultiPadPressSelected()
	                                ? kParamNodeWidth
	                                : static_cast<int32_t>(getSquareWidth(xDisplay, effectiveLength, xScroll, xZoom));

	// a single pad press leaves the values around it as they are, and the pad's own square steps
	if (const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*modelStack)) {
		deluge::gui::shell_host::automation_edits().write_region(*address, {.pos = squareStart, .length = squareWidth},
		                                                         knobPos, deluge::project::Interpolation::step());
	}

	// in a multi pad press, no need to display all the values calculated
	if (!getMultiPadPressSelected()) {
		int32_t newKnobPos = knobPos + kKnobPosOffset;
		renderDisplay(newKnobPos, kNoSelection, modEncoderAction);
		setAutomationKnobIndicatorLevels(modelStack, newKnobPos, newKnobPos);
	}

	// midi follow and midi feedback enabled
	// re-send midi cc because learned parameter value has changed
	view.sendMidiFollowFeedback(modelStack, knobPos);
}

// sets both knob indicators to the same value when pressing single pad,
// deleting automation, or displaying current parameter value
// multi pad presses don't use this function
void AutomationEditorLayoutModControllable::setAutomationKnobIndicatorLevels(ModelStackWithAutoParam* modelStack,
                                                                             int32_t knobPosLeft,
                                                                             int32_t knobPosRight) {
	params::Kind kind = modelStack->paramCollection->getParamKind();
	bool isBipolar = deluge::modulation::params::isParamBipolar(kind, modelStack->paramId);

	// if you're dealing with a patch cable which has a -128 to +128 range
	// we'll need to convert it to a 0 - 128 range for purpose of rendering on knob indicators
	if (kind == params::Kind::PATCH_CABLE) {
		knobPosLeft = view.convertPatchCableKnobPosToIndicatorLevel(knobPosLeft);
		knobPosRight = view.convertPatchCableKnobPosToIndicatorLevel(knobPosRight);
	}

	bool isBlinking = indicator_leds::isKnobIndicatorBlinking(0) || indicator_leds::isKnobIndicatorBlinking(1);

	if (!isBlinking) {
		indicator_leds::setKnobIndicatorLevel(0, knobPosLeft, isBipolar);
		indicator_leds::setKnobIndicatorLevel(1, knobPosRight, isBipolar);
	}
}

// updates the position that the active mod controllable stack is pointing to
// this sets the current value for the active parameter so that it can be auditioned
void AutomationEditorLayoutModControllable::updateAutomationModPosition(ModelStackWithAutoParam* modelStack,
                                                                        uint32_t squareStart, bool updateDisplay,
                                                                        bool updateIndicatorLevels) {

	if (!playbackHandler.isEitherClockActive() || getPadSelectionOn()) {
		if (modelStack && modelStack->autoParam) {
			if (modelStack->getTimelineCounter() == view.knobTimelineCounter()) {

				if (const std::optional<deluge::project::ParamAddress> owner =
				        deluge::ui::controls::knob_owner(view.knobFocus())) {
					(void)deluge::bridge::grabRegionAt(*currentSong, *owner, squareStart);
				}

				int32_t knobPos = getAutomationParameterKnobPos(modelStack, squareStart) + kKnobPosOffset;

				if (updateDisplay) {
					renderDisplay(knobPos);
				}

				if (updateIndicatorLevels) {
					setAutomationKnobIndicatorLevels(modelStack, knobPos, knobPos);
				}
			}
		}
	}
}

// takes care of setting the automation value for the single pad that was pressed
void AutomationEditorLayoutModControllable::handleAutomationSinglePadPress(ModelStackWithAutoParam* modelStackWithParam,
                                                                           Clip* clip, int32_t xDisplay,
                                                                           int32_t yDisplay, int32_t effectiveLength,
                                                                           int32_t xScroll, int32_t xZoom) {

	Output* output = clip->output;
	OutputType outputType = output->type;

	// this means you are editing a parameter's value
	handleAutomationParameterChange(modelStackWithParam, clip, outputType, xDisplay, yDisplay, effectiveLength, xScroll,
	                                xZoom);

	uiNeedsRendering(getAutomationView());
}

// called by handle single pad press when it is determined that you are editing parameter automation
// using the grid
void AutomationEditorLayoutModControllable::handleAutomationParameterChange(
    ModelStackWithAutoParam* modelStackWithParam, Clip* clip, OutputType outputType, int32_t xDisplay, int32_t yDisplay,
    int32_t effectiveLength, int32_t xScroll, int32_t xZoom) {
	if (getPadSelectionOn()) {
		// display pad's value
		uint32_t squareStart = 0;

		// if a long press is selected and you're checking value of start or end pad
		// display value at very first or very last node
		if (getMultiPadPressSelected()
		    && ((getLeftPadSelectedX() == xDisplay) || (getRightPadSelectedX() == xDisplay))) {
			if (getLeftPadSelectedX() == xDisplay) {
				squareStart = getPosFromSquare(xDisplay, xScroll, xZoom);
			}
			else {
				int32_t squareRightEdge = getPosFromSquare(getRightPadSelectedX() + 1, xScroll, xZoom);
				squareStart = std::min(effectiveLength, squareRightEdge) - kParamNodeWidth;
			}
		}
		// display pad's middle value
		else {
			squareStart = getMiddlePosFromSquare(xDisplay, effectiveLength, xScroll, xZoom);
		}

		updateAutomationModPosition(modelStackWithParam, squareStart);

		if (!getMultiPadPressSelected()) {
			getLeftPadSelectedX() = xDisplay;
		}
	}

	else if (modelStackWithParam && modelStackWithParam->autoParam) {

		uint32_t squareStart = getPosFromSquare(xDisplay, xScroll, xZoom);

		if (squareStart < effectiveLength) {
			int32_t newKnobPos = calculateAutomationKnobPosForPadPress(modelStackWithParam, outputType, yDisplay);
			setAutomationParameterValue(modelStackWithParam, newKnobPos, squareStart, xDisplay, effectiveLength,
			                            xScroll, xZoom);
		}
	}
}

int32_t AutomationEditorLayoutModControllable::calculateAutomationKnobPosForPadPress(
    ModelStackWithAutoParam* modelStackWithParam, OutputType outputType, int32_t yDisplay) {

	int32_t newKnobPos = 0;
	params::Kind kind = modelStackWithParam->paramCollection->getParamKind();

	if (getMiddlePadPressSelected()) {
		newKnobPos = calculateAutomationKnobPosForMiddlePadPress(kind, yDisplay);
	}
	else {
		newKnobPos = calculateAutomationKnobPosForSinglePadPress(kind, yDisplay);
	}

	// for Midi Clips, maxKnobPos = 127
	if (outputType == OutputType::MIDI_OUT && newKnobPos == kMaxKnobPos) {
		newKnobPos -= 1; // 128 - 1 = 127
	}

	// in the deluge knob positions are stored in the range of -64 to + 64, so need to adjust newKnobPos
	// set above.
	newKnobPos = newKnobPos - kKnobPosOffset;

	return newKnobPos;
}

// calculates what the new parameter value is when you press a second pad in the same column
// middle value is calculated by taking average of min and max value of the range for the two pad
// presses
int32_t AutomationEditorLayoutModControllable::calculateAutomationKnobPosForMiddlePadPress(params::Kind kind,
                                                                                           int32_t yDisplay) {
	int32_t newKnobPos = 0;

	int32_t yMin = yDisplay < getLeftPadSelectedY() ? yDisplay : getLeftPadSelectedY();
	int32_t yMax = yDisplay > getLeftPadSelectedY() ? yDisplay : getLeftPadSelectedY();
	int32_t minKnobPos = 0;
	int32_t maxKnobPos = 0;

	if (kind == params::Kind::PATCH_CABLE) {
		minKnobPos = patchCableMinPadDisplayValues[yMin];
		maxKnobPos = patchCableMaxPadDisplayValues[yMax];
	}
	else {
		minKnobPos = nonPatchCableMinPadDisplayValues[yMin];
		maxKnobPos = nonPatchCableMaxPadDisplayValues[yMax];
	}

	newKnobPos = (minKnobPos + maxKnobPos) >> 1;

	return newKnobPos;
}

// calculates what the new parameter value is when you press a single pad
int32_t AutomationEditorLayoutModControllable::calculateAutomationKnobPosForSinglePadPress(params::Kind kind,
                                                                                           int32_t yDisplay) {
	int32_t newKnobPos = 0;

	// patch cable
	if (kind == params::Kind::PATCH_CABLE) {
		newKnobPos = patchCablePadPressValues[yDisplay];
	}
	// non patch cable
	else {
		newKnobPos = nonPatchCablePadPressValues[yDisplay];
	}

	return newKnobPos;
}

// takes care of setting the automation values for the two pads pressed and the pads in between
void AutomationEditorLayoutModControllable::handleAutomationMultiPadPress(
    ModelStackWithAutoParam* modelStackWithParam, Clip* clip, int32_t firstPadX, int32_t firstPadY, int32_t secondPadX,
    int32_t secondPadY, int32_t effectiveLength, int32_t xScroll, int32_t xZoom, bool modEncoderAction) {

	int32_t secondPadLeftEdge = getPosFromSquare(secondPadX, xScroll, xZoom);

	if (effectiveLength <= 0 || secondPadLeftEdge > effectiveLength) {
		return;
	}

	if (modelStackWithParam && modelStackWithParam->autoParam) {
		int32_t firstPadLeftEdge = getPosFromSquare(firstPadX, xScroll, xZoom);
		int32_t secondPadRightEdge = getPosFromSquare(secondPadX + 1, xScroll, xZoom);

		int32_t firstPadValue = 0;
		int32_t secondPadValue = 0;

		// if we're updating the long press values via mod encoder action, then get current values of
		// pads pressed and re-interpolate
		if (modEncoderAction) {
			firstPadValue = getAutomationParameterKnobPos(modelStackWithParam, firstPadLeftEdge) + kKnobPosOffset;

			uint32_t squareStart = std::min(effectiveLength, secondPadRightEdge) - kParamNodeWidth;

			secondPadValue = getAutomationParameterKnobPos(modelStackWithParam, squareStart) + kKnobPosOffset;
		}

		// otherwise if it's a regular long press, calculate values from the y position of the pads
		// pressed
		else {
			OutputType outputType = clip->output->type;
			firstPadValue =
			    calculateAutomationKnobPosForPadPress(modelStackWithParam, outputType, firstPadY) + kKnobPosOffset;
			secondPadValue =
			    calculateAutomationKnobPosForPadPress(modelStackWithParam, outputType, secondPadY) + kKnobPosOffset;
		}

		// the two pads' ends, one node each (the first pad's first node, the second pad's last), and the squares
		// between keyed on the line through them
		if (const std::optional<deluge::project::ParamAddress> address =
		        deluge::edits::addressFor(*modelStackWithParam)) {
			deluge::gui::shell_host::automation_edits().fill_linear(
			    *address, {.pos = firstPadLeftEdge, .knob = firstPadValue - kKnobPosOffset},
			    {.pos = secondPadLeftEdge, .knob = secondPadValue - kKnobPosOffset}, laneWindow(xScroll, xZoom),
			    deluge::project::Interpolation::from_toggle(getInterpolation()));
		}

		// midi follow and midi feedback enabled
		// re-send midi cc because learned parameter values have changed
		view.sendMidiFollowFeedback(modelStackWithParam, firstPadValue - kKnobPosOffset);
		view.sendMidiFollowFeedback(modelStackWithParam, secondPadValue - kKnobPosOffset);

		// render the multi pad press
		uiNeedsRendering(getAutomationView());
	}
}

// new function to render display when a long press is active
// on OLED this will display the left and right position in a long press on the screen
// on 7SEG this will display the position of the last selected pad
// also updates LED indicators. bottom LED indicator = left pad, top LED indicator = right pad
void AutomationEditorLayoutModControllable::renderAutomationDisplayForMultiPadPress(
    ModelStackWithAutoParam* modelStackWithParam, Clip* clip, int32_t effectiveLength, int32_t xScroll, int32_t xZoom,
    int32_t xDisplay, bool modEncoderAction) {

	int32_t secondPadLeftEdge = getPosFromSquare(getRightPadSelectedX(), xScroll, xZoom);

	if (effectiveLength <= 0 || secondPadLeftEdge > effectiveLength) {
		return;
	}

	if (modelStackWithParam && modelStackWithParam->autoParam) {
		int32_t firstPadLeftEdge = getPosFromSquare(getLeftPadSelectedX(), xScroll, xZoom);
		int32_t secondPadRightEdge = getPosFromSquare(getRightPadSelectedX() + 1, xScroll, xZoom);

		int32_t knobPosLeft = getAutomationParameterKnobPos(modelStackWithParam, firstPadLeftEdge) + kKnobPosOffset;

		uint32_t squareStart = std::min(effectiveLength, secondPadRightEdge) - kParamNodeWidth;
		int32_t knobPosRight = getAutomationParameterKnobPos(modelStackWithParam, squareStart) + kKnobPosOffset;

		if (xDisplay != kNoSelection) {
			if (getLeftPadSelectedX() == xDisplay) {
				squareStart = firstPadLeftEdge;
				getLastPadSelectedKnobPos() = knobPosLeft;
			}
			else {
				getLastPadSelectedKnobPos() = knobPosRight;
			}
		}

		renderDisplay(knobPosLeft, knobPosRight);

		setAutomationKnobIndicatorLevels(modelStackWithParam, knobPosLeft, knobPosRight);

		// update position of mod controllable stack
		updateAutomationModPosition(modelStackWithParam, squareStart, false, false);
	}
}

// used to calculate new knobPos when you turn the mod encoders (gold knobs)
int32_t AutomationEditorLayoutModControllable::calculateAutomationKnobPosForModEncoderTurn(
    ModelStackWithAutoParam* modelStackWithParam, int32_t knobPos, int32_t offset) {

	params::Kind kind = modelStackWithParam->paramCollection->getParamKind();

	int32_t newKnobPos = view.calculateKnobPosForModEncoderTurn(kind, knobPos, offset);

	return newKnobPos;
}

//}; // namespace deluge::gui::views::automation::editor_layout
