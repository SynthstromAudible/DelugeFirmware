#pragma once

/// @file
/// @brief A note's and a row's own params, read and changed by model address: what the menu's note and note-row
///        editors and the clip views' held-note encoders edit.

#include "project/iterance.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/sequence_direction.h"

#include <cstdint>
#include <optional>
#include <span>

namespace deluge::ui::scenes::bind {

/// @brief A note's and a row's own params, read and changed by address. Each write is one undo step (a held turn
///        extends its open step); the host raises the note and row editors' popups.
///
/// A write by detents moves one step whatever the offset's size (the editors take no acceleration), and changes every
/// note a span reaches relative to the leftmost one. A caller that turns held notes calls
/// `services::NoteEditSession::mark_turned()` itself.
class NoteEdits {
public:
	virtual ~NoteEdits() = default;

	/// @name Notes; a read of a square answers its notes' average velocity and its first note's other params
	/// @{
	/// @return The velocity of the note @p notes names, or the average over a square's notes; none with no note there.
	[[nodiscard]] virtual std::optional<uint8_t> velocity(project::NoteSpan notes) const = 0;
	/// @return The first note's probability, the latch above its low seven bits; none with no note there.
	[[nodiscard]] virtual std::optional<uint8_t> probability(project::NoteSpan notes) const = 0;
	/// @return The first note's iterance; none with no note there.
	[[nodiscard]] virtual std::optional<project::Iterance> iterance(project::NoteSpan notes) const = 0;
	/// @return The first note's fill; none with no note there.
	[[nodiscard]] virtual std::optional<project::FillMode> fill(project::NoteSpan notes) const = 0;
	/// @brief Change @p change's param on every note @p notes reach, as one undo step.
	virtual void change_notes(std::span<const project::NoteSpan> notes, project::NoteParamChange change) = 0;
	/// @}

	/// @name Rows; a read of a `PitchRow` answers none
	/// @{
	[[nodiscard]] virtual std::optional<uint8_t> row_probability(project::RowAddress row) const = 0;
	[[nodiscard]] virtual std::optional<project::Iterance> row_iterance(project::RowAddress row) const = 0;
	[[nodiscard]] virtual std::optional<project::FillMode> row_fill(project::RowAddress row) const = 0;
	[[nodiscard]] virtual std::optional<project::SequenceDirection> row_direction(project::RowAddress row) const = 0;
	/// @brief Change @p change's param on @p row and every note on it, as one undo step; a `PitchRow` gets its row
	///        first.
	virtual void change_row(project::RowAddress row, project::RowParamChange change) = 0;
	/// @brief Set @p row's play direction; a `PitchRow` gets its row first.
	virtual void set_row_direction(project::RowAddress row, project::SequenceDirection direction) = 0;
	/// @}
};

} // namespace deluge::ui::scenes::bind
