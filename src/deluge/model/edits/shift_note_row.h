#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

import std.compat;

namespace deluge::edits {

/// @brief Rotates one row's notes (and its automation and MPE, as asked) by some ticks.
///
/// A run of rotations that comes back to where it began keeps its undo step, whose undo then changes nothing.
class ShiftNoteRow final : public ReversibleEdit {
public:
	/// @param address             The row.
	/// @param shiftAmount         The ticks to rotate by (signed).
	/// @param shiftAutomation     Whether its automation rotates too.
	/// @param shiftSequenceAndMPE Whether its notes and MPE rotate.
	ShiftNoteRow(project::NoteRowAddress address, int32_t shiftAmount, bool shiftAutomation, bool shiftSequenceAndMPE)
	    : address_(address), shiftAmount_(shiftAmount), shiftAutomation_(shiftAutomation),
	      shiftSequenceAndMPE_(shiftSequenceAndMPE) {}

	/// @return No inverse: the step's row pairs and lane record hold the row and its lanes; Error::BUG for a row that
	///         is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its row and lanes are held by the step's records, as pairs of what they were and are.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return ROW_SHIFT: a run of rotations of one row is one step, its pairs the run's.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_SHIFT; }
	/// @return The row, packed with its clip.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::NoteRowAddress address_;
	int32_t shiftAmount_;
	bool shiftAutomation_;
	bool shiftSequenceAndMPE_;
};

} // namespace deluge::edits
