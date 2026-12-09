#pragma once

/// @file
/// @brief Note placement, which the instrument clip grid and the automation view's note editor both run (the note
///        editor adds a note with a velocity).

#include "base/fixed_vector.h"
#include "project/clip_address.h"
#include "project/iterance.h"
#include "project/note_params.h"
#include "project/note_probability.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::ui::scenes::bind {

/// @brief The most notes a move answers: as many as edit pads can be held together (`services::kMaxEditPresses`).
inline constexpr size_t kMaxMovedNotes = 8;
/// @brief Where held notes ended up after a move, in the order they were given.
using MovedNotes = base::FixedVector<project::NoteSpan, kMaxMovedNotes>;

/// @brief A note placed by a press: where, and the params it starts with (the given velocity or the instrument's
///        default, the row's probability, iterance and fill).
struct PlacedNote {
	project::NoteSpan note{};
	uint8_t velocity = 0;
	uint8_t probability = 0;
	project::Iterance iterance{};
	project::FillMode fill = project::FillMode::OFF;
	bool operator==(const PlacedNote&) const = default;
};

/// @brief The clip grid's note placement: what a press, a second press, a release and the held-note encoders do to
///        notes. Each write is one undo step; a held turn extends its open step.
class NoteWrites {
public:
	virtual ~NoteWrites() = default;
	/// @brief A note placed at @p pos on @p row (a `PitchRow`'s row made first; undoing the place removes the note and
	///        keeps the row), @p length long, at @p velocity (none: the instrument's default). A given velocity becomes
	///        the instrument's default, as the note editor's add sets it. A refused place changes nothing, a pitch's
	///        row included.
	/// @return The note placed; none when the placement is refused (an overlap, a full row, no room).
	virtual std::optional<PlacedNote> place(project::RowAddress row, uint32_t pos, uint32_t length,
	                                        std::optional<uint8_t> velocity = std::nullopt) = 0;
	/// @brief @p notes removed (a note, or a blurred square's notes), on every screen when the clip wrap-edits: the
	/// span
	///        is cleared whenever its row exists, a tail reaching into it cut there, and its NOTE_EDIT step recorded
	///        even when no note starts in it, as a release clears its square.
	/// @return Whether a note was there to remove.
	virtual bool remove(project::NoteSpan notes) = 0;
	/// @brief The held notes' lengths: a tail to @p end ticks, or each lengthened by @p squares at the clip's zoom.
	/// @return Whether a note's length changed.
	virtual bool set_tail(project::NoteSpan note, uint32_t end) = 0;
	virtual bool change_lengths(std::span<const project::NoteSpan> notes, int32_t squares) = 0;
	/// @brief The held notes nudged by @p offset ticks (horizontal pressed), a tick a turn: @p offset is clamped to
	///        ±1, as the automation the nudge drags moves a tick at a time. A held pad on a nudged note moves with it.
	/// @return Whether a note moved.
	virtual bool nudge(std::span<const project::NoteSpan> notes, int32_t offset) = 0;
	/// @brief The held notes moved @p offset semitones (vertical pressed), or riding a scroll by @p offset display
	///        rows.
	/// @pre @p notes are the held notes: every held pad's note, each once, in any order. The move carries the pads.
	/// @return Their new places, in the order given; none when any cannot move (nothing moves), and none, changing
	///         nothing, when @p notes are not the held notes.
	virtual std::optional<MovedNotes> move_by_semitone(std::span<const project::NoteSpan> notes, int8_t offset) = 0;
	virtual std::optional<MovedNotes> ride_scroll(std::span<const project::NoteSpan> notes, project::ClipAddress clip,
	                                              int32_t rows) = 0;
};

} // namespace deluge::ui::scenes::bind
