#pragma once

/// @file
/// @brief The host's NoteRowEdits: each held-audition row edit resolved from the row's address and written through its
///        Edit. Both clip views' encoder arms call these, so each edit has this one body.
///
/// The clip screen's row scroll and its timeline animations stay the clip root's (`instrument_clip_root.h`): a length
/// turn keeps the clip's end on screen as the encoder's other scrolls do, and the rows scroll with the held auditions
/// following.

#include "project/note_address.h"
#include "project/note_params.h"
#include <cstdint>
#include <optional>

namespace deluge::bridge {
struct RowTarget;
} // namespace deluge::bridge

namespace deluge::project {
enum class NoteRowId : uint32_t;
struct ClipAddress;
} // namespace deluge::project

namespace deluge::ui::scenes::bind {
class NoteRowEdits;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The held-audition row edits (`shell_host/note_row_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::NoteRowEdits& note_row_edits();

/// @brief @p row's colour offset moved by @p offset, wrapping within the 72 colours, as `main` moves it (no undo step);
///        `Dirty::RowColours` raised (`shell_host/note_row_edits.cpp`).
/// @return The pad row the moved row shows on, which may lie off screen; none for a row the current clip does not
///         hold, which is left alone.
std::optional<int32_t> shift_row_colour(project::RowAddress row, int32_t offset);

/// @name The automation view's held-audition row edits, through `note_row_edits()`
/// @{

void change_note_row_length(project::RowAddress row, int32_t offset);

void rotate_note_row(project::RowAddress row, int32_t offset);

void change_euclidean_events(project::RowAddress row, int32_t offset);

void change_note_repeat(project::RowAddress row, int32_t offset);

/// @return The row made at @p at, or the one there; none when refused.
std::optional<project::NoteRowAddress> create_note_row(project::PitchRow at);

/// @brief The row @p row names on the current clip, a melodic pitch's made first when @p create asks (as a press on
///        the pitch makes it).
/// @return The row; none for another clip's row, a row that is gone, a kit's pitch, a pitch with no row and no
///         @p create, or a row refused.
[[nodiscard]] std::optional<deluge::bridge::RowTarget> row_for_edit(const project::RowAddress& row, bool create);

/// @brief The selection after a row was made at @p at: a selection that named the pitch names @p made; otherwise the
///        selected pad row is resolved again, as its pitch may now have its row.
void follow_made_row(project::PitchRow at, project::NoteRowId made);

void press_row_mute_pad(project::RowAddress row);

void scroll_note_rows(project::ClipAddress clip, int32_t rows);

/// @}

/// @return Ticks from square @p square's start to the next square's, held within @p effective_length, at the clip
///         screen's zoom and scroll.
[[nodiscard]] int32_t square_width(int32_t square, int32_t effective_length);

} // namespace deluge::gui::shell_host
