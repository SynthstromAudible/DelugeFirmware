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

#include "dsp/fixed/osc/analog/cores/sine.h"
#include "dsp/fixed/osc/analog/driver.h"
#include "dsp/fixed/osc/analog/warp.h"
#include <algorithm>
#include <argon.hpp>
#include <cmath>
#include <cstdint>

namespace deluge::dsp::fixed::analog {

/// Ring modulation: a sine at a ratio of its oscillator's pitch, multiplying its oscillator's output.
///
/// - Timbre is the ratio, as FM's: 1 is the oscillator's pitch, 2 an octave up, 1.5 a fifth.
/// - Colour is the depth, ramped across the block: the oscillator times 1 − d + d · sine, with d = |colour| (to 1). At
///   0 the oscillator's left as it is; at 1 it's a full ring modulator, every partial of the oscillator split into a
///   sum and a difference tone either side of it, the sine's pitch apart, and the oscillator itself gone; between, the
///   oscillator stays in under its sidebands (amplitude modulation).
/// - Shape is the sine's own feedback, as FM's (FeedbackSineCore): the sine grows harmonics, and each makes sidebands
///   of its own.
///
/// It multiplies the oscillator's output after the oscillator's band limiting. A sine's product with a band limited
/// wave reaches no higher than the wave's top plus the sine's pitch, so as long as the two stay below Nyquist, the
/// ring adds no aliasing of its own.
struct RingWarp {
	using Core = FeedbackSineCore; ///< The warper's wave

	/// The warper's increment: a ratio of its oscillator's own (@p pitch), so the ratio holds whatever the oscillator's
	/// transpose
	static uint32_t increment(uint32_t pitch, const BlockParams& params) {
		return ratio_increment(pitch, params.timbre.start);
	}

	/// Renders the sine (@p state, at @p increment) over an @p n sample block straight into @p multipliers, what each
	/// of its oscillator's output samples is multiplied by (room for n rounded up to 4): 1 + d · (sine − 1), the depth
	/// d ramped across the block. The oscillator's own pass then reads them (Multiplied). The sine itself is never
	/// stored. One sample late, as every unit.
	/// @param per_n 1 / @p n
	[[gnu::noinline]] static void render(const BlockParams& params, uint32_t increment, int32_t n, float per_n,
	                                     UnitState& state, float* multipliers) {
		// The depth, |colour| to 1, at the block's start and end (lanes 0 and 1, the shape after it in the others): as
		// a vector, as std::min would wait on the VFP's flags (vmrs)
		const Argon<float> ends = Argon<float>::Load(&params.colour.start).Absolute().Min(Argon<float>{1.f});
		StreamedRamp depth{ends, per_n};
		const Core::Coeffs coeffs = Core::coeffs(params);
		PlainRamp ramp;
		state.held = stream_unit<Core>(coeffs, n, increment, ramp, state, [&]<class V>(int32_t i, V samples) {
			V{1.f}.MultiplyAdd(samples - V{1.f}, depth.template next<V>()).StoreTo(multipliers + i);
		});
	}
};

} // namespace deluge::dsp::fixed::analog
