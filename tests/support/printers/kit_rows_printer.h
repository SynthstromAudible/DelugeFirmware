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

#include "project/topology/ids.h"
#include "project/topology/topology.h"

#include <ostream>
#include <utility>

/// @file
/// @brief Prints a kit's rows record in a failed CppSpec comparison: its rows' ids, in order.
///
/// CppSpec prints a value through `operator<<` when argument-dependent lookup finds one, and a type it cannot stream
/// as its address. The operators live in the types' own namespace so that lookup finds them from inside CppSpec. Every
/// spec that compares these types includes this header: whether a type streams is decided once per type in a binary,
/// so a spec linked with others that print the same type must agree with them.
namespace deluge::project {

/// @brief Prints a kit row's id, e.g. `KitRowId{7}`.
/// @param os The stream to print to.
/// @param id The id.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, KitRowId id) {
	return os << "KitRowId{" << std::to_underlying(id) << "}";
}

/// @brief Prints a kit row as its id.
/// @param os The stream to print to.
/// @param row The row.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const KitRow& row) {
	return os << row.id;
}

/// @brief Prints a kit's rows in order, e.g. `Kit{7, 9, 4}`.
/// @param os The stream to print to.
/// @param kit The rows record.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const Kit& kit) {
	os << "Kit{";
	const char* separator = "";
	for (const KitRow& row : kit.rows) {
		os << separator << std::to_underlying(row.id);
		separator = ", ";
	}
	return os << "}";
}

} // namespace deluge::project
