#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

import std.compat;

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

	/// @return No inverse (the step's row pairs hold the row, the run's oldest kept); Error::BUG for a gone row, with
	///         nothing changed.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// Its row is held by the step's row pairs.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return RowRun: a run of turns on the row is one step, its pairs the run's.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::RowRun; }
	/// @return The row.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::NoteRowAddress address_;
	int32_t increment_;
	int32_t amount_;
	uint32_t seed_;
};

/// @brief Puts back the notes every row @p step's row pairs hold had before the step, but for @p rows, the pairs kept:
///        a quantize turn that no longer reaches a row an earlier turn of its run did leaves that row as it was. A
///        nudge's row in the same NOTE_NUDGE step goes back too, as the whole step's partial undo before it did.
void restore_runs_except(Context& ctx, const Action& step, std::span<const project::NoteRowAddress> rows);

} // namespace deluge::edits
