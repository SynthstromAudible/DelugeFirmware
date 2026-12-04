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
/// @brief The arranger scene hosted as a root through the shared shell. Apart from `arranger_root.h`, whose includers
///        name `deluge::ui` from inside `deluge::gui`, where this header's `deluge::gui::ui` would hide it.

#include "gui/ui/shell_root_view.h"
#include "gui/views/arranger_root.h"

namespace deluge::ui::scenes::arranger {
class ArrangerScene;
}

/// @brief The arranger scene hosted as a root through the shared shell, with the arranger's traits and legacy members.
///        Until it replaces legacy's `ArrangerView`, only the differential rig roots it (`arrangerHostOn`).
[[nodiscard]] deluge::gui::ui::ShellRootView<deluge::ui::scenes::arranger::ArrangerScene, ArrangerLegacyMembers>&
arrangerSceneView();
