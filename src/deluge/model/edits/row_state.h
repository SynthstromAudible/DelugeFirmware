#pragma once

#include "base/error.h"
#include "definitions_cxx.hpp" // SequenceDirection
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/note/note_vector.h"
#include "project/iterance.h"
#include "project/note_address.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>

namespace deluge::bridge {
struct RowTarget;
}

namespace deluge::edits {

/// @brief Sets a row to a state: there or not, its defaults (probability, iterance, fill), its direction and its notes.
///        The inverse of a row-wide edit: undo restores the row's defaults with its notes, and takes away a row the
///        edit made.
class SetRowState final : public ReversibleEdit {
public:
	/// @brief The state of the row @p target, as a value.
	/// @return The state, or an empty Inverse with no room.
	[[nodiscard]] static Inverse of(const bridge::RowTarget& target);
	/// @brief No row at @p y: the state before an edit that made the row @p row there.
	[[nodiscard]] static Inverse absent(project::NoteRowAddress row, int32_t y);

	/// @param row         The row.
	/// @param y           Its y, where it is made again if gone.
	/// @param exists      Whether the row is to be there.
	/// @param probability Its default probability.
	/// @param iterance    Its default iterance.
	/// @param fill        Its default fill.
	/// @param direction   Its play direction.
	/// @param notes       Its notes, taken.
	SetRowState(project::NoteRowAddress row, int32_t y, bool exists, uint8_t probability, project::Iterance iterance,
	            uint8_t fill, SequenceDirection direction, NoteVector&& notes)
	    : row_(row), y_(y), exists_(exists), probability_(probability), iterance_(iterance), fill_(fill),
	      direction_(direction), notes_(std::move(notes)) {}

	/// @brief Merges, as an inverse in a step, under @p key and @p scope: the run of edits that made it keeps it.
	void merges_as(MergeKey key, uint64_t scope) {
		key_ = key;
		scope_ = scope;
	}

	/// @return The row's state before, as SetRowState; Error::BUG when the row cannot be had or taken away.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes and its notes'.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return The key it was given to merge under, if any.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return key_; }
	/// @return Its scope under that key.
	[[nodiscard]] uint64_t merge_scope() const noexcept override { return scope_; }

private:
	project::NoteRowAddress row_;
	int32_t y_;
	bool exists_;
	uint8_t probability_;
	project::Iterance iterance_;
	uint8_t fill_;
	SequenceDirection direction_;
	NoteVector notes_;
	std::optional<MergeKey> key_;
	uint64_t scope_ = 0;
};

} // namespace deluge::edits
