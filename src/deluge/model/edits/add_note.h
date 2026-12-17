#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/iterance.h"
#include "project/note_address.h"
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>

namespace deluge::edits {

/// @brief Adds a note to a row (the held-notes vertical drag places a note).
class AddNote final : public ReversibleEdit {
public:
	/// @param address     The row.
	/// @param pos         Where the note starts, in ticks.
	/// @param length      Its length, in ticks.
	/// @param velocity    Its velocity.
	/// @param probability Its probability.
	/// @param iterance    Its iterance.
	/// @param fill        Its fill.
	AddNote(project::NoteRowAddress address, int32_t pos, int32_t length, int32_t velocity, int32_t probability,
	        deluge::project::Iterance iterance, int32_t fill)
	    : address_(address), pos_(pos), length_(length), velocity_(velocity), probability_(probability),
	      iterance_(iterance), fill_(fill) {}
	/// @return SetRowNotes of the row's notes before; Error::BUG for a row that is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes: it holds no notes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return ROW_NOTES: edits of one row in one step keep the oldest snapshot.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_NOTES; }
	/// @return The row, packed with its clip.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;
	/// @return Whether the note was added (false when the engine refused it, e.g. an overlapping note).
	/// @pre Valid only after apply().
	[[nodiscard]] bool added() const { return added_; }

private:
	project::NoteRowAddress address_;
	int32_t pos_, length_, velocity_, probability_;
	deluge::project::Iterance iterance_;
	int32_t fill_;
	bool added_ = false;
};

} // namespace deluge::edits
