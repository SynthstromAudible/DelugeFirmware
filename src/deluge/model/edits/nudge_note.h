#pragma once

#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

#include <cstdint>
#include <expected>
#include <optional>

namespace deluge::edits {

/// @brief Nudges a row's note (and its automation and MPE, as asked) by a few ticks, in every screen of a width.
class NudgeNote final : public ReversibleEdit {
public:
	/// @param address         The row.
	/// @param intendedPos     Position of the note to nudge, in ticks.
	/// @param offset          Nudge distance, in ticks (signed).
	/// @param wrapEditLevel   Screen width in ticks: the edit applies at the same offset in every screen of this width.
	/// @param nudgeAutomation Whether to drag the automation along.
	/// @param nudgeMPE        Whether to drag the MPE expression along.
	NudgeNote(project::NoteRowAddress address, int32_t intendedPos, int32_t offset, uint32_t wrapEditLevel,
	          bool nudgeAutomation, bool nudgeMPE)
	    : address_(address), intendedPos_(intendedPos), offset_(offset), wrapEditLevel_(wrapEditLevel),
	      nudgeAutomation_(nudgeAutomation), nudgeMPE_(nudgeMPE) {}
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
	int32_t intendedPos_;
	int32_t offset_;
	uint32_t wrapEditLevel_;
	bool nudgeAutomation_;
	bool nudgeMPE_;
};

} // namespace deluge::edits
