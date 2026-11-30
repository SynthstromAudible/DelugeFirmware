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

#include "model/edits/kit_row_edits.h"

#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/instrument/kit_reconciler.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/doc_note_row.h"
#include "project/song.h"
#include "project/topology/topology.h"

#include <algorithm>
#include <utility>

namespace deluge::edits::writes {

namespace {

/// The place of the row @p id in @p rows, or nullopt.
[[nodiscard]] std::optional<std::ptrdiff_t> place_of(const project::Kit& rows, project::KitRowId id) {
	const auto at = std::ranges::find(rows.rows, id, &project::KitRow::id);
	return at != rows.rows.end() ? std::optional{at - rows.rows.begin()} : std::nullopt;
}

/// @p at held to [0, @p size].
[[nodiscard]] std::ptrdiff_t clamped(int32_t at, std::size_t size) {
	return std::clamp<std::ptrdiff_t>(at, 0, static_cast<std::ptrdiff_t>(size));
}

} // namespace

std::expected<project::KitRowId, Error> add_kit_row(Context& ctx, ::Kit& kit, int32_t at, project::DocDrum drum,
                                                    std::optional<project::KitRowId> id) {
	model::RecordOperation operation{ctx.song};
	project::Kit* rows = model::kit_record(ctx.song, kit);
	if (rows == nullptr) {
		return std::unexpected(Error::BUG);
	}
	const project::KitRowId row = id ? *id : project::KitRowId{ctx.song.generateNewDrumId()};
	project::DocDrum* held = ctx.model.drum_structure.find(std::to_underlying(row));
	if (held == nullptr) {
		ctx.model.drum_structure.getOrCreate(std::to_underlying(row)) = std::move(drum);
	}
	else if (!id) {
		return std::unexpected(Error::BUG); // a minted id another record holds
	}
	if (!place_of(*rows, row)) {
		rows->rows.insert(rows->rows.begin() + clamped(at, rows->rows.size()), project::KitRow{.id = row});
	}
	return row;
}

void remove_kit_row(Context& ctx, ::Kit& kit, project::KitRowId id) {
	model::RecordOperation operation{ctx.song};
	if (project::Kit* rows = model::kit_record(ctx.song, kit)) {
		std::erase_if(rows->rows, [&](const project::KitRow& row) { return row.id == id; });
	}
}

void move_kit_row(Context& ctx, ::Kit& kit, project::KitRowId id, int32_t to) {
	model::RecordOperation operation{ctx.song};
	project::Kit* rows = model::kit_record(ctx.song, kit);
	const std::optional<std::ptrdiff_t> from = rows != nullptr ? place_of(*rows, id) : std::nullopt;
	if (!from) {
		return;
	}
	const project::KitRow row = rows->rows[*from];
	rows->rows.erase(rows->rows.begin() + *from);
	rows->rows.insert(rows->rows.begin() + clamped(to, rows->rows.size()), row);
}

Error set_note_row_kit_row(Context& ctx, ::InstrumentClip& clip, project::NoteRowId row,
                           std::optional<project::KitRowId> kit_row) {
	model::RecordOperation operation{ctx.song};
	for (NoteRow& note_row : clip.noteRows) {
		if (note_row.row_id() == row && note_row.docNoteRow_ != nullptr) {
			note_row.docNoteRow_->kit_row = kit_row;
			return Error::NONE;
		}
	}
	return Error::BUG;
}

} // namespace deluge::edits::writes
