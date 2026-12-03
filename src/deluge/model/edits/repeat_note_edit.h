#pragma once

#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

#include <cstdint>
#include <expected>
#include <optional>

namespace deluge::edits {

/// @brief Sets how many times a held square's note repeats within the square, in every screen of a width.
class RepeatNoteEdit final : public ReversibleEdit {
public:
	/// @param address       The row.
	/// @param offset        The turn (+1 or -1).
	/// @param squareStart   The square's start, in ticks.
	/// @param squareWidth   Its width, in ticks.
	/// @param newNumNotes   The notes the square holds after.
	/// @param wrapEditLevel Screen width in ticks: the edit applies at the same place in every screen of this width.
	RepeatNoteEdit(project::NoteRowAddress address, int32_t offset, int32_t squareStart, int32_t squareWidth,
	               int32_t newNumNotes, uint32_t wrapEditLevel)
	    : address_(address), offset_(offset), squareStart_(squareStart), squareWidth_(squareWidth),
	      newNumNotes_(newNumNotes), wrapEditLevel_(wrapEditLevel) {}
	/// @return SetRowNotes of the row's notes before, carrying the turn; Error::BUG for a row that is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes: it holds no notes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return ROW_NOTES: a run of turns on one row keeps its oldest snapshot.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_NOTES; }
	/// @return The row and the held square: a run is one square's turns.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;
	/// @return True: a turn and its opposite cancel the step, as the gesture always has.
	[[nodiscard]] bool cancels_on_return() const noexcept override { return true; }

private:
	/// @return The tag that scopes a run to the held square (never 0).
	[[nodiscard]] uint32_t square_tag() const noexcept { return static_cast<uint32_t>(squareStart_) + 1; }

	project::NoteRowAddress address_;
	int32_t offset_;
	int32_t squareStart_;
	int32_t squareWidth_;
	int32_t newNumNotes_;
	uint32_t wrapEditLevel_;
};

} // namespace deluge::edits
