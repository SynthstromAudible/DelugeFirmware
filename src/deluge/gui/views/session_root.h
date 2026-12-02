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
/// @brief The session view as `SessionScene` hosted on the shared shell: its traits and the halves of its focus and
///        graphics routine the scene cannot take. Until the flip, legacy's `SessionView` is still `sessionView`; the
///        hosted view is a separate instance the specs drive.

#include "gui/ui/shell_root_view.h"

#include <cstdint>

namespace deluge::ui::scenes::session {
class SessionScene;
}
class Clip;
class UI;

/// @brief The session scene as a legacy root view, the instance the specs drive before the flip makes it
///        `sessionView`.
[[nodiscard]] deluge::gui::ui::ShellRootView<deluge::ui::scenes::session::SessionScene>& sessionRootForTest();

/// @brief The hosted session view's own graphics routine (`SessionView::graphicsRoutine`'s halves outside the scene):
///        the compressor's LEDs, the VU meter and the tempo the screen shows, and the rows' tick squares sent beside
///        the frame.
void sessionRootGraphicsRoutine();

/// @name What the code outside the view asks of it (legacy's `SessionView` members, which its callers reach through
///       these once the flip makes the hosted view `sessionView`). Each acts on the hosted view; under another root,
///       nothing, unless it says otherwise.
/// @{
/// @brief @p ui's pads drawn again (`requestRendering`): the performance view's sidebar only, the hosted view's main
///        rows and sidebar as asked.
void sessionRequestRendering(UI* ui, uint32_t whichMainRows = 0xFFFFFFFF, uint32_t whichSideRows = 0xFFFFFFFF);
/// @brief The armed clips' flash stepped (`flashPlayRoutine`, after `View::flashPlayRoutine` turned its phase): while
///        an armed clip shows (or the phase is on, so the pad ends lit), the flash goes on and the pads are drawn.
void sessionFlashPlayRoutine();
/// @brief The tempo the screen shows, redrawn once it has moved by more than half a beat a minute
///        (`displayPotentialTempoChange`), while @p ui is the current UI and no clip or arrangement row is held.
void sessionDisplayPotentialTempoChange(UI* ui);
/// @brief The clip the held pad names (`getClipForLayout`): the grid's first pressed pad's or the rows' held row's.
/// @return The clip, or null with none held.
[[nodiscard]] Clip* sessionClipForLayout();
/// @brief The held clip's index in the session (`getClipIndexForLayout`), or -1 with none held.
[[nodiscard]] int32_t sessionClipIndexForLayout();
/// @brief The held press does nothing on its release (`performActionOnPadRelease = false`).
void sessionKeepPressFromActing();
/// @brief The song menu's MIDI learn (`enterMidiLearnMode`). @return Whether it began.
bool sessionEnterMidiLearnMode();
/// @brief MIDI learn ended (`exitMidiLearnMode`).
void sessionExitMidiLearnMode();
/// @brief The song menu's macros config (`enterMacrosConfigMode`).
void sessionEnterMacrosConfigMode();
/// @brief Macros config ended (`exitMacrosConfigMode`).
void sessionExitMacrosConfigMode();
/// @brief The macro the config has selected (`selectedMacro`), or -1 for none.
[[nodiscard]] int32_t sessionSelectedMacro();
/// @brief The view's LEDs set again (`setLedStates`), as an undo leaves them.
void sessionSetLedStates();
/// @brief The song's root note and scale shown on the view's screen (`displayCurrentRootNoteAndScaleName`, and the
///        MIDI transpose's `lastDisplayedRootNote` check): the screen drawn again when the root note has changed.
/// @return Whether the view showed it (otherwise the caller pops it up).
bool sessionShowRootNoteAndScale();
/// @}
