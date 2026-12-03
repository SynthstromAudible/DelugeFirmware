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

#include "gui/views/automation/editor_layout/note.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/views/automation/editor_layout/note/velocity.h"
#include "gui/views/instrument_clip_helpers.h"
#include "gui/views/instrument_clip_view.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/note_spelling.h"
#include "model/song/song.h"
#include "util/etl_string.h"

// namespace deluge::gui::views::automation::editor_layout {

using namespace deluge::gui;

PLACE_SDRAM_DATA AutomationEditorLayoutNote automationEditorLayoutNote{};

// gets the length of the note row, renders the pads corresponding to current note parameter values set up to the
// note row length renders the undefined area of the note row that the user can't interact with
void AutomationEditorLayoutNote::renderNoteEditor(ModelStackWithNoteRow* modelStackWithNoteRow, InstrumentClip* clip,
                                                  RGB image[][kDisplayWidth + kSideBarWidth],
                                                  uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth],
                                                  int32_t renderWidth, int32_t xScroll, uint32_t xZoom,
                                                  int32_t effectiveLength, int32_t xDisplay, bool drawUndefinedArea,
                                                  SquareInfo& squareInfo) {
	if (modelStackWithNoteRow->getNoteRowAllowNull()) {
		if (getAutomationParamType() == AutomationParamType::NOTE_VELOCITY) {
			automationEditorLayoutNoteVelocity.renderNoteColumn(modelStackWithNoteRow, clip, image, occupancyMask,
			                                                    xDisplay, xScroll, xZoom, squareInfo);
		}
	}
	if (drawUndefinedArea) {
		renderUndefinedArea(xScroll, xZoom, effectiveLength, image, occupancyMask, renderWidth,
		                    getAutomationView()->toTimelineView(), currentSong->persistentView.tripletsOn, xDisplay);
	}
}

void AutomationEditorLayoutNote::renderNoteEditorDisplay(deluge::hid::display::oled_canvas::Canvas& canvas,
                                                         InstrumentClip* clip, OutputType outputType,
                                                         int32_t knobPosLeft, int32_t knobPosRight) {
	// display note parameter name
	etl::string<30> parameterName;
	if (getAutomationParamType() == AutomationParamType::NOTE_VELOCITY) {
		parameterName.append("Velocity");
	}

#if OLED_MAIN_HEIGHT_PIXELS == 64
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 12;
#else
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 3;
#endif
	canvas.drawStringCentredShrinkIfNecessary(parameterName.c_str(), yPos, kTextSpacingX, kTextSpacingY);

	// display note / drum name
	yPos = yPos + 12;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	bool isKit = outputType == OutputType::KIT;

	alignas(ModelStackWithAutoParam) char madeMemory[MODEL_STACK_MAX_SIZE]; // a made row's stack
	ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(InstrumentClipView::selected_row_y(),
	                                                                        modelStack); // don't create
	if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
		if (!isKit) {
			const std::optional<deluge::project::NoteRowAddress> made =
			    deluge::gui::shell_host::create_note_row({.clip = deluge::project::ClipId{clip->id()},
			                                              .pitch = static_cast<int16_t>(clip->getYNoteFromYDisplay(
			                                                  InstrumentClipView::selected_row_y(), currentSong))});
			if (made.has_value()) {
				if (ModelStackWithNoteRow* madeStack = deluge::bridge::row_stack_at(madeMemory, *currentSong, *made)) {
					modelStackWithNoteRow = madeStack;
				}
			}
		}
	}

	std::string noteRowName = getNoteRowName(modelStackWithNoteRow->getNoteRowAllowNull(), isKit);
	canvas.drawStringCentred(noteRowName.c_str(), yPos, kTextSpacingX, kTextSpacingY);

	// display parameter value
	yPos = yPos + 12;

	if (getAutomationParamType() == AutomationParamType::NOTE_VELOCITY) {
		automationEditorLayoutNoteVelocity.displayParameterValue(canvas, yPos, knobPosLeft, knobPosRight);
	}
}

std::string AutomationEditorLayoutNote::getNoteRowName(NoteRow* noteRow, bool isKit) {
	if (noteRow != nullptr) {
		if (isKit) {
			Drum* drum = noteRow->drum;
			if (drum != nullptr) {
				return drum->getDrumName();
			}
			else {
				return "NONE";
			}
		}
		else {
			return deluge::string::fromNoteCode(noteRow->getNoteCode(), nullptr, true, songSpelling());
		}
	}
	else {
		if (isKit) {
			return "(Select Drum)";
		}
		else {
			return "(Select Note)";
		}
	}
}

// note edit pad action
// handles single and multi pad presses for note parameter editing (e.g. velocity)
// holds pad presses in the note-edit session, through the instrument clip view
void AutomationEditorLayoutNote::noteEditPadAction(ModelStackWithNoteRow* modelStackWithNoteRow, NoteRow* noteRow,
                                                   InstrumentClip* clip, int32_t x, int32_t y, int32_t velocity,
                                                   int32_t effectiveLength, SquareInfo& squareInfo) {
	if (getAutomationParamType() == AutomationParamType::NOTE_VELOCITY) {
		automationEditorLayoutNoteVelocity.velocityEditPadAction(modelStackWithNoteRow, noteRow, clip, x, y, velocity,
		                                                         effectiveLength, squareInfo);
	}
}

// call instrument clip view edit pad action function to process pad press actions
void AutomationEditorLayoutNote::recordNoteEditPadAction(int32_t x, int32_t velocity) {
	views::clip_edit_pad_action(velocity, InstrumentClipView::selected_row_y(), x,
	                            currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
}

// }; // namespace deluge::gui::views::automation::editor_layout
