#pragma once

/// @file
/// @brief What the shell host's note, row and clip edits still ask of the instrument clip view's code: its colours and
///        redraws, the drum selection, the clip screen's rows and timeline, and the note editor's press squares.
///
/// Each is a free function forwarding to the instrument clip view's member of the same job, with that member's
/// parameters, so the edits name no view. They are shims: the instrument clip scene re-bodies them on its ports.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_clock.h"
#include "project/note_params.h"

#include <cstdint>
#include <optional>

class Drum;
class NoteRow;
class Kit;

/// @brief How long after the last press a release still counts as a tap: `kShortPressTime` on the shell's clock.
inline constexpr uint32_t kEditPadTapMs = kShortPressTime / deluge::gui::ui::SampleClockMs::kSamplesPerMs;

namespace deluge::gui::views {

/// @name Drawing
/// @{
/// @brief @p drum's name on the display (none: the new-row choice's).
void clip_draw_drum_name(Drum* drum);
/// @brief The clip screen's pad rows in @p main_rows and sidebar rows in @p side_rows redrawn, a bit each.
void clip_needs_rendering(uint32_t main_rows = 0xFFFFFFFF, uint32_t side_rows = 0xFFFFFFFF);
/// @}

/// @name The rows and the timeline
/// @{
/// @brief Every held audition's sound brought in line with whether it should sound now.
void clip_reassess_all_audition_status();
/// @brief @p drum selected on the current kit.
void clip_set_selected_drum(Drum* drum, bool should_redraw_stuff = true, Kit* selected_kit = nullptr,
                            bool should_send_midi_feedback = true);
/// @return The pad row the current clip draws @p row on (the selected row where the selection shows it); none for a
///         row the current clip does not hold.
[[nodiscard]] std::optional<int32_t> clip_row_display_y(const deluge::project::RowAddress& row);
/// @brief The selection named again from what its pad row shows now: a pitch's row once it is made.
void clip_reselect_display_row();
/// @brief Pad row @p y selected, without an audition.
void clip_select_display_row(uint8_t y);
/// @brief Pad row @p y's held audition taken up again on the row it shows now, and sounded.
void clip_resume_audition(uint8_t y);
/// @brief Every audition but the selected row's ended, as legacy's `cutAuditionedNotesToOne`.
void clip_cut_auditions_to_one();
/// @brief Every audition ended, as legacy's `cancelAllAuditioning`.
void clip_cancel_auditions();
/// @brief Pad row @p y's audition held in the note-edit session on the row it shows, its drum held in the model.
void clip_hold_audition(uint8_t y);
/// @brief Pad row @p y's note code, or a kit's selected drum's name, on the display.
void clip_draw_note_code(uint8_t y);
/// @brief The note-row menus that show the auditioned row's play direction read it again for another row.
void clip_refresh_note_row_menu();
/// @brief The last audition let go: the auditioning mode left and the popup removed, unless the automation view holds
///        notes.
void clip_auditions_ended();
/// @brief The row with no drum pad row @p y of the current kit clip shows, or a new row at that end of the rows.
/// @param index The row's index, set.
/// @return The row; null when none could be made.
NoteRow* clip_empty_kit_row(int32_t y, int32_t& index);
/// @brief The drum creator's new sound drum on @p row of the current clip, the browser, or with @p record the recorder,
///        opened on it.
void clip_enter_drum_creator(NoteRow& row, bool record);
/// @brief The clip screen's rows scrolled by @p rows as the vertical encoder scrolls them, the held auditions and a
///        kit's selected drum following.
ActionResult clip_scroll_rows(int32_t rows);
/// @return Where square @p square of the clip screen starts, in ticks, at its zoom and scroll.
[[nodiscard]] int32_t clip_pos_from_square(int32_t square);
/// @brief The clip screen scrolled right, animated as the encoder's own scrolls, to show the end of @p length ticks,
///        unless it already shows it or lies past it. @return Whether it scrolls.
bool clip_scroll_right_to_end(int32_t length);
/// @brief The clip screen scrolled a screen left, animated, when it starts at or past @p length ticks.
/// @return Whether it scrolls.
bool clip_scroll_left_if_past_end(int32_t length);
/// @brief The clip screen zoomed out to show the whole clip, or only in (@p in_only) when it shows more.
/// @return Whether it zoomed.
bool clip_zoom_to_max(bool in_only = false);
/// @brief The clip screen's zoom level on the display.
void clip_display_zoom_level();
/// @brief SELECT with notes held: the note editor on the left-most held note, or legacy's "Select Note".
/// @return Whether the editor opened.
bool clip_enter_note_editor();
/// @brief SELECT with one row auditioned: the note-row editor on it, or legacy's refusal popup.
/// @return Whether the editor opened.
bool clip_enter_note_row_editor();
/// @return Whether the automation view is the current UI and takes the note edits (its note editor or its params).
[[nodiscard]] bool clip_automation_current();
/// @return Whether the automation view's note editor is the root, whatever lies over it.
[[nodiscard]] bool clip_automation_notes_root();
/// @brief @p row's colour offset moved by @p offset, wrapping within the 72 colours, its pad row's colour recalculated.
/// @return The row's pad row; none when the row has no NoteRow.
std::optional<int32_t> clip_shift_row_colour(project::RowAddress row, int32_t offset);
/// @}

/// @name The note editor's press squares: the note placement stays the instrument clip's code
/// @{
/// @return The mean velocity of the square under the press in @p slot, as the clip screen last read it; none when it
///         has not read one.
[[nodiscard]] std::optional<uint8_t> clip_press_square_velocity(uint8_t slot);
/// @brief The square under the press in @p slot shows @p velocity: a turn on the press changed its notes to it.
void clip_set_press_square_velocity(uint8_t slot, uint8_t velocity);
/// @}

} // namespace deluge::gui::views
