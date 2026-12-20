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
/// @brief The keyboard view: `KeyboardScene` as a legacy root view, hosted on the shared shell, and what the code
///        outside the view asks of it.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_root_view.h"

import std.compat;

import deluge.ui.gfx.color;

namespace deluge::ui::scenes::keyboard {
class KeyboardScene;
}
class Instrument;

/// @brief The keyboard view's hooks (`deluge::gui::ui::RootHooks`' set).
struct KeyboardRootHooks : deluge::gui::ui::RootHooks {
	using hooks = deluge::gui::ui::RootHookList<deluge::gui::ui::root_hook::ContextType,
	                                            deluge::gui::ui::root_hook::FocusRegained>;
	/// @brief The keyboard is an instrument clip's view: the menus and knobs take it as the instrument clip view.
	static UIType context_type() { return UIType::INSTRUMENT_CLIP; }
	/// @brief The shared `View` takes its focus with the knobs on the clip; a MIDI-transpose clip leaves scale mode.
	static void focus_regained();
};

/// @brief The keyboard view, which legacy code roots (`changeRootUI(&keyboardScreen)`) and compares against.
extern deluge::gui::ui::ShellRootView<deluge::ui::scenes::keyboard::KeyboardScene, deluge::gui::ui::NoLegacyMembers,
                                      KeyboardRootHooks>
    keyboardScreen;

/// @name What the code outside the view asks of it (legacy's `KeyboardScreen` members). The layout refresh and the
///       instrument change act on the current clip whichever view is the root, as legacy's did; the rest do nothing
///       under any other root.
/// @{
/// @brief Let go of every held pad, ending its notes (`exitAuditionMode`).
void keyboardExitAuditionMode();
/// @brief The song's scale or root changed under the view (`onScaleChanged`).
void keyboardScaleChanged();
/// @brief The clip's kind may have changed: a layout it can show (`completeLayoutRefresh`).
void keyboardLayoutRefresh();
/// @brief The clip's instrument changed: the DX column follows a DX7 synth (`checkNewInstrument`).
void keyboardInstrumentChanged(Instrument* instrument);
/// @brief The view opened behind something else (`openedInBackground`).
void keyboardOpenedInBackground();
/// @brief The keyboard opens on the current clip when it is open on another (followCurrentClip).
/// @return Whether it opened again.
bool keyboard_follow_current_clip();
/// @brief The current clip's keyboard drawn into @p image for the transition into the view: every main pad occupied
///        in @p occupancy, as legacy's `renderMainPads` marked them, and the sidebar too when @p sidebar.
void keyboardTransitionPads(deluge::ui::gfx::Color image[][kDisplayWidth + kSideBarWidth],
                            uint8_t occupancy[][kDisplayWidth + kSideBarWidth], bool sidebar);
/// @}
