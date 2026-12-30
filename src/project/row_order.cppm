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

module;

#include "project/topology/ids.h"

/// @file
/// @brief A kit clip's rows in order, by id: the record an undo puts a kit clip's row order back from.
export module deluge.project.row_order;

import std.compat;

export namespace deluge::project {

/// @brief A kit clip's rows in order, by id: the order its pads show them in and its save writes them in. A clip whose
///        rows are ordered by pitch has none.
struct RowOrder {
	std::vector<NoteRowId> rows;
	bool operator==(const RowOrder&) const = default;
	/// @return The heap the order holds beyond its own bytes.
	[[nodiscard]] std::size_t heap_bytes() const noexcept { return rows.capacity() * sizeof(NoteRowId); }
};

} // namespace deluge::project
