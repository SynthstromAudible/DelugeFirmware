#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>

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

	/// @brief The way back of a rotation: its notes rotated by @p shiftAmount, its lanes taken as @p lanes recorded
	/// them.
	ShiftNoteRow(project::NoteRowAddress address, int32_t shiftAmount, bool shiftAutomation, bool shiftSequenceAndMPE,
	             RecordedLanes lanes)
	    : address_(address), shiftAmount_(shiftAmount), shiftAutomation_(shiftAutomation),
	      shiftSequenceAndMPE_(shiftSequenceAndMPE), lanes_(std::move(lanes)) {}

	/// @return The way back: ShiftNoteRow by the opposite amount, holding the record of each lane it changed;
	///         Error::BUG for a row that is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return The way back's refusal: a lane changed since its record (RecordedLanes::refusal()).
	[[nodiscard]] Error refusal(Context& ctx) const override;
	[[nodiscard]] bool may_refuse() const noexcept override { return lanes_.has_value() && !lanes_->empty(); }
	void keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
	                 const project::DocBaselines& after) override;
	/// @return Its own bytes and its lanes' records.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return ROW_SHIFT: a run of rotations of one row is one inverse.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_SHIFT; }
	/// @return The row, packed with its clip.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;
	/// @brief Adds the newer rotation's amount and takes in its lanes' records: one inverse undoes the run.
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;

private:
	project::NoteRowAddress address_;
	int32_t shiftAmount_;
	bool shiftAutomation_;
	bool shiftSequenceAndMPE_;
	std::optional<RecordedLanes> lanes_; ///< On the way back: the lanes as recorded, not rotated again.
};

} // namespace deluge::edits
