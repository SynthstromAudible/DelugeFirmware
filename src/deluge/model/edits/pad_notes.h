#pragma once

/// @file
/// @brief The pad-entry Edits: a note placed, a square's notes removed, a note's length set. They implement the clip
///        grid's NoteWrites port (`ui/scenes/bind/ports/note_writes.h`) and the clip view's pad presses.

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_params.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>

namespace deluge::edits {

/// @brief A placed note: its row, place and the values it started with.
struct PlacedNoteValues {
	project::NoteRowAddress row; ///< The row it is on (made by the place for a pitch with none).
	int32_t pos;                 ///< Its position.
	int32_t length;              ///< Its length, clamped to the gap it went into.
	uint8_t velocity;            ///< Its velocity.
	uint8_t probability;         ///< Its probability, the row's default.
	project::Iterance iterance;  ///< Its iterance, the row's default.
	uint8_t fill;                ///< Its fill, the row's default.
};

/// @brief A note placed by a press: into an empty square, or one a tail reaches on a row with no tails (which cuts the
///        tail there). A pitch with no row has its row made in the same step; undo removes the note and keeps the row.
///        While the clip wrap-edits, every screen gets its copy. An occupied square refuses, changing nothing.
class PlaceNote final : public ReversibleEdit {
public:
	/// @param row          The row, or a melodic pitch with none yet.
	/// @param pos          Where the note starts, in ticks.
	/// @param length       Its length, clamped to the gap.
	/// @param square_width The pressed square's width: a note starting in it, or a tail into it, refuses the place.
	/// @param velocity     Its velocity; none: the instrument's default.
	PlaceNote(project::RowAddress row, int32_t pos, int32_t length, int32_t square_width,
	          std::optional<uint8_t> velocity = std::nullopt);

	/// @return The row's notes before, as SetRowNotes; Error::UNSPECIFIED for an occupied square and
	///         Error::INSUFFICIENT_RAM for no room, each with nothing changed (a made row removed); Error::BUG for a
	///         gone clip or a kit's pitch.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return ROW_NOTES: the presses on one row in a step keep its oldest notes.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_NOTES; }
	/// @return The row's scope: a named row's from construction, a pitch's once applied.
	[[nodiscard]] uint64_t merge_scope() const noexcept override { return scope_; }
	/// @return The note placed, once applied.
	[[nodiscard]] const std::optional<PlacedNoteValues>& placed() const noexcept { return placed_; }
	/// @return Whether the place made the row, once applied.
	[[nodiscard]] bool made_row() const noexcept { return made_row_; }

private:
	project::RowAddress row_;
	int32_t pos_;
	int32_t length_;
	int32_t square_width_;
	std::optional<uint8_t> velocity_;
	uint64_t scope_ = 0;
	std::optional<PlacedNoteValues> placed_;
	bool made_row_ = false;
};

/// @brief The notes starting in a span removed on every screen, with their MPE (a release-delete, NoteWrites::remove).
class RemoveNotes final : public ReversibleEdit {
public:
	/// @param notes The span: one note (length 0), or a square's notes.
	explicit RemoveNotes(project::NoteSpan notes) : notes_(notes) {}

	/// @return The row's notes before, as SetRowNotes; Error::BUG for a gone row.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return ROW_NOTES.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_NOTES; }
	/// @return The row's scope.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::NoteSpan notes_;
};

/// @brief One note's length set, clamped to the next note, on every screen (a tail, an extend, NoteWrites::set_tail and
///        change_lengths).
class SetNoteLength final : public ReversibleEdit {
public:
	/// @param row    The row.
	/// @param pos    The note's position.
	/// @param length Its new length, in ticks.
	SetNoteLength(project::NoteRowAddress row, int32_t pos, int32_t length) : row_(row), pos_(pos), length_(length) {}

	/// @return The row's notes before, as SetRowNotes; Error::BUG for a gone row or no note at @p pos.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return ROW_NOTES.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::ROW_NOTES; }
	/// @return The row's scope.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;
	/// @return The length set (the clamped one), once applied.
	[[nodiscard]] int32_t length_set() const noexcept { return length_set_; }

private:
	project::NoteRowAddress row_;
	int32_t pos_;
	int32_t length_;
	int32_t length_set_ = 0;
};

} // namespace deluge::edits
