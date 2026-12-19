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
#include "dsp/fixed/osc/sid/waves.h"

namespace sid_bench {

/// A render of the SID synth mode's oscillators (sid::render_pair()), band limited, as a voice's unison part renders
/// them: one oscillator heard, maybe a second a fifth up beside it, maybe one silent that syncs or rings it
struct SidJob {
	const char* name;
	deluge::dsp::fixed::sid::Wave wave;
	deluge::dsp::fixed::sid::Chip chip;
	bool second_heard; ///< A pulse a fifth up, heard
	bool sync;         ///< The heard oscillator hard synced to a silent one 2.3 times lower
	bool ring;         ///< The heard oscillator ring modulated by a silent one 2.3 times lower
};

/// The SID filter (dsp/filter/sid_filter.h) on the render, or none
enum class SidFilterMode { NONE, MOS6581, MOS8580 };

/// @param configure_each_block Set the filter up again every block, its cutoff moving, as a voice's is while an
/// envelope, LFO or knob moves its cutoff (FilterSet::setConfig sets it up again only when a setting has changed).
/// Otherwise once, before the render
/// @param block_length The samples in each call: kBlock, the most a call renders, or fewer, as the Deluge's audio
/// routine calls a voice with whatever's due (often 10 to 20 samples), so a call's fixed cost counts
Run render_sid(const SidJob& job, float hz, SidFilterMode filter = SidFilterMode::NONE,
               bool configure_each_block = false, int block_length = kBlock);

/// What one call to the SID filter's configure() costs, in instructions: the average over cutoffs, resonances and
/// morphs across their ranges
uint32_t sid_filter_configure_instructions(SidFilterMode filter);

} // namespace sid_bench
