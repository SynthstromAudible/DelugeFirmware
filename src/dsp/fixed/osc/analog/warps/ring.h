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

#include "dsp/core/neon_estimates.h"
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
/// - Its ratio (WarperSetup::ratio) is its pitch, as FM's: 1 is the oscillator's pitch, 2 an octave up, 1.5 a fifth.
/// - Colour is the depth, ramped across the block: the oscillator times g · (1 − d + d · sine), with d = |colour| (to
///   1). At 0 the oscillator's left as it is; at 1 it's a full ring modulator, every partial of the oscillator split
///   into a sum and a difference tone either side of it, the sine's pitch apart, and the oscillator itself gone;
///   between, the oscillator stays in under its sidebands (amplitude modulation).
/// - g keeps the level where it was at every depth: 1 / √((1 − d)² + d²/2), as a sine unrelated to the oscillator
///   takes (1 − d)² + d²/2 of its power. Without it, a full ring modulator is 3 dB down and the dip deepest at d = ⅔,
///   4.8 dB. It's 1 at 0, √3 at ⅔ and √2 at 1, and the multiplier's peak (where the sine's at its top) is g itself:
///   at most √3, so a square comes out at up to ±1.73, inside the ±2 a unit can reach (a narrow pulse's already near
///   it). Where the sine lines up with the oscillator (a sine at a ratio of 1, a saw at 0.5) the level's off by as
///   much as they're correlated, as it was before: a sine at a ratio of 1 comes out 1.8 dB up at full depth.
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
	static uint32_t increment(uint32_t pitch, const BlockParams::Ramp& ratio) {
		return ratio_increment(pitch, ratio.start);
	}

	/// What the oscillator and the sine are each multiplied by at depth @p depth, lanewise: g · (1 − d) and g · d (see
	/// above). g by NEON's estimate and a Newton step (neon::reciprocal_sqrt<1>(), as the cores' levels): within about
	/// 2e-5, 0.0002 dB. (1 − d)² + d²/2 is from ⅓ to 1, where the estimate's good
	struct Amounts {
		Argon<float> dry;  ///< g · (1 − d)
		Argon<float> sine; ///< g · d
	};
	[[gnu::always_inline]] static Amounts amounts(Argon<float> depth) {
		const Argon<float> dry = Argon<float>{1.f} - depth;
		const Argon<float> power = (dry * dry).MultiplyAdd(depth * depth, Argon<float>{0.5f});
		const Argon<float> gain = neon::reciprocal_sqrt<1>(power);
		return {dry * gain, depth * gain};
	}

	/// Renders the sine (@p state, at @p increment) over an @p n sample block straight into @p multipliers, what each
	/// of its oscillator's output samples is multiplied by (room for n rounded up to 4): g · (1 − d) + g · d · sine,
	/// the two amounts each ramped across the block from the depth's ends. The oscillator's own pass then reads them
	/// (Multiplied). One sample late, as every unit.
	/// @param per_n 1 / @p n
	[[gnu::noinline]] static void render(const BlockParams& params, uint32_t increment, int32_t n, float per_n,
	                                     UnitState& state, float* multipliers) {
		// The depth, |colour| to 1, at the block's start and end (lanes 0 and 1, the shape after it in the others,
		// harmless): as a vector, as std::min would wait on the VFP's flags (vmrs). Its amounts first, so the
		// estimate's chain of dependent steps runs under the sine's coeffs and the stream's setup
		const Argon<float> depth = Argon<float>::Load(&params.colour.start).Absolute().Min(Argon<float>{1.f});
		const Amounts ends = amounts(depth);
		const Core::Coeffs coeffs = Core::coeffs(params);
		StreamedRamp dry{ends.dry, per_n};
		StreamedRamp sine{ends.sine, per_n};
		PlainRamp ramp;
		state.held = stream_unit<Core>(
		    coeffs, n, increment, ramp, state, [&]<class V>(int32_t i, V samples) __attribute__((always_inline)) {
			    dry.template next<V>().MultiplyAdd(samples, sine.template next<V>()).StoreTo(multipliers + i);
		    });
	}
};

} // namespace deluge::dsp::fixed::analog
