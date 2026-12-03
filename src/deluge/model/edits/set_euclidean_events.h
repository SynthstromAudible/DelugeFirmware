#pragma once

#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

#include <cstdint>
#include <expected>
#include <optional>

namespace deluge::edits {

/// @brief Spreads a number of notes evenly over a row (the euclidean turn).
///
/// A run of turns is one undo step; which turns take the step's earlier ones back is the gesture's to decide.
class SetEuclideanEvents final : public ReversibleEdit {
public:
	/// @param address           The row.
	/// @param offset            The change in count this turn makes (the new count less the row's): the run's
	///                          inverse sums it over the run's turns.
	/// @param newNumNotes       The notes to spread, already clamped.
	/// @param numStepsAvailable The steps they spread over.
	/// @param effectiveLength   The row's length, in ticks.
	/// @param squareWidth       One step's width, in ticks.
	SetEuclideanEvents(project::NoteRowAddress address, int32_t offset, int32_t newNumNotes, int32_t numStepsAvailable,
	                   int32_t effectiveLength, uint32_t squareWidth)
	    : address_(address), offset_(offset), newNumNotes_(newNumNotes), numStepsAvailable_(numStepsAvailable),
	      effectiveLength_(effectiveLength), squareWidth_(squareWidth) {}
	/// @return SetRowNotes of the row's notes before, carrying the turn; Error::BUG for a row that is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes: it holds no notes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return ROW_NOTES: a run of turns on one row keeps its oldest snapshot.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_NOTES; }
	/// @return The row, packed with its clip.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::NoteRowAddress address_;
	int32_t offset_;
	int32_t newNumNotes_;
	int32_t numStepsAvailable_;
	int32_t effectiveLength_;
	uint32_t squareWidth_;
};

} // namespace deluge::edits
