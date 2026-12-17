#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

class Action;

namespace deluge::edits {

/// @brief Quantizes (or, a negative amount, humanizes) a row's notes. Within a run of turns in one step each turn
/// starts
///        from the run's oldest notes, so the amount is absolute: +3 then +6 lands where one +6 does.
class QuantizeRow final : public ReversibleEdit {
public:
	/// @param address   The row.
	/// @param increment The grid, in ticks.
	/// @param amount    How far toward the grid, in tenths (negative: how far to humanize).
	/// @param seed      The humanize draws' seed (mixed with the row, so rows humanize apart).
	QuantizeRow(project::NoteRowAddress address, int32_t increment, int32_t amount, uint32_t seed)
	    : address_(address), increment_(increment), amount_(amount), seed_(seed) {}

	/// @return The row's notes before the run, as SetRowNotes; Error::BUG for a gone row, with nothing changed.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return ROW_NOTES: a run of turns on the row keeps its oldest notes.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_NOTES; }
	/// @return The row.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::NoteRowAddress address_;
	int32_t increment_;
	int32_t amount_;
	uint32_t seed_;
};

/// @brief Puts back the oldest notes of every row run in @p step except those of @p rows, the records kept: a quantize
///        turn that no longer reaches a row an earlier turn of its run did leaves that row as it was. A nudge's run in
///        the same NOTE_NUDGE step goes back too, as the whole step's partial undo before it did.
void restore_runs_except(Context& ctx, const Action& step, std::span<const project::NoteRowAddress> rows);

} // namespace deluge::edits
