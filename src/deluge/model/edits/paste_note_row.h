#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/note/note.h"
#include "project/note_address.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace deluge::edits {

/// @brief Pastes copied notes into a row.
class PasteNoteRow final : public ReversibleEdit {
public:
	/// @param address      The target row.
	/// @param notes        The notes to paste, from the copied window's start: the clipboard's, borrowed for the apply
	///                     only (only the inverse is kept).
	/// @param scaleFactor    Horizontal scale applied to the pasted notes.
	/// @param screenStartPos Start of the pasted region, in ticks: where a note at the copied window's start lands.
	/// @param screenEndPos   End of the pasted region, in ticks.
	PasteNoteRow(project::NoteRowAddress address, std::span<const Note> notes, float scaleFactor,
	             int32_t screenStartPos, int32_t screenEndPos)
	    : address_(address), notes_(notes), scaleFactor_(scaleFactor), screenStartPos_(screenStartPos),
	      screenEndPos_(screenEndPos) {}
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
	std::span<const Note> notes_; ///< The clipboard's notes, for the apply only.
	float scaleFactor_;
	int32_t screenStartPos_;
	int32_t screenEndPos_;
};

} // namespace deluge::edits
