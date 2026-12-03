/*
 * Copyright © 2020-2023 Synthstrom Audible Limited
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

#include "model/consequence/consequence_note_row_length.h"
#include "base/panic.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"

ConsequenceNoteRowLength::ConsequenceNoteRowLength(InstrumentClip& clip, int32_t newNoteRowId, int32_t newLength) {
	type = Consequence::NOTE_ROW_LENGTH;
	this->clip = &clip;
	rowId = clip.row_id_at(newNoteRowId);
	backedUpLength = newLength;
}

Error ConsequenceNoteRowLength::revert(TimeType time, ModelStack* modelStack) {
	int32_t place = 0;
	NoteRow* noteRow = rowId ? clip->find_row(*rowId, &place) : nullptr;
	if (!noteRow) {
#if ALPHA_OR_BETA_VERSION
		FREEZE_WITH_ERROR("E479"); // the row this record names is gone: a step that cannot undo exactly
#endif
		return Error::BUG;
	}
	ModelStackWithNoteRow* modelStackWithNoteRow =
	    modelStack->addTimelineCounter(clip)->addNoteRow(clip->getNoteRowId(noteRow, place), noteRow);
	performChange(modelStackWithNoteRow, nullptr, modelStackWithNoteRow->getLastProcessedPos(),
	              modelStackWithNoteRow->getNoteRow()->hasIndependentPlayPos());
	return Error::NONE;
}

void ConsequenceNoteRowLength::performChange(ModelStackWithNoteRow* modelStack, Action* actionToRecordTo,
                                             int32_t oldPos, // Sometimes needs overriding
                                             bool hadIndependentPlayPosBefore) {
	int32_t prevLength = modelStack->getLoopLength();

	modelStack->getNoteRow()->setLength(modelStack, backedUpLength, actionToRecordTo, oldPos,
	                                    hadIndependentPlayPosBefore);

	backedUpLength = prevLength;
}
