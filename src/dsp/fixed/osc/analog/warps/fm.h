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
#include <array>
#include <cstdint>
#include <span>

namespace deluge::dsp::fixed::analog {

/// FM: a sine at a ratio of its target's pitch, phase modulating its target.
///
/// - Timbre picks the ratio: 1 in the middle, up through 2, 3, 4, 5 and 7 toward the top, ½ in the bottom quarter.
/// - Colour is the depth, ramped across the block: |colour| · kMaxDepth cycles of phase swing at full scale.
/// - Shape is the sine's own feedback, ramped: |shape| · kMaxFeedback cycles of its phase per unit of its output.
///   The driver hard clips the result to ±kFeedbackClip cycles, so the top of the range drives into the clip.
struct FmWarp {
	using Core = SineCore;

	/// The phase swing at full depth, in cycles: ±2 cycles is a modulation index of about 12.6
	static constexpr float kMaxDepth = 2.f;

	/// The feedback at full shape, in cycles per unit of output
	static constexpr float kMaxFeedback = 0.25f;

	/// The ratio's steps, in halves of the target's pitch
	static constexpr std::array<uint32_t, 7> kRatioHalves = {1, 2, 4, 6, 8, 10, 14};

	static uint32_t increment(uint32_t target_increment, const BlockParams& params) {
		const float timbre = std::clamp(params.timbre.start, -1.f, 1.f);
		size_t step = 1; // ratio 1
		if (timbre < -0.5f) {
			step = 0;
		}
		else if (timbre > 0.f) {
			step = 1 + std::min<size_t>(static_cast<size_t>(timbre * 6.f), kRatioHalves.size() - 2);
		}
		// Keep the warper below Nyquist, dropping to a lower ratio if it would go over
		while (true) {
			const uint64_t increment = (static_cast<uint64_t>(target_increment) * kRatioHalves[step]) >> 1;
			if (increment < 0x80000000u || step == 0) {
				return static_cast<uint32_t>(std::min<uint64_t>(increment, 0x7FFFFFFFu));
			}
			step--;
		}
	}

	static BlockParams::Ramp feedback(const BlockParams& params) {
		return {.start = std::abs(params.shape.start) * kMaxFeedback, .end = std::abs(params.shape.end) * kMaxFeedback};
	}

	/// Adds the sine times the depth to the target's phase offsets
	static void publish(std::span<const float> rendered, const BlockParams& params, EffectsBuilder& target) {
		const auto n = static_cast<int32_t>(rendered.size());
		std::span<uint32_t> offsets = target.phase_offset();
		const float start = std::abs(params.colour.start) * kMaxDepth;
		const float per_sample = (std::abs(params.colour.end) * kMaxDepth - start) / static_cast<float>(n);
		Argon<float> depth = Argon<float>{start}.MultiplyAdd(Argon<float>{1.f, 2.f, 3.f, 4.f}, per_sample);
		const Argon<float> depth_step{per_sample * 4.f};
		for (int32_t i = 0; i < n; i += 4) {
			const Argon<float> cycles = Argon<float>::Load(rendered.data() + i) * depth;
			const Argon<uint32_t> sum = Argon<uint32_t>::Load(offsets.data() + i) + phase_of(cycles);
			sum.StoreTo(offsets.data() + i);
			depth = depth + depth_step;
		}
	}

private:
	/// A phase offset of @p cycles (any size; whole cycles wrap away), UQ32
	[[gnu::always_inline]] static Argon<uint32_t> phase_of(Argon<float> cycles) {
		// Take off the whole cycles first, so what's left converts to 31 fractional bits without saturating, then
		// double it to 32: the wrap does the rest
		const Argon<float> fraction = cycles - cycles.ConvertTo<int32_t>().ConvertTo<float>();
		return fraction.ConvertTo<int32_t, 31>().As<uint32_t>().ShiftLeft<1>();
	}
};
static_assert(Warp<FmWarp>);

} // namespace deluge::dsp::fixed::analog
