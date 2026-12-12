/*
 * Copyright © 2026 Synthstrom Audible Limited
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

#include "gui/views/accidental_rows.h"
#include "gui/ui/shell_host/song_clip_timeline.h"

#include "gui/ui/note_edit_seam.h"
#include "gui/views/instrument_clip_view.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"

namespace note_edit = deluge::gui::ui::note_edit;

namespace {

/// A washed-out version of a row colour, for notes outside the song's scale.
RGB accidentalColour(RGB c) {
	const RGB grey = RGB::monochrome((c.r + c.g + c.b) / 3);
	return RGB::average(c, grey).adjustFractional(3, 4);
}

} // namespace

AccidentalRows::Layout::Layout() {
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (clip->isScaleModeClip() && clip->output->type != OutputType::KIT) {
		clip_ = clip;
		key_.emplace(currentSong->project.scale.key);
	}
}

std::optional<deluge::music::PitchRange> AccidentalRows::Layout::hiddenYNotes(int32_t yDisplay) const {
	if (clip_ == nullptr) {
		return std::nullopt;
	}
	return deluge::music::hidden_pitches(*key_, clip_->getYNoteFromYDisplay(yDisplay, currentSong));
}

std::optional<int16_t> AccidentalRows::Layout::pressedHiddenYNote(int32_t yDisplay, int32_t xDisplay,
                                                                  NoteRow* inScaleRow,
                                                                  int32_t inScaleLoopLength) const {
	const std::optional<deluge::music::PitchRange> hidden = hiddenYNotes(yDisplay);
	if (!hidden) {
		return std::nullopt;
	}
	SquareInfo square;
	bool rowNote = false;
	const deluge::ui::scenes::timeline::SquareEdges edges =
	    deluge::gui::shell_host::song_clip_timeline().square_edges();
	if (inScaleRow != nullptr) {
		inScaleRow->getSquareInfo(xDisplay, inScaleLoopLength, edges, square);
		rowNote = square.numNotes > 0;
	}
	std::array<int32_t, 12> withNote{};
	size_t count = 0;
	for (int32_t y = hidden->first; y <= hidden->last && count < withNote.size(); y++) {
		NoteRow* row = clip_->getNoteRowForYNote(y);
		if (row == nullptr) {
			continue;
		}
		row->getSquareInfo(xDisplay, deluge::bridge::loop_length_of(*clip_, *row), edges, square);
		if (square.numNotes > 0) {
			withNote[count++] = y;
		}
	}
	const int32_t rowPitch = clip_->getYNoteFromYDisplay(yDisplay, currentSong);
	const int32_t pressed = deluge::music::pressed_pitch(
	    rowPitch, {.row_note = rowNote, .hidden_pitches_with_note = std::span{withNote.data(), count}});
	if (pressed == rowPitch) {
		return std::nullopt;
	}
	return static_cast<int16_t>(pressed);
}

NoteRow* AccidentalRows::noteRowForPress(const note_edit::Press& press, int32_t* getIndex) {
	if (press.accidental_pitch) {
		return getCurrentInstrumentClip()->getNoteRowForYNote(*press.accidental_pitch, getIndex);
	}
	return getCurrentInstrumentClip()->getNoteRowOnScreen(press.y, currentSong, getIndex);
}

ModelStackWithNoteRow* AccidentalRows::noteRowForPress(const note_edit::Press& press,
                                                       ModelStackWithTimelineCounter* modelStack) {
	if (press.accidental_pitch) {
		return getCurrentInstrumentClip()->getNoteRowForYNote(*press.accidental_pitch, modelStack);
	}
	return getCurrentInstrumentClip()->getNoteRowOnScreen(press.y, modelStack);
}

int32_t AccidentalRows::auditionYNote(bool on, uint8_t yDisplay, int32_t yNoteOfRow) {
	std::optional<int16_t>& auditioned = auditionedHiddenYNote_[yDisplay];
	if (on) {
		auditioned.reset();
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			const std::optional<note_edit::Press> press = note_edit::at(slot);
			if (press && press->y == yDisplay && press->accidental_pitch) {
				auditioned = press->accidental_pitch;
				break;
			}
		}
	}
	const int32_t yNote = auditioned.value_or(yNoteOfRow);
	if (!on) {
		auditioned.reset();
	}
	return yNote;
}

void AccidentalRows::render(deluge::music::PitchRange hidden, RGB rowColour, bool allowNoteTails, TimelineView* view,
                            RGB* image, uint8_t* occupancyMask, int32_t renderWidth, int32_t xScroll, uint32_t xZoom) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const RGB colour = accidentalColour(rowColour);
	for (int32_t y = hidden.first; y <= hidden.last; y++) {
		NoteRow* row = clip->getNoteRowForYNote(y);
		if (row == nullptr || row->notes.empty()) {
			continue;
		}
		RGB hiddenImage[kDisplayWidth + kSideBarWidth];
		uint8_t hiddenMask[kDisplayWidth + kSideBarWidth];
		row->renderRow(view, colour, colour.forTail(), colour.forBlur(), hiddenImage, hiddenMask, true,
		               deluge::bridge::loop_length_of(*clip, *row), allowNoteTails, renderWidth, xScroll, xZoom, 0,
		               renderWidth, false);
		// The in-scale note wins any shared square
		for (int32_t x = 0; x < renderWidth; x++) {
			if (hiddenMask[x] != 0 && occupancyMask[x] == 0) {
				image[x] = hiddenImage[x];
				occupancyMask[x] = hiddenMask[x];
			}
		}
	}
}
