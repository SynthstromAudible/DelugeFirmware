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
/// @brief The session view as `SessionScene` hosted on the shared shell: its traits, the halves of its focus and
///        graphics routine the scene cannot take, what the code outside the view asks of it, and its transitions into
///        a clip's view and back.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_root_view.h"
#include "ui/gfx/grid/rgb.h"

#include <cstdint>

namespace deluge::ui::scenes::session {
class SessionScene;
}
class Clip;
class UI;
namespace deluge::hid::display::oled_canvas {
class Canvas;
}
namespace deluge::project {
enum class SessionMacroKind : int8_t;
}

/// @brief The session view's hooks (`deluge::gui::ui::RootHooks`' set).
struct SessionRootHooks : deluge::gui::ui::RootHooks {
	using hooks = deluge::gui::ui::RootHookList<deluge::gui::ui::root_hook::GraphicsRoutine,
	                                            deluge::gui::ui::root_hook::FocusRegained>;
	/// @brief The session view's own graphics routine (`SessionView::graphicsRoutine`'s halves outside the scene):
	///        the compressor's LEDs, the VU meter and the tempo the screen shows, and the rows' tick squares sent
	///        beside the frame.
	static void graphics_routine();
	/// @brief The session view's half of its focus on the shared legacy state.
	static void focus_regained();
};

/// @brief The session view, which legacy code roots (`changeRootUI(&sessionView)`) and compares against.
extern deluge::gui::ui::ShellRootView<deluge::ui::scenes::session::SessionScene, deluge::gui::ui::NoLegacyMembers,
                                      SessionRootHooks>
    sessionView;

/// @name What the code outside the view asks of it (what it asked of legacy's `SessionView` members). Each acts on
///       the hosted view; under another root, nothing, unless it says otherwise.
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
/// @brief The launch's repeats moved by @p offset while the arranger waits on a session launch
///        (`editNumRepeatsTilLaunch`), the screen drawn again while the count stays in range.
void sessionEditNumRepeatsTilLaunch(int32_t offset);
/// @brief A song macro kind's name as the macros config shows it (`getMacroKindString`).
[[nodiscard]] const char* sessionMacroKindName(deluge::project::SessionMacroKind kind);
/// @}

/// @name The session's resting screen as legacy drew it, which the arranger borrows (it still draws through the
///       legacy canvas) and the playback side and the song draw parts of over it.
/// @{
/// @brief The whole screen (`SessionView::renderOLED` under the arranger): a held clip's track name, otherwise the
///        tempo, the song's name and its root note and scale; over it a session launch's countdown or the resampling
///        notice.
void sessionDrawRestingScreen(deluge::hid::display::oled_canvas::Canvas& canvas);
/// @brief The tempo @p text at the screen's top right with the metronome icon (`displayTempoBPM`), the area cleared
///        first when @p clearArea.
void sessionDrawTempo(deluge::hid::display::oled_canvas::Canvas& canvas, const char* text, bool clearArea);
/// @brief The root note and scale @p text on the screen's bottom line (`displayCurrentRootNoteAndScaleName`), the
///        line cleared first when @p clearArea.
void sessionDrawRootNoteAndScale(deluge::hid::display::oled_canvas::Canvas& canvas, const char* text, bool clearArea);
/// @}

/// @name The session's transitions into a clip's view and back (legacy's `SessionView` ones), driving `PadLEDs`, the
///       session's pads drawn by its scene.
/// @{
/// @brief Into @p clip's view, or back into the current clip's with null (`transitionToViewForClip`): the rows'
///        expand or the grid's explode.
void sessionTransitionToViewForClip(Clip* clip = nullptr);
/// @brief Back from the current clip's view (`transitionToSessionView`): the rows' collapse or the grid's implode.
void sessionTransitionToSessionView();
/// @brief A transition back has ended (`finishedTransitioningHere`): the session the root, fading in from the store.
void sessionFinishedTransitioningHere();
/// @brief The rows layout's row @p yDisplay as the session draws it, into @p row and @p occupancy (`renderRow`, for
///        the audio clip's collapse onto it).
void sessionTransitionRow(uint8_t yDisplay, RGB row[kDisplayWidth + kSideBarWidth],
                          uint8_t occupancy[kDisplayWidth + kSideBarWidth]);
/// @brief Where @p clip scrolls to for @p overviewScroll at @p xZoom: its last screen at most (`getClipLocalScroll`).
[[nodiscard]] uint32_t sessionClipLocalScroll(Clip* clip, uint32_t overviewScroll, uint32_t xZoom);
/// @}
