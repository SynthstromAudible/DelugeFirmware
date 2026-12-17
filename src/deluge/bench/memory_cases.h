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

#include <cstddef>
#include <cstdint>

/// @file
/// @brief The memory list's cases: memcpy, memset, memmove and strcmp, each timed per call at a size and an alignment.
/// @details A case's block(n) makes n calls, so its cycles per sample are cycles per call. Every call takes its
/// pointers and its size through an empty `asm`, so the compiler can neither expand it inline nor fold it: each is a
/// real call to the routine the case names. The buffers are SRAM, and each case works on the same bytes every call, so
/// it times the routine with its data in the L1 cache. Except where the destination is RESIDENT, it is not certain to
/// be: a store that misses the A9's L1 does not bring the line in, but goes out to the L2 and stalls the core. Which
/// destination lines an earlier load happened to leave in L1 depends on the image's layout and on the cases before, and
/// a 4 KB memset measured 665 or 1779 cycles for that alone. RESIDENT cases time the routine with every line a hit.
///
/// The routines: the C library's, whichever runtimes the image links (case names `<routine>_lib_…`), and, in a memory
/// bench image, the candidates in bench/candidates/: the Arm optimized-routines memset, memcpy and strcmp and the NEON
/// memmove the firmware once carried (`_old_`), and newlib's memcpy and memset taken from the GNU runtimes
/// (`_newlib_`).
namespace deluge::bench {

/// @brief A copy routine's signature: memcpy's and memmove's.
using CopyRoutine = void* (*)(void* dst, const void* src, std::size_t bytes);
/// @brief A fill routine's signature: memset's.
using SetRoutine = void* (*)(void* dst, int value, std::size_t bytes);
/// @brief A comparison routine's signature: strcmp's.
using CompareRoutine = int (*)(const char* a, const char* b);

/// @brief The byte offsets a case's pointers start at from the buffers' 64-byte-aligned starts.
enum class Alignment : uint8_t {
	ALIGNED,    ///< Both at 16.
	MISALIGNED, ///< The source at 16 + 3, the destination at 16 + 1: neither word-aligned, nor aligned to each other.
	RESIDENT,   ///< As ALIGNED, with every line of the destination loaded into L1 before the warm-up.
};

/// @brief `Routine(dst, src, Bytes)` between the two buffers, at @p A.
template <CopyRoutine Routine, std::size_t Bytes, Alignment A>
class CopyCase {
public:
	void setup(std::size_t n); ///< Fills the source; loads the destination when @p A is RESIDENT.
	void block(std::size_t n); ///< n calls.
};

/// @brief `Routine(dst, src, Bytes)` within one buffer, the destination half the size above the source, so the two
/// overlap by half and a forward copy would read bytes it had already written.
template <CopyRoutine Routine, std::size_t Bytes>
class OverlapCase {
public:
	void setup(std::size_t n); ///< Fills the buffer.
	void block(std::size_t n); ///< n calls.
};

/// @brief `Routine(dst, 0x5A, Bytes)` on a buffer, at @p A's destination offset.
template <SetRoutine Routine, std::size_t Bytes, Alignment A>
class SetCase {
public:
	void setup(std::size_t n); ///< Loads the destination when @p A is RESIDENT.
	void block(std::size_t n); ///< n calls.
};

/// @brief `Routine(a, b)` on two equal strings of @p Bytes characters, word-aligned: the whole length is compared.
template <CompareRoutine Routine, std::size_t Bytes>
class CompareCase {
public:
	void setup(std::size_t n); ///< Writes the two strings.
	void block(std::size_t n); ///< n calls.
};

} // namespace deluge::bench

#ifdef DELUGE_BENCH_MEMORY_CANDIDATES
/// The candidates (bench/candidates/), under names of their own so that none displaces the C library's.
extern "C" {
void* bench_old_memcpy(void* dst, const void* src, std::size_t bytes);
void* bench_old_memset(void* dst, int value, std::size_t bytes);
void* bench_old_memmove(void* dst, const void* src, std::size_t bytes);
int bench_old_strcmp(const char* a, const char* b);
void* bench_newlib_memcpy(void* dst, const void* src, std::size_t bytes);
void* bench_newlib_memset(void* dst, int value, std::size_t bytes);
}
#endif
