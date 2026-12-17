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

#include "bench/memory_cases.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

/// @file
/// @brief Correctness checks of the C library's memory and string routines, and of the memory bench's candidates.
/// @details Each check calls one routine over every source and destination alignment from 0 to 15, at every length
/// from 0 to 64 and at the lengths either side of each power of two up to 4096, and returns how many calls went wrong:
/// a wrong byte inside the destination, a changed byte in the 16 on either side of it, a wrong return value, or a
/// comparison of the wrong sign. The expected bytes are computed from their positions, never copied, so no check
/// leans on the routines it checks. The routine is passed as a pointer, so the compiler sees an unknown function and
/// cannot expand or fold the call.
namespace deluge::bench {

/// @brief memcmp's signature.
using BytesCompareRoutine = int (*)(const void* a, const void* b, std::size_t bytes);
/// @brief strncmp's signature.
using BoundedCompareRoutine = int (*)(const char* a, const char* b, std::size_t bytes);
/// @brief strlen's signature.
using LengthRoutine = std::size_t (*)(const char* text);
/// @brief strchr's signature.
using FindRoutine = const char* (*)(const char* text, int c);

/// @brief Checks a copy of disjoint ranges: memcpy.
[[nodiscard]] uint32_t check_copy(CopyRoutine copy);
/// @brief Checks a copy of overlapping ranges, both ways, as well as disjoint ones: memmove.
[[nodiscard]] uint32_t check_move(CopyRoutine move);
/// @brief Checks a fill with 0, 0xA5 and a value past a byte (only its low byte is written): memset.
[[nodiscard]] uint32_t check_set(SetRoutine set);
/// @brief Checks the sign of a byte comparison: 0 for equal ranges, and for ranges first differing at each place,
/// the sign of the difference of the bytes there read as unsigned: memcmp.
[[nodiscard]] uint32_t check_bytes_compare(BytesCompareRoutine compare);
/// @brief Checks the sign of a string comparison as check_bytes_compare does, and of a string against its own
/// prefix: strcmp.
[[nodiscard]] uint32_t check_compare(CompareRoutine compare);
/// @brief Checks strcmp's cases with a bound before, at and past the first difference: strncmp.
[[nodiscard]] uint32_t check_bounded_compare(BoundedCompareRoutine compare);
/// @brief Checks a length, with bytes past the terminator that are not zero: strlen.
[[nodiscard]] uint32_t check_length(LengthRoutine length);
/// @brief Checks a search for a byte with its high bit set, for one that is absent, and for the terminator: strchr.
[[nodiscard]] uint32_t check_find(FindRoutine find);

/// @brief Runs every check on the C library's routines, and in a memory bench image on the candidates, passing each
/// count to @p log as `BENCH-INFO rtcheck_mem_<routine>_failures=0x<count>` as soon as it is known, so a routine that
/// faults is named by the last line before the fault.
void memory_check(void (*log)(std::string_view line));

} // namespace deluge::bench
