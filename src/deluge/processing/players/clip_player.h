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
#include "project/note_probability.h"
#include "project/topology/ids.h"

import std.compat;

class InstrumentClip;
class NoteRow;

namespace deluge::model {
struct ClipRows;
struct TrackEntry;
} // namespace deluge::model

namespace deluge::players {

/// @brief What a clip's probability draws remember: each value's last result and the clip position it was drawn at
///        (-1: none since playback started), so the rows that share a value share the draw at one position.
struct ProbabilityMemory {
	std::array<bool, project::kProbabilityValueCount> last{};
	std::array<int32_t, project::kProbabilityValueCount> pos{};
};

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

	[[nodiscard]] InstrumentClip& clip() const noexcept { return clip_; }

	/// @brief [interaction] Room for @p rows row players, grown and never shrunk, the render held off while it grows.
	/// @return Whether room was made.
	bool reserve_rows(int32_t rows);
	[[nodiscard]] int32_t row_capacity() const noexcept { return static_cast<int32_t>(rows_.capacity()); }

	/// @brief [render], or [interaction] with the render held off: plays @p rows from now on (null: none), each row's
	///        player found by its id. A row kept keeps its state; a new row starts afresh; a kit row's drum is the one
	///        @p tracks names for its kit row. Rows past the room made play nothing (counted: rowPlayerRoomMisses).
	void take_rows(const model::ClipRows* rows, const model::TrackEntry* tracks) noexcept;

	/// @return @p row's player, or null where the clip has none for it (an unbound row, or one made off the render
	///         and not claimed). The row's place in the clip's row list is the first place looked.
	[[nodiscard]] RowPlayer* find(const NoteRow& row) noexcept;
	[[nodiscard]] const RowPlayer* find(const NoteRow& row) const noexcept;
	/// @brief [interaction], the render held off, or for a clip the render cannot reach yet: @p row's player, made
	///        (pending: see RowPlayer::pending) where the row has none and room was made for it. Null for an unbound
	///        row, or with no room (counted: rowPlayerRoomMisses). On the render, find().
	[[nodiscard]] RowPlayer* claim(const NoteRow& row) noexcept;
	/// @brief [interaction] Each of @p source's rows' play state, for the row at the same place in this clip's row
	///        list: a clone starts where its source stands. This clip must be one the render cannot reach yet.
	void copy_rows_from(const ClipPlayer& source) noexcept;
	/// @return Whether the render may reach this clip's players: it has handed the render a table.
	[[nodiscard]] bool reachable() const noexcept;

	/// The ticks to the next event of any row: the rows are processed when it reaches 0.
	[[nodiscard]] int32_t& ticks_til_next_row_event() noexcept { return ticks_til_next_row_event_; }
	/// The ticks the clip has moved since its rows were last processed.
	[[nodiscard]] int32_t& rows_ticks_behind() noexcept { return rows_ticks_behind_; }
	[[nodiscard]] int32_t rows_ticks_behind() const noexcept { return rows_ticks_behind_; }
	/// @brief [either tier] The rows' next events are found again at the next tick: an edit changed them.
	void expect_rows() noexcept { ticks_til_next_row_event_ = 0; }
	[[nodiscard]] ProbabilityMemory& probability_memory() noexcept { return probability_; }

	/// @brief [render], or [interaction] held: publishes the rows' play state for the interaction tier, where this
	///        clip is the one its instrument plays (ActiveClipSets::observe()).
	void observe() const noexcept;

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
	[[nodiscard]] std::size_t place_of(const NoteRow& row) const noexcept;

	InstrumentClip& clip_;
	/// The rows played, in table order, then any pending ones; room (capacity) made off the render.
	std::vector<RowPlayer> rows_;
	int32_t ticks_til_next_row_event_{0};
	int32_t rows_ticks_behind_{0};
	ProbabilityMemory probability_{};
};

/// @brief Whether the render still walks @p clip's row list in the model: a kit's (its param managers live in its
///        rows), or a take an arrangement recording is making (its staged repeats are swapped through its rows).
[[nodiscard]] bool render_walks_rows(const InstrumentClip& clip);

/// @brief [either tier] The player of @p row in @p clip, or null (an unbound row, or one with no player yet).
[[nodiscard]] RowPlayer* row_player_of(InstrumentClip& clip, const NoteRow& row) noexcept;
[[nodiscard]] const RowPlayer* row_player_of(const InstrumentClip& clip, const NoteRow& row) noexcept;
/// @brief [either tier] @p row's play state in @p clip: its player's on the render or with the render held, else as
///        last observed where @p clip is the one its instrument plays; fresh state for a row with no player. A row
///        past those observed is read from its player (counted: unobservedRowReads).
[[nodiscard]] RowPlayView row_play_view(const InstrumentClip& clip, const NoteRow& row) noexcept;
/// @return Whether the sequencer sounds a note of @p row in @p clip now, read as row_play_view() reads.
[[nodiscard]] inline bool row_sounding(const InstrumentClip& clip, const NoteRow& row) noexcept {
	return row_play_view(clip, row).sounding;
}
/// @brief [either tier] The ticks @p clip has moved since its rows were processed, read as row_play_view() reads.
[[nodiscard]] int32_t rows_ticks_behind_view(const InstrumentClip& clip) noexcept;

/// @brief The player a write to @p row's play state goes to: claimed off the render (ClipPlayer::claim()), found on
///        it; null for none.
[[nodiscard]] RowPlayer* row_player_to_write(InstrumentClip& clip, const NoteRow& row) noexcept;

#ifdef DELUGE_HOST
/// Rows a take or a claim found no room for (the interaction tier makes room before it publishes).
extern uint32_t rowPlayerRoomMisses;
/// Unheld interaction reads of a row past those its clip's observation carries.
extern uint32_t unobservedRowReads;
#endif

} // namespace deluge::players
