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

import std;

export namespace deluge::project {

/// @brief A kit clip's rows in order, by id: the order its pads show them in and its save writes them in. A clip whose
///        rows are ordered by pitch has none.
struct RowOrder {
	std::vector<NoteRowId> rows;
	bool operator==(const RowOrder&) const = default;
	/// @return The heap the order holds beyond its own bytes.
	[[nodiscard]] std::size_t heap_bytes() const noexcept { return rows.capacity() * sizeof(NoteRowId); }
};

/// @return @p order's rows that @p named holds, in @p order's order: @p order as a step that left @p named judges it,
///         a row made since by no step taken as not there.
[[nodiscard]] RowOrder named_in(const RowOrder& order, const RowOrder& named) {
	RowOrder kept;
	kept.rows.reserve(order.rows.size());
	for (const NoteRowId row : order.rows) {
		if (std::ranges::contains(named.rows, row)) {
			kept.rows.push_back(row);
		}
	}
	return kept;
}

/// @return @p back with each row of @p live that neither it nor @p left names put before the row it precedes in @p live
///         (last where it precedes none): the order an undo puts back where its step left @p left, a row made since by
///         no step keeping its place. A row @p left names and @p back does not is the step's own, which the undo drops.
[[nodiscard]] RowOrder merged_into(const RowOrder& back, const RowOrder& live, const RowOrder& left) {
	RowOrder merged = back;
	merged.rows.reserve(back.rows.size() + live.rows.size());
	for (auto row = live.rows.rbegin(); row != live.rows.rend(); ++row) {
		if (std::ranges::contains(back.rows, *row) || std::ranges::contains(left.rows, *row)) {
			continue;
		}
		auto at = merged.rows.end();
		for (auto after = row.base(); after != live.rows.end(); ++after) {
			if (const auto found = std::ranges::find(merged.rows, *after); found != merged.rows.end()) {
				at = found;
				break;
			}
		}
		merged.rows.insert(at, *row);
	}
	return merged;
}

} // namespace deluge::project
