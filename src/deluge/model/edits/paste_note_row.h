#pragma once

#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

#include <cstdint>
#include <expected>
#include <optional>

class CopiedNoteRow;
namespace deluge::edits {

/// @brief Pastes a copied row's notes (and params) into a row.
class PasteNoteRow final : public ReversibleEdit {
public:
	/// @param address      The target row.
	/// @param copiedRow    The copied row to paste: the clipboard's, borrowed for the apply only (only the inverse is
	///                     kept).
	/// @param scaleFactor  Horizontal scale applied to the pasted notes.
	/// @param screenEndPos End of the pasted region, in ticks.
	PasteNoteRow(project::NoteRowAddress address, CopiedNoteRow& copiedRow, float scaleFactor, int32_t screenEndPos)
	    : address_(address), copiedRow_(copiedRow), scaleFactor_(scaleFactor), screenEndPos_(screenEndPos) {}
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
	CopiedNoteRow& copiedRow_; ///< The clipboard's row, for the apply only.
	float scaleFactor_;
	int32_t screenEndPos_;
};

} // namespace deluge::edits
