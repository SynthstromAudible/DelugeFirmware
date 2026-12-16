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

#include "model/project_bridge/row_target.h"

#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "project/note_address.h"
#include <cstdint>
#include <optional>

namespace deluge::bridge {

std::optional<RowTarget> row_target(::Song& song, project::NoteRowAddress address) {
	::InstrumentClip* clip = instrument_clip_at(song, address.clip);
	int32_t index = 0;
	::NoteRow* row = clip != nullptr ? clip->find_row(address.row, &index) : nullptr;
	if (row == nullptr) {
		return std::nullopt;
	}
	return RowTarget{.clip = clip, .row = row, .index = index, .y = clip->getNoteRowId(row, index), .address = address};
}

int32_t loop_length_of(const ::Clip& clip, const ::NoteRow& row) {
	const int32_t own = row.loopLengthIfIndependent();
	return own != 0 ? own : clip.loopLength();
}

int32_t loop_length_of(const RowTarget& target) {
	return loop_length_of(*target.clip, *target.row);
}

} // namespace deluge::bridge
