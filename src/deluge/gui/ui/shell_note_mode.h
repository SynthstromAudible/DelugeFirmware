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
/// @brief The note editor's and note-row editor's routing through the guest: what `SoundEditor`
///        does with a button, an encoder turn and its own exit while `inNoteEditor()` or
///        `inNoteRowEditor()` holds, ported onto `ShellHostUI`.
///
/// `SoundEditor` asks "am I in a note mode?" at five sites of its own: the button chain (`SoundEditor::buttonAction` in
/// `origin/main:src/deluge/gui/ui/sound_editor.cpp`), the exit (`SoundEditor::exitCompletely`), the horizontal encoder
/// (`SoundEditor::horizontalEncoderAction`), the pad switch (`SoundEditor::padAction`) and the vertical encoder
/// (`SoundEditor::verticalEncoderAction`). The pad switch's port is `gui/ui/shell_pad_forward.cpp`'s; the other four
/// are the functions below, one per `ShellHostUI` hook. Each answers `std::nullopt` for "not the note mode's" -- the
/// hook then feeds the shell exactly as it did before this file existed -- or the legacy handler's own `ActionResult`,
/// which the hook returns.
///
/// @par Why this is its own translation unit, and why it is in `gui/ui/`
///
/// `shell_pad_forward.h`'s two reasons. **In `gui/ui/`** because the half that forwards gets to name
/// the instrument clip root (`gui/views/instrument_clip_root.h`), which `src/ui/scenes` may not. **Its own translation
/// unit** because `exitNoteModeBeforeClose` reads `deluge::ui::scenes::menu_scene()` -- the `deluge_ui_scenes` closure
/// the host spec suite never builds (`tests/trees/host/CMakeLists.txt`) -- so `shell_host_ui.cpp` names only the four
/// functions, and `tests/unit/deluge/gui/support/fake_legacy_ui.cpp` fakes them. This header names no `ui/scenes/` or
/// `ui/shell/` type, so it is not a `LEGACY_PORT_SEAMS` entry; its `.cpp` is.

#include "definitions_cxx.hpp" // ActionResult
#include "hid/button.h"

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

/// @brief `SoundEditor::buttonAction`'s two note arms (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
/// @return `std::nullopt` for a button that is not the note mode's, else the handler's own result.
std::optional<ActionResult> forwardNoteButton(deluge::hid::Button b, bool on);

/// @brief `SoundEditor::horizontalEncoderAction`'s two note arms (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
/// @return `std::nullopt` outside the note modes, else the handler's own result.
std::optional<ActionResult> forwardNoteHorizontalEncoder(int32_t offset);

/// @brief `SoundEditor::verticalEncoderAction`'s two note arms (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
/// @return `std::nullopt` outside the note modes, else the handler's own result.
std::optional<ActionResult> forwardNoteVerticalEncoder(int32_t offset);

/// @brief `SoundEditor::exitCompletely`'s two note arms (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), for
/// `closeGuest`.
///
/// Keyed on `menu_context().root` alone, **not** on `activeNoteMode()`, and that is forced: both of
/// the guest's close paths reach `closeGuest` after the menu has already left the stack --
/// `exitUI` removes the input top first (`gui/ui/shell_host_ui.cpp`), and `timerCallback` closes once
/// nothing stacked takes input.
/// The key holds only while nothing else re-opens the menu mid-session. The `.cpp` names every writer
/// of the menu's context -- `openMenu`, `GlobalControls::handle_settings_menu` (Shift+Select)
/// and a song swap -- and the `Scene::is_root` gate that keeps the second out of a guest session
/// today, which a future `is_root()` override on a scene the guest hosts would break.
void exitNoteModeBeforeClose();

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

/// @brief Every call the note mode makes into the instrument clip root, as replaceable pointers; each names the
///        `main` handler it stands for.
///
/// `shell_pad_forward.h`'s `setPadForwardPerform`, for the same reason: the decisions around these calls are what a
/// spec pins through them. The handlers themselves need no stand-in: each of their navigation-record calls is one of
/// the `noteMode*` functions above, and `tests/integration/ui/scenes/note_mode_reads_spec.cpp` drives them for real.
struct NoteModeLegacyCalls {
	/// `instrumentClipNoteEditorButton` (`main`'s `InstrumentClipView::handleNoteEditorButtonAction`).
	ActionResult (*noteEditorButton)(deluge::hid::Button b, bool on);
	/// `instrumentClipNoteRowEditorButton` (`main`'s `InstrumentClipView::handleNoteRowEditorButtonAction`).
	ActionResult (*noteRowEditorButton)(deluge::hid::Button b, bool on);
	/// `instrumentClipNoteEditorHorizontal` (`main`'s `InstrumentClipView::handleNoteEditorHorizontalEncoderAction`).
	ActionResult (*noteEditorHorizontal)(int32_t offset);
	/// `instrumentClipNoteRowEditorHorizontal` (`main`'s
	/// `InstrumentClipView::handleNoteRowEditorHorizontalEncoderAction`).
	ActionResult (*noteRowEditorHorizontal)(int32_t offset);
	/// `instrumentClipNoteEditorVertical` (`main`'s `InstrumentClipView::handleNoteEditorVerticalEncoderAction`).
	ActionResult (*noteEditorVertical)(int32_t offset);
	/// `instrumentClipNoteRowEditorVertical` (`main`'s `InstrumentClipView::handleNoteRowEditorVerticalEncoderAction`).
	ActionResult (*noteRowEditorVertical)(int32_t offset);
	/// `instrumentClipNoteEditorPad` (`main`'s `InstrumentClipView::handleNoteEditorEditPadAction`), for
	/// `shell_pad_forward.cpp`.
	void (*noteEditorEditPad)(int32_t x, int32_t y, int32_t on);
	/// `instrumentClipNoteRowEditorPad` (`main`'s `InstrumentClipView::handleNoteRowEditorPadAction`), for
	/// `shell_pad_forward.cpp`.
	bool (*noteRowEditorPad)(int32_t x, int32_t y, int32_t on);
	/// `instrumentClipExitNoteEditor` (`main`'s `InstrumentClipView::exitNoteEditor`).
	void (*exitNoteEditor)();
	/// `instrumentClipExitNoteRowEditor` (`main`'s `InstrumentClipView::exitNoteRowEditor`).
	void (*exitNoteRowEditor)();
};

/// @brief The calls in force: the real ones unless `setNoteModeLegacyCalls` replaced them.
const NoteModeLegacyCalls& noteModeLegacyCalls();

/// @brief Replace every legacy call the note mode makes; `nullptr` restores the real ones.
/// @param calls Borrowed, not copied: it must outlive its installation.
void setNoteModeLegacyCalls(const NoteModeLegacyCalls* calls);

} // namespace deluge::gui::ui
