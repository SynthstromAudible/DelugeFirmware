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

#include "processing/players/row_player.h"
#include "project/topology/ids.h"

import std.compat;

class InstrumentClip;
class NoteRow;

namespace deluge::model {
struct ClipRows;
struct TrackEntry;
} // namespace deluge::model

namespace deluge::players {

/// @brief A clip's play state, render-owned: one row player per row of the clip's published table, keyed by the row's
///        id. Each instrument clip owns one, made with it; a clip keeps its rows' state while its instrument plays
///        another clip, since playback seeks and hands over rows of clips that are not playing. The clip's own
///        position, repeat count, launch and arm state join it later, leaving the output only its binding to its
///        active clip (ActiveClipSets).
///
///        Tiers: the render plays it; off the render it is read and written only with the render held, and room is
///        made only off the render, so the render allocates nothing in it.
class ClipPlayer {
public:
	explicit ClipPlayer(InstrumentClip& clip) : clip_(clip) {}
	ClipPlayer(const ClipPlayer&) = delete;
	ClipPlayer& operator=(const ClipPlayer&) = delete;

	/// @brief [interaction] Room for @p rows row players, grown and never shrunk, the render held off while it grows.
	/// @return Whether room was made.
	bool reserve_rows(int32_t rows);
	[[nodiscard]] int32_t row_capacity() const noexcept { return static_cast<int32_t>(rows_.capacity()); }

	/// @brief [render], or [interaction] with the render held off: plays @p rows from now on (null: none), each row's
	///        player found by its id. A row kept keeps its state; a new row starts afresh; a kit row's drum is the one
	///        @p tracks names for its kit row. Rows past the room made play nothing (counted: rowPlayerRoomMisses).
	void take_rows(const model::ClipRows* rows, const model::TrackEntry* tracks) noexcept;

	/// @return The player of the row @p id, or null where the clip's published table has none.
	[[nodiscard]] RowPlayer* row_player(project::NoteRowId id) noexcept;
	[[nodiscard]] const RowPlayer* row_player(project::NoteRowId id) const noexcept;
	/// @return Every row's player, in the published table's order.
	[[nodiscard]] std::span<RowPlayer> row_players() noexcept { return rows_; }
	[[nodiscard]] std::span<const RowPlayer> row_players() const noexcept { return rows_; }

	/// @brief [render] The model row @p row plays: the clip's row at the player's index, checked by its id, else found
	///        by it. Only a clip whose render still walks its row list may ask (render_walks_rows()): any other render
	///        call is a counted fault (render_row_list_read()) and finds nothing.
	[[nodiscard]] NoteRow* model_row_of(const RowPlayer& row) noexcept;

private:
	InstrumentClip& clip_;
	/// The rows played, in table order; room (capacity) made off the render.
	std::vector<RowPlayer> rows_;
};

/// @brief Whether the render still walks @p clip's row list in the model: a kit's (its param managers live in its
///        rows), or a take an arrangement recording is making (its staged repeats are swapped through its rows).
[[nodiscard]] bool render_walks_rows(const InstrumentClip& clip);

/// @brief [either tier] The player of @p row in @p clip, or null (an unbound row, or one the clip has not published).
[[nodiscard]] RowPlayer* row_player_of(InstrumentClip& clip, const NoteRow& row) noexcept;

#ifdef DELUGE_HOST
/// Rows a take found no room for (the interaction tier makes room before it publishes).
extern uint32_t rowPlayerRoomMisses;
#endif

} // namespace deluge::players
