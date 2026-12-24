#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

import std.compat;

namespace deluge::edits {

/// @brief Clears a row's notes and MPE, and its automation, as asked.
class ClearNoteRow final : public ReversibleEdit {
public:
	/// @param address             The row.
	/// @param clearAutomation     Whether its automation goes too.
	/// @param clearSequenceAndMPE Whether its notes and MPE go.
	ClearNoteRow(project::NoteRowAddress address, bool clearAutomation, bool clearSequenceAndMPE)
	    : address_(address), clearAutomation_(clearAutomation), clearSequenceAndMPE_(clearSequenceAndMPE) {}
	/// @return SetRowNotes of the row's notes before; Error::BUG for a row that is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its lanes are held by the step's lane record, as pairs of what they were and are.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds no notes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return ROW_NOTES: edits of one row in one step keep the oldest snapshot.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_NOTES; }
	/// @return The row, packed with its clip.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::NoteRowAddress address_;
	bool clearAutomation_;
	bool clearSequenceAndMPE_;
};

} // namespace deluge::edits
