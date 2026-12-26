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

#include "model/edits/row_notes.h"

#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/note_address.h"

import std.compat;

namespace deluge::edits {

uint64_t row_scope(project::NoteRowAddress address, uint32_t run_tag) noexcept {
	const uint64_t row =
	    (static_cast<uint64_t>(std::to_underlying(address.clip)) << 32) | std::to_underlying(address.row);
	return run_tag == 0 ? row : (row * 0x9E3779B97F4A7C15ULL) ^ run_tag;
}

std::optional<bridge::RowTarget> row_or_remade(Context& ctx, project::NoteRowAddress address, int32_t y, bool kit) {
	::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, address.clip);
	if (clip == nullptr) {
		return std::nullopt;
	}
	if (std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, address)) {
		return target;
	}
	if (kit) {
		return std::nullopt;
	}
	{
		// A row made is a structural write: the records and the render's table take it at once
		model::RecordOperation operation{ctx.song};
		if (clip->make_row_at(y, address.row) == nullptr) {
			return std::nullopt; // another row holds its y: never two rows at one
		}
	}
	return bridge::row_target(ctx.song, address);
}

} // namespace deluge::edits
