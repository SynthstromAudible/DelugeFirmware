#pragma once

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/param_edit.h"

import std.compat;

namespace deluge::edits {

/// @brief A note's MPE taken up off its row: each expression dimension's nodes, at positions from the note's.
class StolenExpression {
public:
	/// @return Whether it holds no node in any dimension.
	[[nodiscard]] bool empty() const noexcept;
	/// @return The bytes its nodes take.
	[[nodiscard]] std::size_t node_bytes() const noexcept;
	/// @return Each expression dimension's nodes, for project::steal_changed() and insert_stolen_changed().
	[[nodiscard]] std::array<project::StolenNodes, kNumExpressionDimensions>& dimensions() noexcept {
		return dimensions_;
	}

private:
	std::array<project::StolenNodes, kNumExpressionDimensions> dimensions_{};
};

/// @brief One note moved to another row of its clip.
struct NoteMove {
	project::NoteRowAddress from; ///< The row the note is on.
	int32_t pos;                  ///< Its position.
	/// The row it goes to: a row, or a melodic pitch (its row, made when the clip has none there); none takes the note
	/// off, as a kit's pad over no row does.
	std::optional<project::RowAddress> to;
	/// The length it is put down with, clamped to the gap it goes into; none keeps its own. A held note's move puts
	/// it down at the length its press holds, which a note placed on its row since may have cut short.
	std::optional<int32_t> length;
	/// MPE to put down with the note in place of its own, which is dropped: the whole MPE an earlier move of the note
	/// cut short (`MoveNotes::take_expression`). Empty: the note keeps its own.
	StolenExpression expression;
};

/// @brief Where one move left its note.
struct MovedNote {
	std::optional<project::NoteRowAddress> row; ///< The row it went to; none when there was none to have or make.
	bool landed = false;                        ///< Whether the note is on it: false where a note was in the way.
};

/// @brief Moves notes between rows of one clip, their MPE with them (the screen transpose, the held notes' semitone
///        move and scroll ride). Every note is taken off before any is put down, so notes can trade rows. A note that
///        finds no place is gone, and one whose new gap is shorter than its MPE keeps only the part that fits: either
///        way its whole MPE is handed back (`take_expression`) for its next move. A row the move makes is left empty
///        by its undo.
class MoveNotes final : public ReversibleEdit {
public:
	/// @param clip  The clip.
	/// @param moves The notes and where they go, taken.
	MoveNotes(project::ClipAddress clip, std::vector<NoteMove>&& moves) : clip_(clip), moves_(std::move(moves)) {}
	/// Defined with `apply`, so the destructors the vtable names are the model's, not a copy a caller's translation
	/// unit placed in SDRAM code.
	~MoveNotes() override;
	MoveNotes(const MoveNotes&) = delete;
	MoveNotes& operator=(const MoveNotes&) = delete;
	MoveNotes(MoveNotes&&) = delete;
	MoveNotes& operator=(MoveNotes&&) = delete;

	/// @return Every source and destination row's notes before, as SetRowsNotes; Error::BUG for a gone clip.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its lanes are held by the step's lane record; its inverse restores the rest (the rows it made).
	[[nodiscard]] bool keeps_lanes() const noexcept override { return true; }
	/// @return The bytes it holds, itself and its kept MPE's nodes included.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return Whether it has no move.
	[[nodiscard]] bool empty() const noexcept { return moves_.empty(); }
	/// @return Where each move left its note, in the moves' order: one per move once applied, none before.
	[[nodiscard]] const std::vector<MovedNote>& moved() const noexcept { return moved_; }
	/// @return Move @p i's whole MPE, taken, once applied: what a note that found no place, or whose new gap cut its
	///         MPE short, was taken up with (or the MPE the move was given for a note that was not there); empty
	///         otherwise. @p i must be below `moved()`'s count.
	[[nodiscard]] StolenExpression take_expression(size_t i) noexcept { return std::move(kept_[i]); }

private:
	project::ClipAddress clip_;
	std::vector<NoteMove> moves_;
	std::vector<MovedNote> moved_;
	std::vector<StolenExpression> kept_;
};

/// @brief @p expression put down on the note at @p pos of @p row, its lanes held by @p step (none: unrecorded):
///        what an earlier `MoveNotes` handed back, once the note is placed again. It is emptied, unless the note's gap
///        cut it short, when it stays whole for the note's next move.
void put_down_expression(Song& song, const project::NoteRowAddress& row, int32_t pos, Action* step,
                         StolenExpression& expression);

} // namespace deluge::edits
