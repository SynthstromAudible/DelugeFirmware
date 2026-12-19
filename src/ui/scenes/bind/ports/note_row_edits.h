#pragma once

/// @file
/// @brief The held-audition row edits both clip scenes run: a row's length, rotation, Euclidean events and note
///        repeats, a melodic pitch's row made, the mute pad, the rows' scroll and a row's colour.

#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/error_code.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief A Euclidean turn's read: the events placed, of the row's steps.
struct EventsTurn {
	int32_t events = 0;
	int32_t steps = 0;
	bool operator==(const EventsTurn&) const = default;
};

/// @brief A row edit's read after it, for its caller to show: none when there is nothing to show, else the value; the
///        error a change ran into.
template <typename T>
using RowEditRead = std::expected<std::optional<T>, ErrorCode>;

/// @brief A scroll of the clip's rows: what the first held audition names after it, and the error a held note's ride
///        met.
struct RowScroll {
	ShownNote shown;
	std::optional<ErrorCode> error; ///< a held note that found no row to ride onto (no room): its press is let go
	bool operator==(const RowScroll&) const = default;
};

/// @brief The held-audition row edits both clip scenes run. Offsets are signed detents; a square is the clip's zoom.
///
/// Each edit is one undo step (a held turn extends its open step), and answers what its caller shows
/// (`services/row_edit_notices.h`). A row the current clip does not hold is left alone.
class NoteRowEdits {
public:
	virtual ~NoteRowEdits() = default;
	/// @brief The row's length by @p offset squares (creating a `PitchRow`'s row), the screen scrolled to its end
	///        first; a turn at @p now_ms soon after the horizontal encoder's release is taken for the rotation before
	///        it, and changes nothing.
	/// @return The row's length in steps after it.
	virtual RowEditRead<int32_t> change_length(project::RowAddress row, int32_t offset, uint32_t now_ms) = 0;
	/// @brief The row's notes rotated by @p offset squares; a `PitchRow` rotates nothing.
	/// @return The offset turned, which way it reads; none for a row the clip cannot show.
	virtual RowEditRead<int32_t> rotate(project::RowAddress row, int32_t offset) = 0;
	/// @brief Euclidean events by @p offset (0 reads the count).
	/// @return The events and the row's steps after it.
	virtual RowEditRead<EventsTurn> change_euclidean_events(project::RowAddress row, int32_t offset) = 0;
	/// @brief Note repeats by @p offset (0 reads the count), on the one note held on @p row.
	/// @return The repeat count after it.
	virtual RowEditRead<int32_t> change_note_repeat(project::RowAddress row, int32_t offset) = 0;
	/// @brief A melodic pitch's row made, as a press on an empty pitch makes it.
	/// @return Its address; none when refused; the error when it ran out of memory.
	virtual RowEditRead<project::NoteRowAddress> create_row(project::PitchRow at) = 0;
	/// @brief The row's mute pad pressed (a kit row selects its drum unless the note editor holds it).
	virtual void mute_pad(project::RowAddress row) = 0;
	/// @brief The clip's rows scrolled by @p rows, the selected row following its drum.
	/// @return What the first held audition names on the row now under its pad, and the error a held note's ride met.
	virtual RowScroll scroll_rows(project::ClipAddress clip, int32_t rows) = 0;
	/// @brief The row's own colour moved by @p offset hue steps, wrapping at 72, and its pads' colours recomputed, as
	///        SHIFT + a vertical turn moves a kit's auditioned row. Files no undo step.
	virtual void shift_colour(project::RowAddress row, int32_t offset) = 0;
};

} // namespace deluge::ui::scenes::bind
