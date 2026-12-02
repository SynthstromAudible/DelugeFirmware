/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "model/consequence/consequence_note_row_mute.h"
#include "base/panic.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"

ConsequenceNoteRowMute::ConsequenceNoteRowMute(InstrumentClip* newClip, int32_t newNoteRowId) {
	clip = newClip;
	rowId = clip->row_id_at(newNoteRowId);
}

Error ConsequenceNoteRowMute::revert(TimeType time, ModelStack* modelStack) {
	int32_t place = 0;
	NoteRow* noteRow = rowId ? clip->find_row(*rowId, &place) : nullptr;
	if (!noteRow) {
#if ALPHA_OR_BETA_VERSION
		FREEZE_WITH_ERROR("E478"); // the row this record names is gone: a step that cannot undo exactly
#endif
		return Error::BUG;
	}

	ModelStackWithNoteRow* modelStackWithNoteRow =
	    modelStack->addTimelineCounter(clip)->addNoteRow(clip->getNoteRowId(noteRow, place), noteRow);

	// Call this instead of Clip::toggleNoteRowMute(), cos that'd go and log another Action
	noteRow->toggleMute(modelStackWithNoteRow,
	                    playbackHandler.isEitherClockActive() && modelStackWithNoteRow->song->isClipActive(clip));

	return Error::NONE;
}
