#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>

namespace deluge::edits {

/// @brief Removes the note at a position from a row (the held-notes vertical drag lifts a note).
class RemoveNote final : public ReversibleEdit {
public:
	/// @param address The row.
	/// @param pos     Where the note to remove is, in ticks.
	RemoveNote(project::NoteRowAddress address, int32_t pos) : address_(address), pos_(pos) {}
	/// @return SetRowNotes of the row's notes before; Error::BUG for a row that is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes: it holds no notes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return ROW_NOTES: edits of one row in one step keep the oldest snapshot.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_NOTES; }
	/// @return The row, packed with its clip.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::NoteRowAddress address_;
	int32_t pos_;
};

} // namespace deluge::edits
