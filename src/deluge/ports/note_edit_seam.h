/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

/// @file
/// @brief The legacy clip views' way into the shell's one note-edit session (`shared_note_edit_session()`).
///
/// The instrument clip view, the automation view and their editor layouts hold edit pads, audition rows, select a row
/// and blink it, and keep the note editor's targets through these functions.
/// The header names no `ui/scenes/` type, so the legacy views include it as they include any legacy header: `Press`,
/// `Axis` and `Surface` mirror the session's `EditPress`, `TurnAxis` and `NoteSurface`, and `note_edit_seam.cpp` holds
/// them equal with `static_assert`s. Times are milliseconds on the shell's clock (`now_ms()`).

#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"

import std.compat;
import deluge.base.containers.fixed_vector;
import deluge.ui.shell.gesture;

namespace deluge::ports::note_edit {

/// @brief How many edit pads can be held at once: the slots a press is kept in.
inline constexpr uint8_t kSlots = 8;

/// @brief One held edit pad and what it will do.
struct Press {
	uint8_t x = 0;                             ///< the pad's column
	uint8_t y = 0;                             ///< the pad's row
	project::NoteRowAddress row{};             ///< the row the press is on
	std::optional<int16_t> accidental_pitch{}; ///< the press is on this pitch's row, hidden behind `y`
	bool blurred = false;                      ///< a square zoomed out past one note, rather than one note
	uint32_t pos = 0;                          ///< ticks: the note's start, or the square's
	uint32_t length = 0;                       ///< ticks: the note's length, or the square's
	/// ticks: a square's first note's start, which places the press among the targets; none for a press whose `pos`
	/// is its first note's (a note, or a square since moved to a note's start)
	std::optional<uint32_t> first_note{};
	uint8_t velocity = 0;
	uint8_t probability = 0;
	project::Iterance iterance{};
	project::FillMode fill = project::FillMode::OFF;
	bool delete_on_release = false; ///< a release with nothing else done deletes the note (or its tail)
	bool delete_on_scroll = false;  ///< a scroll while held deletes the note
	uint32_t pressed_ms = 0;        ///< the shell's clock at the press
	bool operator==(const Press&) const = default;
};

/// @brief An encoder whose turns a hold can block.
enum class Axis : uint8_t { HORIZONTAL, VERTICAL };

/// @brief Hold @p press. The first press of a hold stamps the hold's start and unblocks both axes; any press unblocks
///        the vertical axis. A press refused because every slot is held is still the latest press.
/// @return Its slot; none when every slot is held.
[[nodiscard]] std::optional<uint8_t> press(const Press& press);
/// @brief Let go of the press in @p slot. @return What it held; none for an empty slot.
std::optional<Press> release(uint8_t slot);
/// @brief Let go of every press.
void end_all();
/// @brief The press in @p slot; none for an empty slot.
[[nodiscard]] std::optional<Press> at(uint8_t slot);
/// @brief Replace the press in @p slot with @p press; nothing for an empty slot.
void update(uint8_t slot, const Press& press);
/// @brief How many presses are held.
[[nodiscard]] uint8_t count();
/// @brief How many presses are held on pad row @p y.
[[nodiscard]] uint8_t count_on_row(uint8_t y);
/// @brief The held press furthest left (lowest x, then lowest slot).
[[nodiscard]] std::optional<uint8_t> leftmost();
/// @brief Whether a press is held and the last one has been down long enough to count as held rather than a tap.
[[nodiscard]] bool held_long_enough();
/// @brief The hold's first press; none once its last press has gone.
[[nodiscard]] std::optional<uint32_t> first_press_ms();
/// @brief The latest press, kept after the hold ends.
[[nodiscard]] std::optional<uint32_t> last_press_ms();
/// @brief A turn or edit changed the held notes: no held press deletes on release.
void mark_turned();

/// @brief Block @p axis's turns until a press (or an audition) unblocks them.
void block_turns(Axis axis);
void unblock_turns(Axis axis);
[[nodiscard]] bool turns_blocked(Axis axis);
/// @brief The horizontal encoder's button was let go now.
void horizontal_released();
/// @brief Whether the horizontal encoder's button has been up for @p ms at @p now_ms; true when it has not been let
///        go yet.
[[nodiscard]] bool horizontal_quiet_for(uint32_t ms, uint32_t now_ms);

/// @brief How many pad rows a clip shows: the rows auditions, row velocities and the selected row are kept over.
inline constexpr uint8_t kRows = 8;

/// @brief Row @p y's audition pad held, selecting the row on @p clip. Pass @p row for a row that has an id, or
///        @p pitch for a melodic clip's pitch with no row; with neither (a row not bound to a record), the selection
///        names the clip's row with the default id, which addresses no row. The first audition of a hold unblocks both
///        axes and clears `row_edited()`.
void audition_press(uint8_t y, project::ClipId clip, std::optional<project::NoteRowId> row,
                    std::optional<int16_t> pitch);
/// @brief Row @p y's audition pad held again after the view stopped it to change its drum or pitch: as
///        `audition_press`, but the hold's turn blocks and `row_edited()` are as they were.
void audition_resume(uint8_t y, project::ClipId clip, std::optional<project::NoteRowId> row,
                     std::optional<int16_t> pitch);
/// @brief Row @p y's audition pad let go. Its velocity is the caller's to clear (`set_row_velocity`).
void audition_release(uint8_t y);
/// @brief Let go of every audition pad.
void end_auditions();
/// @brief The audition mode ended with audition pads still held: see `NoteEditSession::leave_audition_mode`.
void leave_audition_mode();
[[nodiscard]] bool row_auditioned(uint8_t y);
/// @brief The rows whose audition is held, row 0 lowest.
[[nodiscard]] std::bitset<kRows> auditioned_rows();
[[nodiscard]] uint8_t auditioned_count();
/// @brief The selected row's pad row; none before a row is selected.
[[nodiscard]] std::optional<uint8_t> selected_y();
/// @brief The selected row: its row, or a melodic pitch with no row yet; none before a row is selected.
[[nodiscard]] std::optional<project::RowAddress> selected_row();
/// @brief Select a row without an audition; the arguments are `audition_press`'s.
void select_row(uint8_t y, project::ClipId clip, std::optional<project::NoteRowId> row, std::optional<int16_t> pitch);
/// @brief The velocity row @p y's audition sounds at; none while it is silent.
[[nodiscard]] std::optional<uint8_t> row_velocity(uint8_t y);
void set_row_velocity(uint8_t y, std::optional<uint8_t> velocity);
/// @brief Whether the held auditions are silent (a shortcut or a sequenced row holds the pad without sounding it).
[[nodiscard]] bool silent();
void set_silent(bool silent);
/// @brief Whether a row setting was edited since the auditions began (the sound editor's pad shortcuts then yield).
[[nodiscard]] bool row_edited();
void mark_row_edited();

/// @brief The selected row's blink, on the note-row editors' timer: `start_blink` and `toggle_flash` each beat,
///        `stop_blink` to end it with the flash off.
void start_blink();
void stop_blink();
void toggle_flash();
[[nodiscard]] bool blinking();
[[nodiscard]] bool flash_on();

/// @brief Keep @p press as a note-editor target once it is let go: one on the same row, place and kind replaces it,
///        and with every slot kept and none matching it is not kept.
/// @return Whether @p press is kept.
bool remember(const Press& press);
void forget_remembered();
[[nodiscard]] uint8_t remembered_count();
/// @brief The target kept at @p i; none past `remembered_count()`.
[[nodiscard]] std::optional<Press> remembered(uint8_t i);
/// @brief The notes a note edit acts on: the held presses', in slot order, or the kept targets' with none held.
[[nodiscard]] base::containers::FixedVector<project::NoteSpan, kSlots> note_targets();

/// @brief The notes @p press reaches: its note, or a blurred square's notes.
[[nodiscard]] project::NoteSpan span_of(const Press& press);
/// @brief Whether a note starting at tick @p pos is one @p span reaches: in a square's ticks, or at a note's own.
[[nodiscard]] bool in_span(int32_t pos, const project::NoteSpan& span);
/// @brief The mean of @p count velocities summing to @p sum, truncated, divided on the FPU (the A9 has no integer
///        divide); 0 for no velocities.
[[nodiscard]] uint8_t mean_velocity(uint32_t sum, uint32_t count);

/// @brief Which surface takes note edits now. A root surface (`CLIP_GRID`, `AUTOMATION_NOTES`, `AUTOMATION_PARAMS`) is
///        taken by the clip view that is the root; a menu surface (`MENU_NOTE`, `MENU_NOTE_ROW`) lies over it while the
///        menu's note or note-row editor is open. `AUTOMATION_PARAMS` covers the automation overview too.
enum class Surface : uint8_t { CLIP_GRID, AUTOMATION_NOTES, AUTOMATION_PARAMS, MENU_NOTE, MENU_NOTE_ROW };

/// @brief @p surface takes note edits: a root surface replaces the root's, a menu surface lies over it.
void take(Surface surface);
/// @brief @p surface gives them up, if it holds them: a menu surface lifts, a root surface leaves no root.
void give_up(Surface surface);
/// @brief The menu surface if one lies over the root, else the root's; none with no clip view as root.
[[nodiscard]] std::optional<Surface> owner();
/// @brief Whether the menu's note editor owns note edits (`MENU_NOTE`): `SoundEditor::inNoteEditor()`. The menu lays
///        its surface over the root while it is stacked at the note editor's root, a scene over it or not, and lifts
///        it as it leaves.
[[nodiscard]] inline bool note_editor_open() {
	return owner() == Surface::MENU_NOTE;
}
/// @brief Whether the menu's note-row editor owns note edits (`MENU_NOTE_ROW`): `SoundEditor::inNoteRowEditor()`.
[[nodiscard]] inline bool note_row_editor_open() {
	return owner() == Surface::MENU_NOTE_ROW;
}
[[nodiscard]] std::optional<Surface> root_surface();
/// @brief The root surface when row @p y's held audition began, which its release goes to; none when no audition is
///        held on that row.
[[nodiscard]] std::optional<Surface> audition_owner(uint8_t y);

/// @return What the note session is in the middle of: a row's audition, a held note.
[[nodiscard]] deluge::ui::shell::Gestures gestures();

/// @brief The shell's clock, in milliseconds (`deluge::app::ui_host().now_ms()`).
[[nodiscard]] uint32_t now_ms();

} // namespace deluge::ports::note_edit
