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

#include "project/topology/ids.h"

import std.compat;

class Drum;

namespace deluge::project {
struct DocNoteRow;
} // namespace deluge::project

namespace deluge::players {

/// @brief One published row of a clip, as its clip player plays it: the row's record as the render last took it, the
///        kit row's drum, and where the row stands. Keyed by the row's id, so it keeps its state across a reorder of
///        the rows around it.
struct RowPlayer {
	project::NoteRowId id{};
	/// The record the render plays the row from (the clip's published table's), set at the take.
	const project::DocNoteRow* record{nullptr};
	/// The row's entry in the clip's published table: where ClipPlayer::model_row_of() looks first.
	std::size_t index{0};
	/// A kit row's drum, as the published track table names it by the row's kit row; null for any other row.
	Drum* drum{nullptr};

	/// @brief The row starts afresh as @p row: nothing played yet.
	void reset(project::NoteRowId row) noexcept { *this = RowPlayer{.id = row}; }
};

} // namespace deluge::players
