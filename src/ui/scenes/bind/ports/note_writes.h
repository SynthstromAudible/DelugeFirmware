#pragma once

/// @file
/// @brief Note placement, which the instrument clip grid and the automation view's note editor both run (the note
///        editor adds a note with a velocity).

#include "project/clip_address.h"
#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/error_code.h"

import std.compat;
import deluge.base.containers.fixed_vector;

namespace deluge::ui::scenes::bind {

/// @brief The most notes a move answers: as many as edit pads can be held together (`services::kMaxEditPresses`).
inline constexpr size_t kMaxMovedNotes = 8;
/// @brief Where held notes ended up after a move, in the order they were given.
using MovedNotes = base::containers::FixedVector<project::NoteSpan, kMaxMovedNotes>;

/// @brief A semitone move of the held notes that ran: where they went, the note it names, and the error a press met.
struct SemitoneMove {
	std::optional<MovedNotes> moved; ///< their new places; none when nothing moved
	std::optional<NoteShown> shown; ///< the last held note's new pitch; none on a chord keyboard, which names its chord
	std::optional<ErrorCode> error; ///< a press whose note found no row (no room): the press is let go
	bool operator==(const SemitoneMove&) const = default;
};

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

/// @brief What an edit pad's press found on its square, or made there.
enum class SquarePress : uint8_t {
	Placed,   ///< a note placed on the empty square (a tail reaching in cut there, on a row with no tails)
	Head,     ///< one note starts in the square
	Blurred,  ///< several notes start in the square
	Tail,     ///< a note's tail reaches into the square
	Extended, ///< the note before the empty square lengthened through it (X held, on a row with tails)
};

/// @brief An edit pad's press on a square of the clip grid: what it found or made, and the notes it holds.
struct SquareHold {
	SquarePress kind = SquarePress::Placed;
	uint32_t start = 0;       ///< ticks: the square's start (0 where a time-synced sample's note set the row's length)
	uint32_t width = 0;       ///< ticks: the square's width, within the row's loop
	uint32_t first = 0;       ///< ticks: the first note's start
	uint32_t last = 0;        ///< ticks: the last note's start
	uint32_t last_length = 0; ///< ticks: the last note's length
	uint8_t velocity = 0;     ///< the first note's
	uint8_t probability = 0;  ///< the first note's
	project::Iterance iterance{};
	project::FillMode fill = project::FillMode::OFF;
	bool operator==(const SquareHold&) const = default;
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
	/// @return The note placed; none when the placement is refused (an overlap, a full row); the error when it ran out
	///         of memory.
	virtual std::expected<std::optional<PlacedNote>, ErrorCode>
	place(project::RowAddress row, uint32_t pos, uint32_t length, std::optional<uint8_t> velocity = std::nullopt) = 0;
	/// @brief @p notes removed (a note, or a blurred square's notes), on every screen when the clip wrap-edits: the
	///        span is cleared whenever its row exists, a tail reaching into it cut there, and its NOTE_EDIT step
	///        recorded even when no note starts in it, as a release clears its square.
	/// @return Whether a note was there to remove.
	virtual bool remove(project::NoteSpan notes) = 0;
	/// @brief The held notes' lengths: a tail to @p end ticks, or each lengthened by @p squares at the clip's zoom.
	/// @return Whether a note's length changed.
	virtual bool set_tail(project::NoteSpan note, uint32_t end) = 0;
	virtual bool change_lengths(std::span<const project::NoteSpan> notes, int32_t squares) = 0;
	/// @brief The held notes nudged by @p offset ticks (horizontal pressed), a tick a turn: @p offset is clamped to
	///        ±1, as the automation the nudge drags moves a tick at a time. A held pad on a nudged note moves with it.
	/// @return Whether a note moved; the error that stopped the nudge.
	virtual std::expected<bool, ErrorCode> nudge(std::span<const project::NoteSpan> notes, int32_t offset) = 0;
	/// @brief The held notes moved @p offset semitones (vertical pressed), or riding a scroll by @p offset display
	///        rows.
	/// @pre @p notes are the held notes: every held pad's note, each once, in any order. The move carries the pads.
	/// @return The move, its notes' new places in the order given; none when any cannot move (nothing moves), and
	///         none, changing nothing, when @p notes are not the held notes. A ride's places; none when nothing moved.
	virtual std::optional<SemitoneMove> move_by_semitone(std::span<const project::NoteSpan> notes, int8_t offset) = 0;
	virtual std::optional<MovedNotes> ride_scroll(std::span<const project::NoteSpan> notes, project::ClipAddress clip,
	                                              int32_t rows) = 0;
	/// @brief An edit pad pressed on the square [@p start, @p end) of @p row, in the press session's NOTE_EDIT step,
	///        which every press opens or joins: an empty square takes a note the square's width (a time-synced
	///        sample's note: its length, an empty row first made that long), or with @p extend_previous on a row with
	///        tails the note before it is lengthened through it.
	/// @return What the square holds; none when the square is past the row's loop; the error when the place found no
	///         room.
	virtual std::expected<std::optional<SquareHold>, ErrorCode>
	press_square(project::NoteRowAddress row, uint32_t start, uint32_t end, bool extend_previous) = 0;
	/// @brief A second pad pressed on the square [@p square_start, @p square_end) to the right of a held press on
	///        @p row, in the hold's step: the held note (at @p pos, @p length long; a @p blurred press's, the last note
	///        starting before the square's end) taken up to the square's start, or through it when it did not reach
	///        it, stopping at the row's next note.
	/// @return The held note's length after; none for a blurred press with no note before the square's end.
	virtual std::optional<uint32_t> press_tail(project::NoteRowAddress row, bool blurred, uint32_t pos, uint32_t length,
	                                           uint32_t square_start, uint32_t square_end) = 0;
	/// @brief Every held press's note nudged by @p offset ticks (clamped to ±1) in the hold's NOTE_NUDGE step, the
	///        presses carried with their notes, the knobs moved to a single press's note; 0 moves nothing.
	/// @return Whether a note moved; the error that stopped the nudge.
	virtual std::expected<bool, ErrorCode> nudge_held(int32_t offset) = 0;
};

} // namespace deluge::ui::scenes::bind
