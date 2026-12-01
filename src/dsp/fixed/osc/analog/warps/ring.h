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
#include "dsp/fixed/osc/analog/effects.h"
#include <algorithm>
#include <argon.hpp>
#include <cmath>
#include <cstdint>
#include <span>

namespace deluge::dsp::fixed::analog {

/// Ring modulation: a sine at a ratio of its target's pitch, multiplying its target's output.
///
/// - Timbre is the ratio, as FM's: 1 is the target's pitch, 2 an octave up, 1.5 a fifth.
/// - Colour is the depth, ramped across the block: the target times 1 − d + d · sine, with d = |colour| (to 1). At 0
///   the target's left as it is; at 1 it's a full ring modulator, every partial of the target split into a sum and a
///   difference tone either side of it, the sine's pitch apart, and the target itself gone; between, the target stays
///   in under its sidebands (amplitude modulation).
/// - Shape is the sine's own feedback, as FM's: the sine grows harmonics, and each makes sidebands of its own.
///
/// Its effect multiplies the target's output after the target's band limiting. A sine's product with a band limited
/// wave reaches no higher than the wave's top plus the sine's pitch, so as long as the two stay below Nyquist, the
/// ring adds no aliasing of its own.
struct RingWarp {
	using Core = PureSineCore;

	/// The feedback at full shape, in cycles per unit of output (as FmWarp's)
	static constexpr float kMaxFeedback = 0.25f;

	/// A ratio of the target's own pitch, so the ratio holds whatever the target's transpose
	static uint32_t increment(TargetPitch target, const BlockParams& params) {
		return ratio_increment(target.increment, params.timbre.start);
	}

	static BlockParams::Ramp feedback(const BlockParams& params) {
		return {.start = std::abs(params.shape.start) * kMaxFeedback, .end = std::abs(params.shape.end) * kMaxFeedback};
	}

	/// Each sample's multiplier, 1 + d · (sine − 1), into the target's (multiplied with any other ring's)
	static void publish(const UnitOutput& rendered, const BlockParams& params, EffectsBuilder& target) {
		const auto n = static_cast<int32_t>(rendered.samples.size());
		if (n == 0) {
			return;
		}
		bool multiply = false;
		float* multipliers = target.output_multiply_to_write(multiply).data();
		const float start = std::min(std::abs(params.colour.start), 1.f);
		const float end = std::min(std::abs(params.colour.end), 1.f);
		const float per_sample = (end - start) / static_cast<float>(n);
		Argon<float> depth = Argon<float>{start}.MultiplyAdd(Argon<float>{1.f, 2.f, 3.f, 4.f}, per_sample);
		const Argon<float> step{per_sample * 4.f};
		const Argon<float> one{1.f};
		for (int32_t i = 0; i < n; i += 4) {
			const Argon<float> sine = Argon<float>::Load(rendered.samples.data() + i);
			Argon<float> multiplier = one.MultiplyAdd(sine - one, depth);
			if (multiply) {
				multiplier = multiplier * Argon<float>::Load(multipliers + i);
			}
			multiplier.StoreTo(multipliers + i);
			depth = depth + step;
		}
	}
};
static_assert(Warp<RingWarp>);

} // namespace deluge::dsp::fixed::analog
