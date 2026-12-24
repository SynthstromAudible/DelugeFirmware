#pragma once

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/note/note_vector.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"

import std.compat;

namespace deluge::edits {

/// @brief Doubles an instrument clip's length, its notes and automation repeated into the new half (the lanes held by
///        the step's lane record).
class MultiplyClip final : public ReversibleEdit {
public:
	/// @param clip         The clip.
	/// @param repeats_lanes Whether it repeats the lanes: the gesture's does; the redo of an undone multiply does not,
	///                      the step's lane record bringing them back.
	explicit MultiplyClip(project::ClipAddress clip, bool repeats_lanes = true)
	    : clip_(clip), repeats_lanes_(repeats_lanes) {}
	/// @return UnmultiplyClip of the clip's rows' notes and directions before; Error::BUG for a clip that is gone or
	///         not an instrument clip.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its lanes are held by the step's lane record, as pairs of what they were and are.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return True: a length change it makes back meets the lanes as the step's lane record leaves them (a shortening
	///         then finds nothing past the end to trim).
	[[nodiscard]] bool follows_lane_record() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipAddress clip_;
	bool repeats_lanes_;
};

/// @brief Undoes a MultiplyClip: each row's notes as they were, the clip and its rows of their own length halved, and
///        the play directions the multiply flattened put back (the step's lane record takes back the lanes' repeats).
///        Its inverse doubles the clip again.
class UnmultiplyClip final : public ReversibleEdit {
public:
	/// @brief One row's notes and play direction before the multiply.
	struct RowNotes {
		project::NoteRowId row;      ///< The row.
		NoteVector notes;            ///< Its notes.
		SequenceDirection direction; ///< Its own play direction.
	};

	/// @param clip      The clip.
	/// @param rows      Its rows' notes before the multiply, taken.
	/// @param direction The clip's play direction before.
	UnmultiplyClip(project::ClipAddress clip, std::vector<RowNotes>&& rows, SequenceDirection direction)
	    : clip_(clip), rows_(std::move(rows)), direction_(direction) {}

	/// @return MultiplyClip of the clip, its lanes not repeated; Error::BUG for a clip that is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return True: a length change it makes back meets the lanes as the step's lane record leaves them (a shortening
	///         then finds nothing past the end to trim).
	[[nodiscard]] bool follows_lane_record() const noexcept override { return true; }
	/// @return Its own bytes and its notes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;

private:
	project::ClipAddress clip_;
	std::vector<RowNotes> rows_;
	SequenceDirection direction_;
};

} // namespace deluge::edits
