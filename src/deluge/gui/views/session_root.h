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

namespace deluge::ui::scenes::session {
class SessionScene;
}

/// @brief The session scene as a legacy root view, the instance the specs drive before the flip makes it
///        `sessionView`.
[[nodiscard]] deluge::gui::ui::ShellRootView<deluge::ui::scenes::session::SessionScene>& sessionRootForTest();

/// @brief The hosted session view's own graphics routine (`SessionView::graphicsRoutine`'s halves outside the scene):
///        the compressor's LEDs, the VU meter and the tempo the screen shows, and the rows' tick squares sent beside
///        the frame.
void sessionRootGraphicsRoutine();
