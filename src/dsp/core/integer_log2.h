/*
 * Copyright © 2026 Mark Adams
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

#include <bit>
#include <cstdint>

/// @file
/// log2 and exp2 of integers by Mitchell's approximation: a straight line between powers of two, so no table, no
/// floats and a handful of instructions - for mappings that only need to be monotonic and roughly right (a knob's range
/// compressed in octaves, say), where the library's log2f and exp2f would be calls. (util/functions.cpp's quickLog()
/// is the same idea at 2^25 an octave.)
namespace deluge::dsp {

/// log2(x) in fixed point, 2^24 an octave, for x > 0: the leading bit's place, and the bits after it read straight as
/// the fraction. At most 0.086 of an octave under the true log2, and exact at powers of two
constexpr int32_t mitchellLog2(uint32_t x) {
	int32_t place = 31 - std::countl_zero(x);
	uint32_t fraction = (x << (31 - place)) << 1; // the bits after the leading one, at the top
	return (place << 24) + static_cast<int32_t>(fraction >> 8);
}

/// Its inverse, 2^(log / 2^24), for 0 <= log < 32 * 2^24: the place sets the power of two and the fraction is read
/// straight back as the bits after it (truncated below 1 where the place is under 24). Round trips mitchellLog2 to
/// within its truncation
constexpr uint32_t mitchellExp2(int32_t log) {
	int32_t place = log >> 24;
	uint32_t mantissa = (1u << 24) | (static_cast<uint32_t>(log) & 0xFFFFFF); // 1.fraction, 2^24 being 1
	return (place >= 24) ? mantissa << (place - 24) : mantissa >> (24 - place);
}

} // namespace deluge::dsp
