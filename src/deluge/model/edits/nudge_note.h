#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

import std.compat;

namespace deluge::edits {

/// @brief Nudges a row's note (and its automation and MPE, as asked) by a few ticks, in every screen of a width.
class NudgeNote final : public ReversibleEdit {
public:
	/// @param address         The row.
	/// @param intendedPos     Position of the note to nudge, in ticks.
	/// @param offset          Nudge distance, in ticks (signed).
	/// @param nudgeAutomation Whether to drag the automation along.
	/// @param nudgeMPE        Whether to drag the MPE expression along.
	NudgeNote(project::NoteRowAddress address, int32_t intendedPos, int32_t offset, bool nudgeAutomation, bool nudgeMPE)
	    : address_(address), intendedPos_(intendedPos), offset_(offset), nudgeAutomation_(nudgeAutomation),
	      nudgeMPE_(nudgeMPE) {}
	/// @return No inverse: the step's row pairs and lane record hold the row and its lanes; Error::BUG for a row that
	///         is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its row and lanes are held by the step's records, as pairs of what they were and are.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds no notes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return ROW_NOTES: a run of edits of one row is one step, its pairs the run's.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_NOTES; }
	/// @return The row, packed with its clip.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::NoteRowAddress address_;
	int32_t intendedPos_;
	int32_t offset_;
	bool nudgeAutomation_;
	bool nudgeMPE_;
};

} // namespace deluge::edits
