/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "ports/view.h"

namespace deluge::gui::ui {
class ShellRootView;
} // namespace deluge::gui::ui

/// @brief Make the root scene of @p kind the root view: it opens on the current clip as the shell's root and takes
///        the focus, and the guest goes.
/// @return False for a kind with no root scene.
bool change_root(deluge::ports::view::RootKind kind);
/// @return The root view while the root scene of @p kind is the root; null otherwise.
[[nodiscard]] deluge::gui::ui::ShellRootView* root_view_if(deluge::ports::view::RootKind kind);
/// @brief Make the root scene of @p kind the shell's root with no view opening, and close the guest.
void seat_root(deluge::ports::view::RootKind kind);
/// @brief Make the root scene of @p kind the shell's root beneath what is open over it, with no view opening.
void seat_root_beneath(deluge::ports::view::RootKind kind);
/// @brief Open the root scene of @p kind as the root beneath what is open over it, on the current clip, with no
///        focus (legacy's `openedInBackground`).
void open_root_beneath(deluge::ports::view::RootKind kind);
