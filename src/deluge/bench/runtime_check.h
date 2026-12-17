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

#include <cstdint>
#include <string_view>

/// @file
/// @brief The runtime self-check (DELUGE_RUNTIME_CHECK): what the C and C++ libraries the image links compute, so two
/// images on different runtimes can be compared (tools/runtime_check_compare.py).
/// @details It runs a fixed input set through every numeric routine the firmware takes from the C or C++ library rather
/// than from its own code or Rust's: llround, lround and lroundf; strtol, strtoll and atoi; std::to_chars (shortest)
/// and std::from_chars on float and double. Each group of results is folded into one FNV-1a hash and printed as
/// `BENCH-INFO rtcheck_<group>=0x<hash>`: a handful of lines, which the device's log carries whole. A group whose hash
/// differs between two images names the routine and the inputs to look at. Rounding out of range (a NaN, an infinity,
/// a value past the result type) is a group of its own, since the C standard leaves that result unspecified.
///
/// Then the sweeps: 2^19 random float and double bit patterns written in the shortest form and read back, and 2^19
/// random integers of every length in bases 10 and 16, each sweep printed as two hashes (`_text`, `_read`) and a
/// count of values that did not come back as they went in (`_failures`). Last, memory_check() (bench/memory_check.h)
/// prints a failure count for each memory and string routine. A failure count is a verdict of its own: it must be 0
/// on every image, whatever the other image prints.
namespace deluge::bench {

/// @brief Runs the self-check, passing each line it makes to @p log.
void runtime_check(void (*log)(std::string_view line));

} // namespace deluge::bench
