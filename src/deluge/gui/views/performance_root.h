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
/// @brief The performance view: `PerformanceScene` as a legacy root view, hosted on the shared shell.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_root_view.h"
#include "plugin/types/param.h"

#include <cstdint>

namespace deluge::ui::scenes::performance {
class PerformanceScene;
}

/// @brief The performance view's hooks (`deluge::gui::ui::RootHooks`' set).
struct PerformanceRootHooks : deluge::gui::ui::RootHooks {
	using hooks = deluge::gui::ui::RootHookList<
	    deluge::gui::ui::root_hook::ContextType, deluge::gui::ui::root_hook::ModEncoderTurned,
	    deluge::gui::ui::root_hook::ModEncoderPushed, deluge::gui::ui::root_hook::GraphicsRoutine,
	    deluge::gui::ui::root_hook::FocusRegained>;
	/// @brief `PerformanceView::getUIContextType`: the arranger when the view was entered from it, else the session.
	static UIType context_type();
	/// @brief `PerformanceView::modEncoderAction`'s tail, on the scene; its display drawn now.
	static void mod_encoder_turned();
	/// @brief `PerformanceView::modEncoderButtonAction`: the stutter knob is mod 6's upper knob.
	static bool mod_encoder_pushed(uint8_t which, bool on);
	/// @brief The performance view's own graphics routine outside the scene.
	static void graphics_routine();
	/// @brief The performance view's half of its focus on the shared legacy state.
	static void focus_regained();
};

/// @brief The performance view, which legacy code roots (`changeRootUI(&performanceView)`) and compares against.
extern deluge::gui::ui::ShellRootView<deluge::ui::scenes::performance::PerformanceScene,
                                      deluge::gui::ui::NoLegacyMembers, PerformanceRootHooks>
    performanceView;

/// @brief An outside write to the song's @p param at @p knob_pos (a gold knob, a learned or MIDI-follow knob) while
///        the performance view is the root: the scene's `showing_param`, the shell asked to redraw (the display may
///        have changed outside any event). Nothing, and false, under any other root.
/// @return Whether the view shows the param itself (the caller then shows no popup of its own).
bool performanceViewShowsParam(deluge::plugin::ParamId param, int32_t knob_pos);

/// @brief The performance view is opened by KEYBOARD going down now, in the session, arranger or automation view: its
///        release after the hold time goes back (the peek; legacy's `timeKeyboardShortcutPress`).
void performanceViewOpenedByKeyboard();
