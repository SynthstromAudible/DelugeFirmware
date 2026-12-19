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

class Song;

namespace deluge::model {

/// @brief [interaction] Makes the runtime follow @p song's records, one stage per container in order: its tracks'
///        outputs, its clips, then its kits' drums; an output whose track went is parked last. Runs at the outermost
///        end of each record write (a RecordOperation), so an Edit's apply, an undo or redo and a load all end with it.
/// @param song The song whose records the runtime follows.
void reconcile(::Song& song);

} // namespace deluge::model
