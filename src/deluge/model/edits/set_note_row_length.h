#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

import std.compat;

namespace deluge::edits {

/// @brief Sets a row's own length, trimming what falls past it.
///
/// A run of length turns that comes back to where it began keeps its undo step, whose undo then changes nothing.
class SetNoteRowLength final : public ReversibleEdit {
public:
	/// @param address   The row.
	/// @param newLength Its new length, in ticks.
	/// @param played    The row's play position and whether it had one of its own, as the gesture read them before
	///                  resume_trimmed_run's revert could move them (none: read at apply).
	SetNoteRowLength(project::NoteRowAddress address, int32_t newLength,
	                 std::optional<std::pair<int32_t, bool>> played = std::nullopt)
	    : address_(address), newLength_(newLength), played_(played) {}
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
	int32_t newLength_;
	std::optional<std::pair<int32_t, bool>> played_;
};

/// @brief [interaction] Lengthening into what an open run of length turns on this row trimmed: the run is undone,
///        notes and automation back, as the gesture always has before it sets the new length.
/// @param address    The row.
/// @param new_length The length about to be set.
/// @return Whether the run was undone.
bool resume_trimmed_run(Context& ctx, project::NoteRowAddress address, int32_t new_length);

} // namespace deluge::edits
