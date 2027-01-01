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
#pragma once
/// @file
/// @brief How a song reaches what it holds of a clip's note rows beyond their records (whether a clip makes and drops
/// its rows, whether it records a take, the engine row a made record needs), and the sink a transaction hands a write
/// to see a row as it stands before it is written.

#include "project/note_address.h"
#include "project/shared.h"
#include "project/topology/ids.h"

import std.compat;
import deluge.project.row_order;

namespace deluge::project {

class Song;
struct DocNoteRow;

/// @brief What the app does for a note row the song's records alone cannot: a song with none installed makes and
///        drops no row, and every clip's rows are ordered by pitch.
struct RowAccess {
	/// @return Whether @p clip's rows are ordered by pitch (a melodic clip's, or a clip that is gone); false where the
	///         user orders them (a kit clip's, whose order is a record of its own: RowOrderRecords). Null: every clip's
	///         are.
	bool (*orders_by_pitch)(const Song& song, ClipId clip, void* context){nullptr};
	/// @return The record of a row made at @p address from @p version (its y and id), nullptr where none could be
	///         made (another row holds its y, or there is no room). Null: none is made.
	DocNoteRow* (*make)(Song& song, const NoteRowAddress& address, const DocNoteRow& version, void* context){nullptr};
	/// @return Whether the row at @p address was held, and is now gone. Null: no row is dropped.
	bool (*drop)(Song& song, const NoteRowAddress& address, void* context){nullptr};
	/// @return @p clip's rows in order; none for a clip whose rows are ordered by pitch, or that is gone. Null: none.
	std::optional<RowOrder> (*order)(const Song& song, ClipId clip, void* context){nullptr};
	/// @brief @p clip's rows take @p order: the rows it names that the clip holds, in its order, then any others in
	///        theirs. Null: no row moves.
	void (*reorder)(Song& song, ClipId clip, const RowOrder& order, void* context){nullptr};
	/// What the app's functions are given.
	void* context{nullptr};
};

/// @brief What runs before a note row is written, made or dropped, with the row as it stands (none where it is
///        absent).
struct RowNoted {
	void (*note)(const NoteRowAddress& key, const Shared<DocNoteRow>& before, void* context){nullptr};
	void* context{nullptr};
	/// @return Whether note() keeps @p key's row as it stands: a transaction that keeps what it notes, under a recorded
	///         write, with @p key not noted yet. Null keeps every row.
	bool (*wants)(const NoteRowAddress& key, void* context){nullptr};
};

/// @brief What runs before a kit clip's row order is changed (a row made, dropped or moved), with the order as it
///        stands (none for a clip ordered by pitch).
struct RowOrderNoted {
	void (*note)(const uint32_t& clip, const Shared<RowOrder>& before, void* context){nullptr};
	void* context{nullptr};
	/// @return Whether note() keeps @p clip's order as it stands: a transaction that keeps what it notes, under a
	///         recorded write, with @p clip not noted yet. Null keeps every clip.
	bool (*wants)(const uint32_t& clip, void* context){nullptr};
};

/// @brief What runs once a note row's record may have changed: written, made or dropped. The app publishes the
///        clip's rows to the render from it.
struct RowsChanged {
	/// @p row is the row written; none where the clip's row list changes (a row made or dropped).
	void (*changed)(ClipId clip, std::optional<NoteRowId> row, void* context){nullptr};
	void* context{nullptr};
};

/// @brief What runs once a clip's fields or audio record may have changed: written or restored. The app publishes
///        the clip's view to the render from it.
struct ClipChanged {
	void (*changed)(ClipId clip, void* context){nullptr};
	void* context{nullptr};
};

} // namespace deluge::project
