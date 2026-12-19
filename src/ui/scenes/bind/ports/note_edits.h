#pragma once

/// @file
/// @brief A note's and a row's own params, read and changed by model address: what the menu's note and note-row
///        editors and the clip views' held-note encoders edit.

#include "project/iterance.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/sequence_direction.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief Whether a turn writes or only reads: the first detent of a gesture shows the value it would change.
enum class TurnWrite : uint8_t { Read, Change };

/// @brief Held notes whose velocities differ, read as one: no one value to show, only which way a turn moved them.
struct MixedVelocities {
	bool operator==(const MixedVelocities&) const = default;
};

/// @brief A velocity turn's read: none before it has seen a note, the one velocity its notes share, or mixed.
using SeenVelocity = std::optional<std::variant<uint8_t, MixedVelocities>>;

/// @brief The error a row turn ran into, as `base::notify::notice_error_code` takes it.
struct TurnError {
	int16_t code = 0;
	bool operator==(const TurnError&) const = default;
};

/// @brief A probability, iterance or fill turn's read, after the turn.
struct TurnValue {
	/// Probability in twentieths (a latched one's latch above its low seven bits), an `Iterance::packed()` value, or a
	/// `FillMode` value.
	int32_t value = 0;
	bool latched = false;
};

/// @brief A note's and a row's own params, read and changed by address. Each write is one undo step (a held turn
///        extends its open step). A turn reads, or changes as @p write says, and returns what its caller shows.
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
	/// @brief Turn the velocity of every note @p notes reach by @p offset detents, as one undo step when @p write
	///        changes it. The held presses take their notes' new velocity, and the instrument's default velocity the
	///        one read.
	/// @return The velocity read after the turn.
	virtual SeenVelocity turn_velocity(std::span<const project::NoteSpan> notes, int32_t offset, TurnWrite write) = 0;
	/// @brief Turn @p change's param (probability, iterance or fill) on every note @p notes reach, as one undo step
	///        when @p write changes it.
	/// @return The value read after the turn; none for no note or held press to turn, or a refused change.
	virtual std::optional<TurnValue> change_notes(std::span<const project::NoteSpan> notes,
	                                              project::NoteParamChange change, TurnWrite write) = 0;
	/// @}

	/// @name Rows; a read of a `PitchRow` answers none
	/// @{
	[[nodiscard]] virtual std::optional<uint8_t> row_probability(project::RowAddress row) const = 0;
	[[nodiscard]] virtual std::optional<project::Iterance> row_iterance(project::RowAddress row) const = 0;
	[[nodiscard]] virtual std::optional<project::FillMode> row_fill(project::RowAddress row) const = 0;
	[[nodiscard]] virtual std::optional<project::SequenceDirection> row_direction(project::RowAddress row) const = 0;
	/// @brief Turn @p change's param on @p row and every note on it, as one undo step when @p write changes it; a
	///        `PitchRow` gets its row first.
	/// @return The row's value after the turn; none for a row the clip does not hold and cannot make, or a refused
	///         change; the error when the change ran out of memory.
	virtual std::expected<std::optional<TurnValue>, TurnError>
	change_row(project::RowAddress row, project::RowParamChange change, TurnWrite write) = 0;
	/// @brief Set @p row's play direction; a `PitchRow` gets its row first.
	virtual void set_row_direction(project::RowAddress row, project::SequenceDirection direction) = 0;
	/// @}
};

} // namespace deluge::ui::scenes::bind
