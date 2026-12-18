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

#include "bench_common.h"

namespace sid_bench {

/// How reSID's own output is taken (its sampling_method, kept apart so this header needs no reSID one)
enum class Sampling { FAST, INTERPOLATE, RESAMPLE_INTERPOLATE, RESAMPLE_FAST };

/// A whole emulated chip, SID::clock(delta_t, buf, n): what one Sound would cost if it owned a SID
struct ChipJob {
	const char* name;
	Sampling sampling;
	int voices;  ///< Gated voices, 1 to 3: the saw, then a pulse a fifth up, then a triangle an octave up
	bool filter; ///< All gated voices through the filter (low pass) or none
	bool sync;   ///< Voice 1 hard synced to voice 3
};

/// Only the parts one Deluge voice would need: one reSID Voice (oscillator and envelope), maybe a second one as its
/// sync master, maybe its own Filter, clocked a sample at a time and read once a sample (as SAMPLE_FAST does)
struct PartsJob {
	const char* name;
	bool filter;
	bool sync;
	bool slow_envelope; ///< Decay and release at 9 (750 ms) rather than 0 (6 ms): the envelope's counter steps less
	                    ///< often
};

Run render_chip(const ChipJob& job, float hz);
Run render_parts(const PartsJob& job, float hz);

/// What one chip allocates on the heap for a sampling method, in bytes
int chip_heap_bytes(Sampling sampling);

/// sizeof(SID): what a chip is before its heap
int sid_object_bytes();

/// What one Deluge voice's reSID parts take: a Voice, a second as its sync master, a Filter
int parts_object_bytes(bool filter, bool sync);

} // namespace sid_bench
