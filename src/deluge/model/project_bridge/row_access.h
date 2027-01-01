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
/// @brief The engine's row access (project::RowAccess): a melodic clip makes and drops its rows, a kit clip's come and
/// go with their drums, and a clip recording a take has its rows' end chunks written by the render.

#include "project/topology/ids.h"

class InstrumentClip;
class NoteRow;
class Song;

namespace deluge::bridge {

/// @brief Installs the engine's row access on @p song's model.
void install_row_access(::Song& song);

/// @brief A kit row of @p clip takes the slot of @p kit_row's drum (an Edit adds it or relinks it there): the
///        expression lanes the slot keeps, a removed row's, go, as a write in the Edit's step, so a row an undo makes
///        again takes only lanes that were its own. A slot another row of the clip plays keeps its lanes. [interaction]
/// @param taker The row the Edit made for the slot, which does not count as playing it; none before it is made.
void clear_kept_expression(::Song& song, ::InstrumentClip& clip, project::KitRowId kit_row,
                           const NoteRow* taker = nullptr);

} // namespace deluge::bridge
