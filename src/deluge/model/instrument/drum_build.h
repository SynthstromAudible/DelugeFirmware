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

#include "definitions_cxx.hpp"
#include "project/topology/ids.h"

#include <expected>

class Drum;
class Kit;
class Song;

namespace deluge::model {

/// @brief A runtime drum built from its record: its kind and id, bound to the record (name, channel and note are the
///        record's), a sound playing the record's state and routing, its knobs and arp settings the record's. The
///        drum is not linked into @p kit's list and loads no sample: the caller does both.
///
/// A kit row's params are not the drum's: they are each clip row's (`NoteRow::paramManager`), or, for a drum no row
/// plays, the song's `param_backup` under the drum's id, which the bound drum finds.
/// @param song The song whose `project.drum_structure` holds the record.
/// @param kit  The kit the drum will join.
/// @param id   The record's id.
/// @return The drum, or BUG when no record holds @p id, INSUFFICIENT_RAM when the drum or a key-split range cannot be
///         had.
[[nodiscard]] std::expected<Drum*, Error> build_drum(::Song& song, ::Kit& kit, project::KitRowId id);

} // namespace deluge::model
