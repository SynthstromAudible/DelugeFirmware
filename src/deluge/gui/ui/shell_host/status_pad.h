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
/// @brief A clip's status pad as the legacy pad code reads it: what `widgets::grid::status_colour` draws it from.

#include "ui/widgets/grid/sidebar.h"

class Clip;

namespace deluge::gui::shell_host {

/// @brief @p clip's status pad: its arming, soloing and launch style, the arm and learn flashes, and the
///        record-arming view.
/// @param clip             The clip.
/// @param allow_midi_flash Whether the learn flash may show the clip's mute command.
/// @return What `status_colour` reads.
[[nodiscard]] deluge::ui::widgets::grid::StatusPad status_pad_of(const Clip& clip, bool allow_midi_flash);

/// @return The user's pad colours, with the fixed palette entries.
[[nodiscard]] deluge::ui::widgets::grid::StatusColours status_colours();

} // namespace deluge::gui::shell_host
