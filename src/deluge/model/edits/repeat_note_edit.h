#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/note_params.h"

import std.compat;

namespace deluge::edits {

/// @brief Sets how many times a held square's note repeats within the square, on every screen the clip's wrap editing
///        spans (a setting of the clip).
///
/// A run of turns is one undo step; which turns take the step's earlier ones back is the gesture's to decide.
class RepeatNoteEdit final : public ReversibleEdit {
public:
	/// @param square    The held square: its row, start and width.
	/// @param new_count The notes the square holds after.
	RepeatNoteEdit(project::NoteSpan square, int32_t new_count) : square_(square), new_count_(new_count) {}
	/// @return No inverse (the step's row pairs hold the row); Error::BUG for a row that is gone, and
	///         Error::INSUFFICIENT_RAM with nothing changed when the repeats find no room.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes: it holds no notes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// Its row is held by the step's row pairs.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return RowRun: a run of turns on one square is one step, its pairs the run's.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::RowRun; }
	/// @return The row and the held square: a run is one square's turns.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	/// @return The tag that scopes a run to the held square (never 0).
	[[nodiscard]] uint32_t square_tag() const noexcept { return square_.pos + 1; }

	project::NoteSpan square_;
	int32_t new_count_;
};

} // namespace deluge::edits
