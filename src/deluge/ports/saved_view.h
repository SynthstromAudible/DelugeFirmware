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

namespace deluge::gui::ui {

/// @brief Installs the UI as the source of the view a song file records: from then on a save asks the root view on
///        screen, and the pads' picture of the song, for it. Called with the other engine hooks, as the UI's guests
///        open.
void installSavedView();

/// @brief Keeps what the pads show now as the song's picture, for a save made from the save browser about to open
///        over them (`SaveSongUI::opened`). A save with the browser closed takes the pads as they stand.
void keepSavedPreview();

} // namespace deluge::gui::ui
