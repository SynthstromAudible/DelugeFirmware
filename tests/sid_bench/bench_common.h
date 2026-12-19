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

/// @file
/// @brief What the SID benchmark's halves share: the instruction counter, and what a render hands back.
///
/// The benchmark runs bare metal on QEMU's vexpress-a9 with `-icount shift=0`, where the Cortex-A9's cycle counter
/// (PMCCNTR) moves one tick per guest instruction. So the counts are instructions retired, the measure delugemu ranks
/// render cost by (docs/firmware-perf.md there), not hardware cycles.

#include <cstdint>

namespace sid_bench {

inline constexpr int kSampleRate = 44100;
inline constexpr int kBlock = 128;       ///< The VA engine's largest block (analog::kMaxBlock)
inline constexpr int kTimedBlocks = 344; ///< About a second
inline constexpr int kTimedSamples = kTimedBlocks * kBlock;

/// Turn the PMU's cycle counter on
inline void counter_on() {
	uint32_t control;
	asm volatile("mrc p15, 0, %0, c9, c12, 0" : "=r"(control));
	control |= 1 | 4; // enable, reset the cycle counter
	asm volatile("mcr p15, 0, %0, c9, c12, 0" ::"r"(control));
	asm volatile("mcr p15, 0, %0, c9, c12, 1" ::"r"(1u << 31)); // count cycles
}

/// The cycle counter: under -icount shift=0, instructions retired
inline uint32_t counter() {
	uint32_t value;
	// The memory clobber keeps the renders' stores on their own side of the read
	asm volatile("mrc p15, 0, %0, c9, c13, 0" : "=r"(value)::"memory");
	return value;
}

/// One render's result: what it cost and what it played
struct Run {
	uint32_t instructions; ///< Over the timed samples only: setup and the first (note-on) block are left out
	int16_t* audio;        ///< kTimedSamples samples, mono, for the .wav
};

} // namespace sid_bench
