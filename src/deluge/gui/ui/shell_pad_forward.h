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
/// @brief What a grid pad the menu claims no part of still asks of the legacy root views: the shortcut gate
///        `SoundEditor::potentialShortcutPadAction` keeps (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), the
///        root's audition column under the sample marker editor, and the marker editor's sidebar. Where the rest of
///        `SoundEditor::padAction` sends a pad is the menu's to say (`MenuScene::hand_on`).
///
/// @par Why this is its own translation unit, and why it is in `gui/ui/`
///
/// The same two reasons `browser_host.h` and `shell_action_dispatch.h` give for the same
/// shape. **In `gui/ui/`** because deciding an arm is exactly the half that gets to name
/// `keyboardScreen`, `instrumentClipView` and `performanceView` -- the symbols `src/ui/scenes` may not
/// include (`scenes-includes-outside`, `scripts/layers.toml`). **Its own translation unit**
/// for the same `deluge_ui_scenes` closure reason `shell_action_dispatch.h` gives.

#include "board_layout.hpp"

import std.compat;

import deluge.ui.gfx.color;

namespace deluge::gui::ui {

/// @brief Whether the root view keeps a shift-held main-grid pad that would otherwise be a menu shortcut.
///
/// `SoundEditor::potentialShortcutPadAction`'s carve-out: the automation view's interpolation and pad-selection pads,
/// x 0 at y 6 and 7, are no shortcuts while it is the root. A pad kept here is the root's.
/// @param x,y The pad, in `MatrixDriver` coordinates.
/// @return True when the pad is the root view's.
bool rootKeepsShortcutPad(int32_t x, int32_t y);

/// @brief Whether the root view takes the audition column under the sample browser: the instrument clip view, which
///        `SampleBrowser::padAction` hands it to.
bool rootTakesAuditionPad();

/// @brief What `SoundEditor::potentialShortcutPadAction` does with a main-grid press under the menu.
enum class ShortcutPadGate : uint8_t {
	Forward,  ///< not a shortcut: the press goes where the menu hands it (`MenuScene::hand_on`)
	Swallow,  ///< a shortcut press with a UI mode outside the two shortcut modes up: taken, and nothing happens
	Shift,    ///< a shortcut, by SHIFT
	Audition, ///< a shortcut, by an audition held over the instrument clip view
};

/// @brief `potentialShortcutPadAction`'s gate for a press inside the main grid: SHIFT, or else an audition held over
///        the instrument clip view; then the UI modes it allows, `UI_MODE_AUDITIONING` and
///        `UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR`, outside which the press is swallowed.
/// @param shift Whether SHIFT is held (`Buttons::isShiftButtonPressed()`).
ShortcutPadGate shortcutPadGate(bool shift);

/// @brief `potentialShortcutPadAction`'s note-row editor shortcut under the menu: on the sequence-direction
///        pad, over an instrument clip, with HorizontalMenus on and exactly one row auditioning, the note-row editor
///        opens on PLAY DIRECTION (`InstrumentClipView::enterNoteRowEditor`, which re-roots the open menu).
/// @return Whether the press was this shortcut's (taken, whatever the editor then did).
bool takeSequenceDirectionShortcut(int32_t x, int32_t y);

/// @brief `SampleMarkerEditor::padAction`'s audition arm: the audition column to the instrument clip view, press and
///        release, when the clip is an instrument clip, whatever the root view; swallowed on an audio clip.
/// @param x,y The pad, in `MatrixDriver` coordinates.
/// @param velocity Main's `on`.
void forwardClipAuditionPad(int32_t x, int32_t y, int32_t velocity);

/// @brief `SoundEditor::isEditingAutomationViewParam`, asked of the menu: whether the param the menu edits is
///        the one the automation view has selected.
bool menuShowsAutomationViewParam();

/// @brief Draw the sidebar the sample marker editor shows over its own waveform.
///
/// `SampleMarkerEditor::renderSidebar` (`origin/main:src/deluge/gui/ui/sample_marker_editor.cpp`), whole: over
/// the keyboard screen it draws `instrumentClipView`'s sidebar, and over any other root it leaves
/// the sidebar to the UI underneath. The marker scene may not read the root UI, so the guest
/// asks here on its behalf. Same arguments and answer as `UI::renderSidebar`, query form included.
/// @param whichRows Bit `y` selects row `y`.
/// @param image Legacy's pad image, or null to ask without drawing.
/// @param occupancyMask Legacy's occupancy map, passed through.
/// @return True when the clip view's sidebar was drawn (or would be), false to obey the UI underneath.
bool renderClipViewSidebarUnderMarker(uint32_t whichRows, deluge::ui::gfx::Color image[][kDisplayWidth + kSideBarWidth],
                                      uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]);

} // namespace deluge::gui::ui
