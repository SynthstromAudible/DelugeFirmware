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

#include <type_traits>

namespace deluge::bench {

/// @brief @p value, passed through an empty `asm` the compiler cannot see into: a call it feeds is made at run time
/// and cannot be folded, a size from it is not a constant, and a pointer from it has no known alignment.
template <typename T>
requires(!std::is_floating_point_v<T>)
[[nodiscard]] inline T opaque(T value) {
	asm volatile("" : "+r"(value));
	return value;
}

/// @brief opaque() for a floating-point value, through memory: the compiler must store it and load it back, and
/// knows nothing of what it loads.
template <typename T>
requires std::is_floating_point_v<T>
[[nodiscard]] inline T opaque(T value) {
	asm volatile("" : "+m"(value));
	return value;
}

} // namespace deluge::bench
