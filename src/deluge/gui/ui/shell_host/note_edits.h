#pragma once

/// @file
/// @brief The host's NoteEdits: reads by address from the song's rows and notes, and the note and row value gestures
///        whole. Every caller of a note's or a row's value change (the clip views' held-note and held-audition
///        encoders, the fill button, the menu's note and note-row editors through the port) comes here, so each turn
///        has this one body: the first-turn gate, the value from the model's turn queries, the Edit, the readout, and
///        the held presses following their notes.
///
/// The squares under the held presses, as the clip screen last read them, are kept here (`read_press_squares`); the
/// pads redrawn after a turn are the clip root's (`redraw_clip_grid`).

#include "base/notify/notice_queue.h"
#include "gui/ui/shell_host/velocity_edits.h"
#include "model/edits/note_params.h"
#include "project/note_params.h"
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

class NoteRow;

namespace deluge::project {
struct NoteRowAddress;
} // namespace deluge::project

namespace deluge::ui::scenes::bind {
class NoteEdits;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief A note's and a row's own params (`shell_host/note_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::NoteEdits& note_edits();

/// @brief Change @p change's param on the notes @p notes reach: the automation view's held-note turns and the fill
///        button, through `note_edits()`.
void change_notes(std::span<const project::NoteSpan> notes, project::NoteParamChange change);

/// @brief Change @p change's param on @p row: both clip views' held-audition turns and the fill button. Unlike the
///        menu's write through `note_edits()`, it repaints nothing.
void change_row(project::RowAddress row, project::RowParamChange change);

/// @return @p shown once the turn has also seen a note of @p velocity: that velocity when it had seen none, the same
///         when equal, else mixed.
[[nodiscard]] ShownVelocity shown_velocity(ShownVelocity shown, uint8_t velocity);

/// @brief The clip view's note popup: a held note's or audition's name, or a note turn's readout, the popup a later
///        detent and the auditions' end ask about. @p token is the one just raised; 0 leaves the last one standing.
void own_note_popup(deluge::base::notify::PopupToken token);

/// @brief Whether the clip view's note popup is still up: nothing else took the slot since it was raised.
[[nodiscard]] bool note_popup_up();

/// @brief The `PopupType` value of the clip view's note popup while it is up, else nothing.
[[nodiscard]] std::optional<uint8_t> note_popup_type();

/// @brief A velocity turn's readout: the value @p shown, or for mixed velocities which way @p change moved them;
///        nothing when it saw no note, and no value under the automation view, whose velocity editor draws it.
void show_velocity(ShownVelocity shown, int32_t change);

/// @brief Set notes of @p row to velocities outright (the automation view's velocity pads and ramps), as one undo step
///        that a held turn's other note edits on the row join.
/// @return Whether they were set.
bool set_note_velocities(project::NoteRowAddress row, std::vector<deluge::edits::SetNoteVelocities::Entry>&& entries);

/// @brief The param a Select turn over held notes or a held audition edits, as both clip views take it: the one whose
///        popup is up, else probability for a turn down and iterance for a turn up; none for no turn with neither up.
[[nodiscard]] std::optional<project::NoteParam> probability_or_iterance_turn(int32_t offset);

/// @brief `probability_or_iterance_turn` for a held audition: the row's probability or iterance.
[[nodiscard]] std::optional<project::RowParam> probability_or_iterance_row_turn(int32_t offset);

/// @name The squares under the held edit pads, as the clip screen last read them (`shell_host/note_edits.cpp`)
/// @{

/// @brief The square under a held press.
struct PressSquare {
	std::optional<uint8_t> velocity{}; ///< its notes' mean velocity; none for a square not read or with no notes
	bool has_note = false;             ///< a note starts in it
	bool operator==(const PressSquare&) const = default;
};

/// @brief Each press on pad row @p y reads the square it holds on @p row, @p length ticks long.
void read_press_squares(::NoteRow& row, int32_t length, uint8_t y);

/// @return The square the press in @p slot holds, as last read.
[[nodiscard]] PressSquare press_square(uint8_t slot);

/// @brief The press in @p slot begins or ends: its square is unread.
void forget_press_square(uint8_t slot);

/// @brief The edit press in @p slot let go, its square and its note's kept expression forgotten.
void end_edit_press(uint8_t slot);

/// @brief Every empty slot's square and kept expression forgotten: the presses a scene let go of itself.
void forget_ended_presses();

/// @brief Once no edit press is held: the notes-pressed mode left, the knobs back on the clip, the NOTE_EDIT step
///        closed.
void close_edit_presses_if_none();

/// @}

} // namespace deluge::gui::shell_host
