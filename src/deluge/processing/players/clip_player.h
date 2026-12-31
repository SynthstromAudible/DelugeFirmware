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

#include "model/note/note.h"
#include "processing/players/row_player.h"
#include "project/note_probability.h"
#include "project/sequence_direction.h"
#include "project/topology/ids.h"

import std.compat;

class InstrumentClip;
class ModelStackWithNoteRow;
class ModelStackWithTimelineCounter;
class NoteRow;
class Song;
class SoundInstrument;

namespace deluge::model {
struct ClipRows;
struct TrackEntry;
} // namespace deluge::model

namespace deluge::players {

struct Advance;
struct OwnerPlayers;
struct PendingNoteOn;
struct PendingNoteOnList;
struct PlayedRow;

/// @brief Where a row played from its published record stands (ClipPlayer::slot_play()), as a model stack that names
///        no model row reads it.
struct SlotPlay {
	int32_t pos{0};          ///< its last processed position
	int32_t live_pos{0};     ///< its position now, between ticks
	int32_t length{0};       ///< its loop length: its own, else the clip's
	int32_t repeat_count{0}; ///< its repeat count
	bool reversed{false};    ///< whether it plays reversed now
	bool independent{false}; ///< whether it plays from its own position
	project::SequenceDirection direction{project::SequenceDirection::OBEY_PARENT}; ///< its effective direction
};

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
///        Tiers: the render plays it, and rewrites its players at each take; off the render it is read and written
///        only with the render held (counted: rowPlayReadsUnheld(), rowPlayWritesUnheld()), but for a reader of the
///        rows' play state, which reads its clip's observation (row_play_view()). Room is made only off the render,
///        so the render allocates nothing in it.
class ClipPlayer {
public:
	explicit ClipPlayer(InstrumentClip& clip) : clip_(clip) {}
	ClipPlayer(const ClipPlayer&) = delete;
	ClipPlayer& operator=(const ClipPlayer&) = delete;

	[[nodiscard]] InstrumentClip& clip() const noexcept { return clip_; }

	/// @brief [interaction] Room for @p rows row players, grown and never shrunk, the render held off while it grows.
	/// @return Whether room was made: false where there was room already, or no memory for more.
	bool reserve_rows(int32_t rows) noexcept;
	[[nodiscard]] int32_t row_capacity() const noexcept { return static_cast<int32_t>(rows_.capacity()); }

	/// @brief [render], or [interaction] with the render held off: plays @p rows from now on (null: none), each row's
	///        player found by its id. A row kept keeps its state; a new row starts afresh; a kit row's drum is the one
	///        @p tracks names for its kit row; a pending one a seek or step passed over seeks where the clip stands.
	///        Rows past the room made play nothing (counted: rowPlayerRoomMisses). A row dropped while it sounds stops,
	///        in @p song, the clip's.
	void take_rows(::Song& song, const model::ClipRows* rows, const model::TrackEntry* tracks) noexcept;

	/// @brief [render], or [interaction] with the render held off: each kit row's player finds its drum again in
	///        @p tracks (its kit's entry in the track table the render reads now; null: none), as take_rows() would.
	void take_drums(const model::TrackEntry* tracks) noexcept;

	/// @return @p row's player, or null where the clip has none for it (an unbound row, or one made off the render
	///         and not claimed). The row's place in the clip's row list is the first place looked. [render], or off it
	///         with the render held: an unheld read off it is counted (rowPlayReadsUnheld()).
	[[nodiscard]] RowPlayer* find(const NoteRow& row) noexcept;
	[[nodiscard]] const RowPlayer* find(const NoteRow& row) const noexcept;
	/// @brief [interaction], the render held off, or for a clip the render cannot reach yet: @p row's player, made
	///        (pending: see RowPlayer::pending) where the row has none and room was made for it. Null for an unbound
	///        row, with no room (counted: rowPlayerRoomMisses), or unheld for a clip the render reaches (counted:
	///        rowPlayWritesUnheld()). On the render, find().
	[[nodiscard]] RowPlayer* claim(const NoteRow& row) noexcept;
	/// @brief [interaction], the render held off: @p row is about to lose its drum and its params (a deletion parks
	///        them): its player, until the take that drops it, plays and renders nothing of the row's sets.
	void drop_row_sets(const NoteRow& row) noexcept;
	/// @brief [interaction] Each of @p source's rows' play state, for the row at the same place in this clip's row
	///        list: a clone starts where its source stands, read with the render held. This clip must be one the
	///        render cannot reach yet.
	void copy_rows_from(const ClipPlayer& source) noexcept;
	/// @return Whether the render may reach this clip's players: it has handed the render a table (on the render: the
	///         render has taken one).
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
	/// @return The player of @p drum's row, or null where the clip's published table has none. The drum's hint
	///         (Drum::rowPlayerHint) is looked at first, then the rows; the hint is rewritten where it missed.
	///         [render], or off it with the render held, as find().
	[[nodiscard]] RowPlayer* row_player_of(const Drum& drum) noexcept;
	/// @return Whether the render plays this clip's rows from their published records: on the render, for a clip whose
	///         render no longer walks its rows and that has handed the render a table.
	[[nodiscard]] bool plays_published() const;
	/// @return The player at @p slot (a kit row's model stack id where the stack names no model row), or null for none
	///         there, or one pending.
	[[nodiscard]] const RowPlayer* slot_player(int32_t slot) const noexcept;
	[[nodiscard]] RowPlayer* slot_player(int32_t slot) noexcept {
		return const_cast<RowPlayer*>(std::as_const(*this).slot_player(slot));
	}
	/// @return Where the row at @p slot stands, or none (slot_player()).
	[[nodiscard]] std::optional<SlotPlay> slot_play(int32_t slot) const;
	/// @brief [render] For a kit clip played as published: each row's params (its box) seek @p pos, as the walk seeks
	///        each model row's manager.
	/// @param stack The clip's stack.
	/// @return Whether it did (false: not a kit's rows played as published).
	bool seek_kit_params(ModelStackWithTimelineCounter& stack, uint32_t pos);
	/// @return Whether the kit row at @p stack's slot (a stack naming no model row, the render playing the rows as
	///         published) allows note tails, by its player's drum and params; true for a slot with neither.
	[[nodiscard]] bool slot_allows_note_tails(ModelStackWithNoteRow& stack) const;
	/// @return @p player's place in the rows: its row's place in the published table's order.
	[[nodiscard]] int32_t slot_of(const RowPlayer& player) const noexcept {
		return static_cast<int32_t>(&player - rows_.data());
	}
	[[nodiscard]] const RowPlayer* row_player(project::NoteRowId id) const noexcept;
	/// @return Every row's player, in the published table's order.
	[[nodiscard]] std::span<RowPlayer> row_players() noexcept { return rows_; }
	[[nodiscard]] std::span<const RowPlayer> row_players() const noexcept { return rows_; }

	// The rows' playing (row_playing.cpp): each [render], or [interaction] with the render held off. The render plays
	// a clip whose rows it no longer walks (render_walks_rows()) from their published records; off the render, and for
	// a clip it still walks, from the model's rows.

	/// @brief [render] The rows' part of InstrumentClip::processCurrentPos: each row steps to now, then the note-ons
	///        it found sound by their probability, iterance and fill.
	void play_rows(ModelStackWithTimelineCounter& clip_stack);
	/// @brief [render] One model row's step (@p stack names it), its note-ons gathered into @p pending.
	/// @return The ticks to the row's next event.
	int32_t play_row(ModelStackWithNoteRow& stack, NoteRow& row, int32_t ticks_since_last, PendingNoteOnList& pending);
	/// @brief The clip moved @p ticks (InstrumentClip::incrementPos): the rows with their own position move with it
	///        once their next event is due.
	void advance_rows(int32_t ticks);
	/// @brief The clip sought @p new_pos (InstrumentClip::setPos): each row with its own position seeks it.
	void seek_rows(int32_t new_pos);
	/// @brief Every row resumes at the play position, a note under it late-started (CatchNotes) where @p
	/// may_make_sound.
	void resume_rows(ModelStackWithTimelineCounter& clip_stack, bool may_make_sound);
	/// @brief Every row's sounding note stops, sounded off where @p sound_change.
	void stop_rows(ModelStackWithTimelineCounter& clip_stack, bool sound_change);
	/// @brief The note @p row sounds stops (@p note, where given, for its lift), sounded off where @p sound_change.
	void stop_row(ModelStackWithNoteRow& stack, NoteRow& row, bool sound_change = true, const Note* note = nullptr);
	/// @brief @p row's @p note starts late, the play position already inside it (CatchNotes).
	void late_start(ModelStackWithNoteRow& stack, NoteRow& row, const Note& note);
	/// @brief @p row resumes at the play position (NoteRow::toggleMute's unmute, a follow-up).
	void resume_row(ModelStackWithNoteRow& stack, NoteRow& row, bool may_make_sound);
	/// @brief [this the clone's player] A recording's clone hands @p clone_row back to its original's row
	///        (@p original_row, null for none): the original resumes silently, and the clone's note ends where the
	///        original's does not carry it on.
	void resume_row_from_clone(ModelStackWithNoteRow& original_stack, NoteRow* original_row,
	                           ModelStackWithNoteRow& clone_stack, NoteRow& clone_row);
	/// @brief [this the clone's player] As resume_row_from_clone(), for a melodic clone: its original's row at
	///        @p clone_row's pitch, found from the original's published rows where the render plays it so (it reads
	///        no row list it does not walk), else from the original's model rows.
	void resume_row_from_clone_at_y(ModelStackWithTimelineCounter& original_stack, ModelStackWithNoteRow& clone_stack,
	                                NoteRow& clone_row);
	/// @brief [render] @p row, a recording's original's, resumes where it stands with no sound: a note under the play
	///        position is taken to be sounding.
	void silently_resume(ModelStackWithNoteRow& stack, NoteRow& row);
	/// @return @p row's play position now, between ticks.
	[[nodiscard]] uint32_t live_pos(const ModelStackWithNoteRow& stack, NoteRow& row);
	/// @return Whether a row the tier reading plays holds a note: on the render its published rows as it plays them
	///         (a row made since the table it took, none; none before it takes one, for a clip whose rows it does not
	///         walk), off it the model's.
	[[nodiscard]] bool plays_any_notes() const noexcept;

private:
	[[nodiscard]] std::size_t place_of(const NoteRow& row) const noexcept;
	/// @p row of the model, as its player plays it (@p scratch where it has none).
	[[nodiscard]] PlayedRow played_row(NoteRow& row, int32_t stack_id, RowPlayer& scratch) noexcept;
	/// Calls @p fn for each row the tier reading plays: the published rows on the render where it plays them, else the
	/// model's.
	template <class Fn>
	void for_each_row(Fn fn);
	[[nodiscard]] bool reversed(const PlayedRow& row) const noexcept;
	[[nodiscard]] int32_t length(const PlayedRow& row) const noexcept;
	[[nodiscard]] int32_t last_pos(const PlayedRow& row) const noexcept;
	[[nodiscard]] int32_t repeat_count_of(const PlayedRow& row) const noexcept;
	[[nodiscard]] project::SequenceDirection direction_of(const PlayedRow& row) const noexcept;
	[[nodiscard]] int32_t cut_pos(const PlayedRow& row, const ModelStackWithTimelineCounter& clip_stack) const;
	[[nodiscard]] Advance advance_at(const PlayedRow& row, const ModelStackWithTimelineCounter& clip_stack,
	                                 int32_t ticks_since_last, bool playing_reversed, bool did_pingpong,
	                                 bool may_interpolate) const;
	[[nodiscard]] OwnerPlayers players_of(const PlayedRow& row);
	[[nodiscard]] bool auditioning(const PlayedRow& row) const;
	void mpe_values(const PlayedRow& row, int16_t* values);
	int32_t play_row(ModelStackWithTimelineCounter& clip_stack, PlayedRow& row, int32_t ticks_since_last,
	                 PendingNoteOnList* pending);
	void send_pending(ModelStackWithTimelineCounter& clip_stack, PendingNoteOn& pending);
	[[nodiscard]] bool note_still_sounding(ModelStackWithNoteRow& stack, const PlayedRow& row, SoundInstrument* output);
	void play_note(bool on, ModelStackWithNoteRow& stack, PlayedRow& row, const Note* note, int32_t ticks_late = 0,
	               uint32_t samples_late = 0, bool note_might_be_constant = false,
	               PendingNoteOnList* pending = nullptr);
	void stop_row(ModelStackWithNoteRow& stack, PlayedRow& row, bool sound_change, const Note* note = nullptr);
	void late_start(ModelStackWithNoteRow& stack, PlayedRow& row, const Note* note);
	void maybe_start_late(ModelStackWithNoteRow& stack, PlayedRow& row, int32_t live_pos);
	void resume_row(ModelStackWithNoteRow& stack, PlayedRow& row, bool may_make_sound);
	void silently_resume(ModelStackWithNoteRow& stack, PlayedRow& row);
	[[nodiscard]] uint32_t live_pos(const PlayedRow& row, bool playing_reversed) const;
	/// @brief [render] A row a take drops while its note sounds: the note ends (a melodic row's, from its record), in
	///        @p song, the clip's.
	void stop_dropped(::Song& song, RowPlayer& row);
	/// @brief The clip sought @p new_pos: @p row, where it has its own position, seeks it (seek_rows()).
	void seek_row(PlayedRow& row, int32_t new_pos);
	/// @brief [render] @p player, a pending row's that a seek or step passed over, now in a table: seeks where the
	///        clip stands.
	void reseek_row(RowPlayer& player);

	InstrumentClip& clip_;
	/// The rows played, in table order, then any pending ones; room (capacity) made off the render.
	std::vector<RowPlayer> rows_;
	/// Whether the taken table is a kit's (its rows' stack ids are their slots), as the clip's output was at the take:
	/// a clip's output changes kind only with its rows, so with a table the render takes before it plays it.
	bool kit_{false};
	int32_t ticks_til_next_row_event_{0};
	int32_t rows_ticks_behind_{0};
	ProbabilityMemory probability_{};
};

/// @brief Whether the render still walks @p clip's row list in the model: a clip being recorded from (its take's
///        rows are swapped through it), or an arrangement-only take while the arrangement records (its staged repeats
///        are swapped through its rows). Every other clip, a kit's included, it plays as published.
[[nodiscard]] bool render_walks_rows(const InstrumentClip& clip);

/// @brief [render], or off it with the render held: the player of @p row in @p clip, or null (an unbound row, or one
///        with no player yet). A reader off the render with the render live reads row_play_view() instead.
[[nodiscard]] RowPlayer* row_player_of(InstrumentClip& clip, const NoteRow& row) noexcept;
[[nodiscard]] const RowPlayer* row_player_of(const InstrumentClip& clip, const NoteRow& row) noexcept;
/// @brief [either tier] @p row's play state in @p clip: its player's on the render or with the render held, else as
///        last observed, by the row's id, where @p clip is the one its instrument plays; fresh state for a row with
///        no player. A row past those observed (counted: unobservedRowReads), or of a clip its instrument does not
///        play, is read from its player with the render held.
[[nodiscard]] RowPlayView row_play_view(const InstrumentClip& clip, const NoteRow& row) noexcept;
/// @return Whether the sequencer sounds a note of @p row in @p clip now, read as row_play_view() reads.
[[nodiscard]] inline bool row_sounding(const InstrumentClip& clip, const NoteRow& row) noexcept {
	return row_play_view(clip, row).sounding;
}
/// @brief [either tier] The ticks @p clip has moved since its rows were processed, read as row_play_view() reads.
[[nodiscard]] int32_t rows_ticks_behind_view(const InstrumentClip& clip) noexcept;
/// @brief [either tier] The position before which @p row's note-ons are ignored (RowPlayer::ignore_note_ons_before()),
///        0 for a row with no player; read with the render held where it may be rewriting the players.
[[nodiscard]] uint32_t row_ignore_note_ons_before(const InstrumentClip& clip, const NoteRow& row) noexcept;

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
