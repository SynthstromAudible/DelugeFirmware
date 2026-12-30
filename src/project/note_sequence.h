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

#include "project/chunked_pos_vector.h"
#include "project/note.h"

namespace deluge::project {

/// @brief A row's notes in time order: chunks a copy of the row shares until either side writes one.
using NoteSequence = ChunkedPosVector<Note>;

/// The render walks every row's notes, so their sequence is built once, at the render's speed level, in
/// note_sequence.cpp: a copy a size-built source made would otherwise be the one the link keeps, and the render would
/// run it (docs/dev/image_size.md).
extern template class ChunkedPosVector<Note>;

} // namespace deluge::project
