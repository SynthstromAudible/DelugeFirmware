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
/// @brief The note editor's and note-row editor's legacy half under the guest: whether a note mode is on, and the
///        menu calls its handlers make. The buttons and scroll turns the note editors leave the clip are the
///        menu scene's to hand on (`MenuScene::hand_on`); the pads are `gui/ui/shell_pad_forward.cpp`'s.
///
/// @par Why this is its own translation unit, and why it is in `gui/ui/`
///
/// **In `gui/ui/`** because its handlers' menu calls talk to the guest's menu in legacy's terms. **Its own translation
/// unit** because it reads `deluge::ui::scenes::menu_scene()` -- the `deluge_ui_scenes` closure the host spec suite
/// never builds (`tests/trees/host/CMakeLists.txt`). This header names no `ui/scenes/` or `ui/shell/` type, so it is
/// not a `LEGACY_PORT_SEAMS` entry; its `.cpp` is.

import std.compat;

namespace deluge::gui::ui {

/// @brief Which of `SoundEditor`'s two note modes the guest is hosting, if either.
enum class NoteModeKind : uint8_t {
	/// Neither: every hook below answers "not mine".
	None,
	/// `SoundEditor::inNoteEditor()` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
	NoteEditor,
	/// `SoundEditor::inNoteRowEditor()` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
	NoteRowEditor,
};

/// @brief The port of `inNoteEditor()` / `inNoteRowEditor()` for input: the note-edit owner's menu surface
///        (`noteEditorOpen()`, `noteRowEditorOpen()`), which the menu lays while it is on the guest's scene stack at
///        a note root.
///
/// On the stack, not frontmost: main reads its navigation record's first entry, not the current
/// UI, so a popup or an input-taking scene over the menu leaves the mode on. Off the stack it is
/// `None`, whatever `menu_context().root` still says.
NoteModeKind activeNoteMode();

/// @return Whether the menu's note editor owns note edits (`MENU_NOTE`): the menu lays its surface over the root while
///         it is stacked at that root, and lifts it as it leaves.
bool noteEditorOpen();
/// @return Whether the menu's note-row editor owns note edits (`MENU_NOTE_ROW`).
bool noteRowEditorOpen();

/// @name The note-mode handlers' own menu calls, ported
///
/// Several of main's `InstrumentClipView` functions the note mode forwards into talk to `soundEditor`'s
/// navigation record directly. Under the guest that record is never
/// written, so each such statement is a gated pair at its call site -- `activeNoteMode() !=
/// NoteModeKind::None` takes the port, the `else` keeps main's statement -- and these are the ports.
/// The `.cpp` names the menu, which is why they are here rather than in `gui/views/`.
/// @{

/// @brief The three main menu items a note-mode handler compares
///        `soundEditor.getCurrentMenuItem()` against, named without naming `src/ui/scenes`.
enum class NoteModeMenuItem : uint8_t {
	/// `noteEditorRootMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`) -- `nodes::note_editor_root`.
	NoteEditorRoot,
	/// `noteRowEditorRootMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`) -- `nodes::note_row_editor_root`.
	NoteRowEditorRoot,
	/// `sequenceDirectionMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`) -- `nodes::sequence_direction`.
	SequenceDirection,
};

/// @brief `soundEditor.getCurrentMenuItem() == &item`, asked of the menu's focused node.
bool noteModeCurrentMenuItemIs(NoteModeMenuItem item);

/// @brief `soundEditor.getCurrentMenuItem()->readValueAgain()`, ported.
void noteModeReadValueAgain();

/// @brief The velocity turn's (`deluge/ports/note_edits.cpp`) "is the velocity menu displayed" asked of the menu:
///        frontmost on the note's velocity item, or on the note editor's root drawn as a horizontal page, whose
///        velocity column reads live.
bool noteModeVelocityShown();

/// @brief `potentiallyRefreshNoteRowMenu`'s test (`origin/main:src/deluge/gui/views/instrument_clip_view.cpp`), asked
/// of the menu
///        outside the note modes: `getCurrentUI() == &soundEditor && soundEditor.selectedNoteRow` with Play
///        Direction the current item.
bool portedMenuOnAuditionedRowDirection();

/// @brief `soundEditor.goUpOneLevel()` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), ported.
void noteModeGoUpOneLevel();

/// @brief `soundEditor.toggleNoteEditorParamMenu(on)` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), ported.
void noteModeToggleNoteEditorParamMenu(int32_t on);

/// @}

} // namespace deluge::gui::ui
