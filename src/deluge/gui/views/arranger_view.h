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
/// @brief The arranger's root view: the arranger scene hosted through the shared shell. Apart from `arranger_root.h`,
///        whose includers name `deluge::ui` from inside `deluge::gui`, where this header's `deluge::gui::ui` would
///        hide it. The scene's whole type is here: the code calling the view's members by name instantiates them.

#include "gui/ui/shell_root_view.h"
#include "gui/views/arranger_root.h"
#include "ui/scenes/arranger/arranger_scene.h"

/// @brief The arranger's hooks (`deluge::gui::ui::RootHooks`' set).
struct ArrangerRootHooks : deluge::gui::ui::RootHooks {
	using hooks = deluge::gui::ui::RootHookList<deluge::gui::ui::root_hook::GraphicsRoutine,
	                                            deluge::gui::ui::root_hook::FocusRegained>;
	/// @brief The root view's graphics routine, the follow stepping by the scene's own mode.
	static void graphics_routine();
	/// @brief The arranger's half of its focus on the shared legacy `View` and the LEDs.
	static void focus_regained();
};

/// @brief The arranger's root view, which the code outside the arranger roots (`changeRootUI(&arrangerView)`) and
///        compares against, with the arranger's traits and hooks and the members the automation view's arranger
///        context calls.
extern deluge::gui::ui::ShellRootView<deluge::ui::scenes::arranger::ArrangerScene, ArrangerLegacyMembers,
                                      ArrangerRootHooks>
    arrangerView;
