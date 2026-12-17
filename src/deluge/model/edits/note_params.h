#pragma once

/// @file
/// @brief A note's and a row's own params changed as Edits: the held-note encoders, the row editor and the menus'
///        note editors change values through them.

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/note_address.h"
#include "project/note_params.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vector>

class InstrumentClip;
class NoteRow;

namespace deluge::edits {

/// @brief What a turn on a set of notes writes, and what its popup shows.
struct NoteParamTurn {
	/// The value shown: a probability (with its latch bit when one note is turned), an iterance packed, a fill mode.
	int32_t shown = 0;
	/// Whether the probability shown is latched to the notes before it.
	bool latched = false;
	/// The value every note reached takes: a probability (with its latch bit), an iterance packed, a fill mode.
	int32_t value = 0;
	/// For several notes: whether every note but the leftmost latches its probability to the leftmost's.
	bool latch_others = false;
	/// The leftmost note's position, which keeps @ref value unlatched.
	int32_t leftmost = -1;
};

/// @brief What a probability, iterance or fill turn @p change makes of the notes @p notes reach, from their current
///        values: one note turns from its own value (a probability latching to equal ones before it), several from
///        the leftmost note's.
/// @param clip    The clip the notes are in.
/// @param notes   The notes.
/// @param change  The turn (a velocity turn has no shared value: nullopt).
/// @param changes False for a turn that only shows the value: the result is what is shown, unchanged.
/// @return The turn, or nullopt when the spans reach no note.
[[nodiscard]] std::optional<NoteParamTurn> note_param_turn(::InstrumentClip& clip,
                                                           std::span<const project::NoteSpan> notes,
                                                           const project::NoteParamChange& change, bool changes = true);

/// @brief What a probability, iterance or fill turn @p change makes of a value @p current, as `note_param_turn` turns
///        the note it starts from: what a held press shows and keeps when its notes are gone.
/// @param clip    The clip whose equal probabilities before @p pos a single note's probability latches to.
/// @param current The value turned from: a probability (with its latch bit), an iterance packed, a fill mode.
/// @param pos     The position of the note the value is from.
/// @param single  Whether the turn is on one note (not several, nor a square of several).
/// @param change  The turn (a velocity turn has no shared value: nullopt).
/// @param changes False for a turn that only shows the value.
/// @return The turn, or nullopt for a velocity turn or a turn by no detents.
[[nodiscard]] std::optional<NoteParamTurn> note_value_turn(::InstrumentClip& clip, int32_t current, int32_t pos,
                                                           bool single, const project::NoteParamChange& change,
                                                           bool changes = true);

/// @brief What a row param turn @p change makes of a row's value @p current.
/// @param changes False for a turn that only shows the value.
/// @return The value the row and its notes take (a probability, an iterance packed, a fill mode).
[[nodiscard]] int32_t row_param_turn(int32_t current, const project::RowParamChange& change, bool changes = true);

/// @return @p row's current value of the param @p param changes (a probability, an iterance packed, a fill mode).
[[nodiscard]] int32_t row_param_value(const ::NoteRow& row, project::RowParam param);

/// @brief A note param changed over a set of notes: one undo step; a held turn merges into its open step.
class SetNoteParams final : public ReversibleEdit {
public:
	/// @param notes  The notes the change reaches.
	/// @param change The param and how it changes.
	SetNoteParams(std::span<const project::NoteSpan> notes, project::NoteParamChange change);
	/// @return The edit that puts back every changed note's param.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return The bytes it holds, itself included.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return The key a held turn's edits merge under.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override;
	/// @return The scope of the notes' rows.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	std::vector<project::NoteSpan> notes_;
	project::NoteParamChange change_;
};

/// @brief Sets notes of one row to velocities outright (the velocity editor's pads and ramps), each with its copies
///        on every screen the clip's wrap editing spans. Merges with a held turn's other note edits on the row.
class SetNoteVelocities final : public ReversibleEdit {
public:
	/// @brief One note's velocity.
	struct Entry {
		int32_t pos;      ///< The note's position.
		uint8_t velocity; ///< Its velocity, 1 to 127.
	};

	/// @param row     The row.
	/// @param entries Its notes and their velocities, taken.
	SetNoteVelocities(project::NoteRowAddress row, std::vector<Entry>&& entries)
	    : row_(row), entries_(std::move(entries)) {}

	/// @return The row's notes before, as SetRowsNotes; Error::BUG for a row that is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return The bytes it holds, itself included.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return The key a held turn's edits merge under.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::NOTE_PARAMS; }
	/// @return The scope of the row.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::NoteRowAddress row_;
	std::vector<Entry> entries_;
};

/// @brief A row param changed, and every note of the row with it; a `PitchRow` target creates the row in the same undo
///        step as the change. A row's play direction is a plain row setting, which files no step of its own.
class SetRowParams final : public ReversibleEdit {
public:
	/// @param row    The row, or the pitch whose row the edit makes.
	/// @param change The param and how it changes.
	SetRowParams(project::RowAddress row, project::RowParamChange change);
	/// @return The edit that puts the row back, removing a row this edit made.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return The bytes it holds, itself included.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return The key a held turn's edits merge under.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override;
	/// @return The scope of the row: a named row's from construction, a pitch's once applied (its row's own).
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::RowAddress row_;
	project::RowParamChange change_;
	uint64_t scope_ = 0;
};

} // namespace deluge::edits
