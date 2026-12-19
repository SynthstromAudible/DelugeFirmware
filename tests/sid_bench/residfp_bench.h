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

/// reSIDfp's output method (its SamplingMethod, kept apart so this header needs none of reSIDfp's)
enum class FpSampling { DECIMATE, RESAMPLE };

/// A whole chip emulated by reSIDfp (libresidfp), SID::clock(buf, n): what one Sound would cost if it owned one
struct FpChipJob {
	const char* name;
	bool mos8580;
	FpSampling sampling;
	int voices;  ///< Gated voices, 1 to 3: the saw, then a pulse a fifth up, then a triangle an octave up
	bool filter; ///< All gated voices through the filter (low pass) or none
};

Run render_fp_chip(const FpChipJob& job, float hz);

/// What reSIDfp costs to set up, the first chip and then each after it
struct FpSetup {
	uint32_t
	    first_instructions; ///< Constructing the first SID (which builds the shared filter tables) and setting it up
	int first_heap_bytes;   ///< What that leaves allocated: the shared tables and the first chip
	int each_heap_bytes;    ///< What each further chip allocates
	int sid_object_bytes;   ///< sizeof(SID)
};
FpSetup fp_setup();

} // namespace sid_bench
