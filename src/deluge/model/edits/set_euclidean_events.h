#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

import std.compat;

namespace deluge::edits {

/// @brief Spreads a number of notes evenly over a row (the euclidean turn).
///
/// A run of turns is one undo step; which turns take the step's earlier ones back is the gesture's to decide.
class SetEuclideanEvents final : public ReversibleEdit {
public:
	/// @param address           The row.
	/// @param newNumNotes       The notes to spread, already clamped.
	/// @param numStepsAvailable The steps they spread over.
	/// @param effectiveLength   The row's length, in ticks.
	/// @param squareWidth       One step's width, in ticks.
	SetEuclideanEvents(project::NoteRowAddress address, int32_t newNumNotes, int32_t numStepsAvailable,
	                   int32_t effectiveLength, uint32_t squareWidth)
	    : address_(address), newNumNotes_(newNumNotes), numStepsAvailable_(numStepsAvailable),
	      effectiveLength_(effectiveLength), squareWidth_(squareWidth) {}
	/// @return No inverse: the step's row pairs and lane record hold the row and its lanes; Error::BUG for a row that
	///         is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its row and lanes are held by the step's records, as pairs of what they were and are.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds no notes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return ROW_NOTES: a run of turns on one row is one step, its pairs the run's.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_NOTES; }
	/// @return The row, packed with its clip.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::NoteRowAddress address_;
	int32_t newNumNotes_;
	int32_t numStepsAvailable_;
	int32_t effectiveLength_;
	uint32_t squareWidth_;
};

} // namespace deluge::edits
