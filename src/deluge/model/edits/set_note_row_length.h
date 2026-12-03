#pragma once

#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

#include <cstdint>
#include <expected>
#include <optional>

namespace deluge::edits {

/// @brief Sets a row's own length, trimming what falls past it.
class SetNoteRowLength final : public ReversibleEdit {
public:
	/// @param address   The row.
	/// @param newLength Its new length, in ticks.
	SetNoteRowLength(project::NoteRowAddress address, int32_t newLength) : address_(address), newLength_(newLength) {}
	/// @return SetRowNotes of the row's notes before, carrying the turn; Error::BUG for a row that is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes: it holds no notes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return ROW_NOTES: a run of turns on one row keeps its oldest snapshot.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_NOTES; }
	/// @return The row, packed with its clip.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;
	/// @return True: a turn and its opposite cancel the step, as the gesture always has.
	[[nodiscard]] bool cancels_on_return() const noexcept override { return true; }

private:
	project::NoteRowAddress address_;
	int32_t newLength_;
};

/// @brief [interaction] Lengthening into what an open run of length turns on this row trimmed: the run is undone,
///        notes and automation back, as the gesture always has before it sets the new length.
/// @param address    The row.
/// @param new_length The length about to be set.
/// @return Whether the run was undone.
bool resume_trimmed_run(Context& ctx, project::NoteRowAddress address, int32_t new_length);

} // namespace deluge::edits
