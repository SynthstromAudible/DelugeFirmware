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

#include "model/note/note_row_vector.h"
#include "model/note/note_row.h"
#include "modulation/params/param_collection.h"
#include "project/edit_guard.h"
import std.compat;

// Each structural change announces itself (ParamCollection::noteSetChanged): the rows after it move, so the players of
// the drums they play rebind or re-point at the render's next block start, which walks the players only then.

NoteRow* NoteRowVector::insertNoteRowAtIndex(int32_t index) {
	if (!insertAt(index)) {
		return nullptr;
	}
	ParamCollection::noteSetChanged();
	return &(*this)[index];
}

void NoteRowVector::deleteNoteRowAtIndex(int32_t startIndex, int32_t numToDelete) {
	erase(begin() + startIndex, begin() + startIndex + numToDelete); // Runs the NoteRows' destructors
	ParamCollection::noteSetChanged();
}

void NoteRowVector::swapRows(int32_t a, int32_t b) {
	// One section for the whole swap: each row's move-assign is its own section, but between them one row would be
	// in both places and the other in neither.
	deluge::project::EditGuard guard{deluge::project::ModelEdit::RowList, edits_hold()};
	std::swap((*this)[a], (*this)[b]);
	ParamCollection::noteSetChanged();
}

NoteRow* NoteRowVector::insertNoteRowAtY(int32_t y, int32_t* getIndex) {
	int32_t i = firstAtOrAfter(y);
	NoteRow* noteRow = insertNoteRowAtIndex(i);
	if (noteRow) {
		if (getIndex) {
			*getIndex = i;
		}
		noteRow->setY(y); // row not yet bound → writes only the engine field y_
	}
	return noteRow;
}
