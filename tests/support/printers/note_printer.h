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

#include "project/note.h"

#include <ios>
#include <ostream>

/// @file
/// @brief Prints a note in a failed CppSpec comparison.
///
/// CppSpec prints a value through `operator<<` when argument-dependent lookup finds one, and a type it cannot stream
/// as its address. The operator lives in the type's own namespace so that lookup finds it from inside CppSpec.

namespace deluge::project {

/// @brief Prints a note as its fields, e.g. `{pos 96, length 24, velocity 100, probability 20, iterance 0x402, fill 2,
///        lift 64}`.
/// @param os   The stream to print to.
/// @param note The note.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const Note& note) {
	return os << "{pos " << note.pos << ", length " << note.length << ", velocity " << int{note.velocity}
	          << ", probability " << int{note.probability} << ", iterance 0x" << std::hex << note.iterance.packed()
	          << std::dec << ", fill " << int{note.fill} << ", lift " << int{note.lift} << ", anchor "
	          << int{note.anchor.byte()} << '}';
}

} // namespace deluge::project
