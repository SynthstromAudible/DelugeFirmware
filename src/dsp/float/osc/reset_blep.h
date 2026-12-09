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

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/math/blep.h"

/// @file
/// @brief reset_blep: the BLEP for a hard reset's step, shared by the oscillators whose waveform restarts on a master
/// phase (fp::Grainlet, fp::ZOscillator).
namespace deluge::dsp::fp {

/// @brief Where @p reset_mask holds, adds the step from @p before (the waveform just before the reset) to @p after
/// (just after it), at @p reset_time within the sample, to this sample and the next as a polyBLEP.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License): the reset step of
/// MI's grainlet and Z oscillators.
template <class V, class M>
[[gnu::always_inline]] inline void reset_blep(M reset_mask, V reset_time, V before, V after, V& this_sample,
                                              V& next_sample) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V discontinuity = after - before;
	this_sample = select(reset_mask, this_sample + (discontinuity * this_blep(reset_time)), this_sample);
	next_sample = select(reset_mask, next_sample + (discontinuity * next_blep(reset_time)), next_sample);
}

} // namespace deluge::dsp::fp
