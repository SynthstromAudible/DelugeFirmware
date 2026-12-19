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

#include "serialization/parse_json.h"

#include <format>
#include <ostream>

/// @file
/// @brief Prints where a text stops being JSON in a failed CppSpec comparison.
///
/// The operator lives in the type's own namespace so that argument-dependent lookup finds it from inside CppSpec.
/// Every spec that compares the type includes this header.
namespace deluge::serialization {

/// @brief Prints a parse error as its line and column, e.g. `{line 3, column 1}`.
/// @param os The stream to print to.
/// @param e The error.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const ParseError& e) {
	return os << std::format("{{line {}, column {}}}", e.line, e.column);
}

} // namespace deluge::serialization
