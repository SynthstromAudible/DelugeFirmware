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

#pragma once

#include "model/note/note_row.h"
#include "util/container/ordered_pos_vector.h"
import std.compat;

class NoteRowVector final : public deluge::OrderedPosVector<NoteRow, &NoteRow::y_> {
public:
	NoteRow* insertNoteRowAtIndex(int32_t index);
	NoteRow* insertNoteRowAtY(int32_t y, int32_t* getIndex = nullptr);
	void deleteNoteRowAtIndex(int32_t index, int32_t numToDelete = 1);
	// Deep copies go through copy-assignment (`dst = src`), inherited from OrderedPosVector — each NoteRow is
	// copy-constructed (its param manager + notes deep-copied). Throws deluge::exception on OOM.

	/// @brief Swap two rows in place (a note-row drag).
	///
	/// @note A structural edit: the render walks the rows.
	/// @param a Index of the first row.
	/// @param b Index of the second row.
	void swapRows(int32_t a, int32_t b);

	/// @brief [interaction], or [render] to let go of a walk: whether the render walks this list in the model (a kit's
	///        rows, a take's) or plays it only as its clip published it (a melodic clip's). Its edits hold the render
	///        only while it walks it. Every list starts walked, a copy too.
	void set_render_walks(bool walks) noexcept { set_walks(walks); }
	/// @return Whether the render walks this list in the model.
	[[nodiscard]] bool render_walks() const noexcept { return walks(); }
	/// @return Whether an edit of this list holds the render off: while it walks it, or while a recording may.
	[[nodiscard]] bool edits_hold() const noexcept { return holds(); }
};
