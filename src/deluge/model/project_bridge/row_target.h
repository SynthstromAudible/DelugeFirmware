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

#include "project/note_address.h"

#include <cstdint>
#include <optional>

class Clip;
class InstrumentClip;
class NoteRow;
class Song;

namespace deluge::bridge {

/// @brief The runtime row a NoteRowAddress names, resolved for one write: trivially copyable, valid until the clip's
///        rows change. The row bridge's flat value, as LaneTarget is for a param.
struct RowTarget {
	::InstrumentClip* clip;          ///< The row's clip.
	::NoteRow* row;                  ///< The row.
	int32_t index;                   ///< Its place in clip->noteRows.
	int32_t y;                       ///< Melodic: the row's y note; kit: its index (the engine's stack id).
	project::NoteRowAddress address; ///< What it was resolved from.
};

/// @brief [interaction] The row @p address names.
/// @return The row, or nullopt when its clip or row is gone.
[[nodiscard]] std::optional<RowTarget> row_target(::Song& song, project::NoteRowAddress address);

/// @brief The loop length @p row of @p clip plays: its own where it loops on its own, else the clip's.
[[nodiscard]] int32_t loop_length_of(const ::Clip& clip, const ::NoteRow& row);

/// @brief The loop length @p target's row plays (loop_length_of(const Clip&, const NoteRow&)).
[[nodiscard]] int32_t loop_length_of(const RowTarget& target);

} // namespace deluge::bridge
