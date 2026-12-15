#pragma once

/// @file
/// @brief The held-audition row edits both clip scenes run: a row's length, rotation, Euclidean events and note
///        repeats, a melodic pitch's row made, the mute pad, the rows' scroll and a row's colour.

#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"

#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::bind {

/// @brief The held-audition row edits both clip scenes run. Offsets are signed detents; a square is the clip's zoom.
///
/// Each edit is one undo step (a held turn extends its open step), and the host raises the popup each edit shows.
/// A row the current clip does not hold is left alone.
class NoteRowEdits {
public:
	virtual ~NoteRowEdits() = default;
	/// @brief The row's length by @p offset squares (creating a `PitchRow`'s row), the screen scrolled to its end
	///        first; a turn at @p now_ms soon after the horizontal encoder's release is taken for the rotation before
	///        it, and changes nothing.
	virtual void change_length(project::RowAddress row, int32_t offset, uint32_t now_ms) = 0;
	/// @brief The row's notes rotated by @p offset squares; a `PitchRow` shows the direction popup only.
	virtual void rotate(project::RowAddress row, int32_t offset) = 0;
	/// @brief Euclidean events by @p offset (0 shows the count).
	virtual void change_euclidean_events(project::RowAddress row, int32_t offset) = 0;
	/// @brief Note repeats by @p offset (0 shows the count), on the one note held on @p row.
	virtual void change_note_repeat(project::RowAddress row, int32_t offset) = 0;
	/// @brief A melodic pitch's row made, as a press on an empty pitch makes it. @return Its address; none when
	/// refused.
	virtual std::optional<project::NoteRowAddress> create_row(project::PitchRow at) = 0;
	/// @brief The row's mute pad pressed (a kit row selects its drum unless the note editor holds it).
	virtual void mute_pad(project::RowAddress row) = 0;
	/// @brief The clip's rows scrolled by @p rows, the selected row following its drum.
	virtual void scroll_rows(project::ClipAddress clip, int32_t rows) = 0;
	/// @brief The row's own colour moved by @p offset hue steps, wrapping at 72, and its pads' colours recomputed, as
	///        SHIFT + a vertical turn moves a kit's auditioned row. Files no undo step.
	virtual void shift_colour(project::RowAddress row, int32_t offset) = 0;
};

} // namespace deluge::ui::scenes::bind
