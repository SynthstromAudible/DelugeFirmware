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

#include "dsp/fixed/osc/physical/state.h"
#include <argon.hpp> // NEON, or SIMDe's stand-in for it on a host
#include <array>
#include <cstdint>

/// @file
/// @brief The exciters: what sets a resonator going, worked out four samples at a time into a block of floats.
///
/// A strike or a pluck is over in a few milliseconds, after which it costs nothing: render() says there's nothing,
/// and the resonator runs its loop with no input. Only noise goes on for the whole note.
namespace deluge::dsp::fixed::physical {

/// The oscillator type pad
enum class Exciter : uint8_t {
	PLUCK,  ///< A burst of noise, a fraction of the note's period to a few periods long
	STRIKE, ///< One smooth pulse: a mallet
	NOISE,  ///< Noise for as long as it's let through, thinned out to dust at the bottom of its timbre
};

/// The noise threshold that lets every sample through: no gate
inline constexpr uint32_t kNoGate = 0xFFFFFFFFu;

/// An exciter's settings for a block, worked out from its params (exciter_coeffs())
struct ExciterCoeffs {
	Exciter type;
	uint32_t length; ///< A strike's or pluck's length in samples
	float step;      ///< 1 / length: how far through it each sample goes
	/// Noise: a sample is let through when its random number's magnitude, Q31, is this or more.
	/// kNoGate lets all through.
	uint32_t threshold;
	float pole;  ///< The colour lowpass's pole (0 lets everything through)
	float level; ///< The type's own level, so they come out about as loud as each other
	/// How many of the note's harmonics it reaches (its colour lowpass's corner, or a strike's main lobe): how much of
	/// a comb's dip near 0 Hz it meets (part.cpp's comb_makeup())
	float bandwidth = 0.f;
};

namespace exciter_internal {

/// The lowpass y += (1 − pole)(x − y), four samples at once: y = A·y_last + M·x, M lower triangular, its columns and
/// A worked out once a block (with the block's gain in M, so the output comes out at it)
struct Lowpass {
	Argon<float> decay;                 ///< pole^1 .. pole^4
	Argon<float> decay_far;             ///< pole^5 .. pole^8: the second vector of eight's, from the first's y_last
	std::array<Argon<float>, 4> column; ///< Column j: gain·(1 − pole)·pole^(k − j) in lane k ≥ j, 0 above
};

[[gnu::always_inline]] inline Lowpass lowpass(float pole, float gain) {
	const float g = (1.f - pole) * gain;
	const float p2 = pole * pole;
	const float p3 = p2 * pole;
	const float p4 = p2 * p2;
	return {
	    .decay = Argon<float>{pole, p2, p3, p4},
	    .decay_far = Argon<float>{pole, p2, p3, p4} * p4,
	    .column = {Argon<float>{g, g * pole, g * p2, g * p3}, Argon<float>{0.f, g, g * pole, g * p2},
	               Argon<float>{0.f, 0.f, g, g * pole}, Argon<float>{0.f, 0.f, 0.f, g}},
	};
}

/// M·x for four samples of @p x: everything of the lowpass that doesn't wait on its last output. In two sums, so
/// neither chain is long
[[gnu::always_inline]] inline Argon<float> feed(const Lowpass& l, Argon<float> x) {
	// (Multiply() by lane, where operator* would duplicate the lane into a vector first)
	const Argon<float> first = l.column[0].Multiply(x.GetLane<0>()).MultiplyAdd(l.column[1], x.GetLane<1>());
	const Argon<float> second = l.column[2].Multiply(x.GetLane<2>()).MultiplyAdd(l.column[3], x.GetLane<3>());
	return first + second;
}

/// The next four random numbers, one per lane: multiplicative generators (state · 69069 mod 2^32, period 2^30 from
/// an odd seed), whose top bits, all that's read, are good enough for noise. A multiply alone, where an LCG's add
/// would need its constant copied in for every multiply-accumulate. Each stream's a chain of the A9's slow 32-bit
/// multiplies, so a loop's two vectors have a stream each, and each loop makes the next one's noise
[[gnu::always_inline]] inline Argon<uint32_t> next(Argon<uint32_t>& state) {
	state = state * 69069u;
	return state;
}

/// Random numbers as floats, −1 to 1
[[gnu::always_inline]] inline Argon<float> bipolar(Argon<uint32_t> random) {
	return random.As<int32_t>().ConvertTo<float, 31>();
}

/// Noise through the lowpass into @p out, eight samples a loop. Both vectors' noise and everything of their lowpass
/// that doesn't wait on its last output come first; then each vector takes the last output, y_last, in one
/// multiply-accumulate, the second through pole^5..8 (its own fed sum having the first's lane 3 added through
/// pole^1..4). The eight random lanes stay in sample order across calls; shorter tails use scalar samples.
template <class Noise>
[[gnu::always_inline]] inline void filtered(int32_t n, const Lowpass& colour, ExciterState& state, float* out,
                                            Noise&& noise) {
	Argon<float> y{state.lowpass};
	int32_t i = 0;
	uint8_t sample = state.noise_index;
	float pole = 0.f;
	float gain = 0.f;
	if ((sample & 3u) != 0u || (n & 3) != 0) [[unlikely]] {
		Argon<float> decay = colour.decay;
		Argon<float> gain_column = colour.column[3];
		pole = decay.GetLane<0>();
		gain = gain_column.GetLane<3>();
	}
	while (i < n && (sample & 3u) != 0u) {
		Argon<uint32_t> random{state.noise[sample]};
		const float input = noise(random, i).template GetLane<0>();
		state.noise[sample] = random.GetLane<0>();
		const float last = (pole * y.GetLane<0>()) + (gain * input);
		out[i++] = last;
		y = Argon<float>{last};
		sample = (sample + 1u) & 7u;
	}
	if (i + 8 <= n) {
		const uint8_t first_index = sample & 4u;
		const uint8_t second_index = first_index ^ 4u;
		Argon<uint32_t> first_stream = Argon<uint32_t>::Load(&state.noise[first_index]);
		Argon<uint32_t> second_stream = Argon<uint32_t>::Load(&state.noise[second_index]);
		Argon<float> first_noise = noise(first_stream, i);
		Argon<float> second_noise = noise(second_stream, i + 4);
		while (i + 8 <= n) {
			Argon<float> first = feed(colour, first_noise);
			Argon<float> second = feed(colour, second_noise);
			if (i + 16 <= n) {
				first_noise = noise(first_stream, i + 8);
				second_noise = noise(second_stream, i + 12);
			}
			second = second.MultiplyAdd(colour.decay, first.GetLane<3>());
			first.MultiplyAdd(colour.decay, y).StoreTo(out + i);
			Argon<float> last = second.MultiplyAdd(colour.decay_far, y);
			last.StoreTo(out + i + 4);
			y = Argon<float>{last.GetLane<3>()};
			i += 8;
		}
		first_stream.StoreTo(&state.noise[first_index]);
		second_stream.StoreTo(&state.noise[second_index]);
	}
	while (i + 4 <= n) {
		const uint8_t index = sample & 4u;
		Argon<uint32_t> stream = Argon<uint32_t>::Load(&state.noise[index]);
		const Argon<float> input = noise(stream, i);
		Argon<float> last = feed(colour, input).MultiplyAdd(colour.decay, y);
		last.StoreTo(out + i);
		y = Argon<float>{last.GetLane<3>()};
		stream.StoreTo(&state.noise[index]);
		i += 4;
		sample = (sample + 4u) & 7u;
	}
	while (i < n) {
		Argon<uint32_t> random{state.noise[sample]};
		const float input = noise(random, i).template GetLane<0>();
		state.noise[sample] = random.GetLane<0>();
		const float last = (pole * y.GetLane<0>()) + (gain * input);
		out[i++] = last;
		y = Argon<float>{last};
		sample = (sample + 1u) & 7u;
	}
	state.noise_index = sample;
	state.lowpass = y.GetLane<0>();
}

} // namespace exciter_internal

/// Whether an exciter's output is soft-clipped (saturate()) before its resonator takes it in
inline constexpr bool kSaturateExciters = true;
/// The most an exciter's output may reach, as a multiple of its gain: a hard strike's pulse is twice it, a held
/// waveform at that gain peaks at it
inline constexpr float kExciterCeiling = 1.f;

/// Soft-clip @p n samples of @p out (rounded up to 4, which it must have room for) in place, so none goes past
/// @p ceiling: y = 1.5c·(u − u³/3), u = x / 1.5c held to ±1. Under 0.3 dB down at half the ceiling, 1.4 dB at it, and
/// smooth into it, so a hard strike stops getting louder and gets brighter instead
[[gnu::always_inline]] inline void saturate(float* out, int32_t n, float ceiling) {
	const Argon<float> scale{1.5f * ceiling};
	const Argon<float> over_scale = neon::reciprocal<2>(scale);
	const Argon<float> one{1.f};
	const Argon<float> minus_one{-1.f};
	for (int32_t i = 0; i < n; i += 4) {
		const Argon<float> u = (Argon<float>::Load(out + i) * over_scale).Max(minus_one).Min(one);
		const Argon<float> cubic = (u * u).Multiply(1.f / 3.f);
		((u - (u * cubic)) * scale).StoreTo(out + i);
	}
}

/// Render @p n samples of the exciter into @p out (which must have room for that rounded up to 8), at @p gain.
/// Returns false, writing nothing, if there's nothing: a strike or pluck that's over.
///
/// The gain is the block's, not ramped across it: an exciter is noise or over in milliseconds, where a step a block
/// can't be heard
[[gnu::always_inline]] inline bool render_exciter(const ExciterCoeffs& coeffs, float gain, int32_t n,
                                                  ExciterState& state, float* out) {
	using namespace exciter_internal;
	const Argon<float> lanes{0.f, 1.f, 2.f, 3.f};
	gain *= coeffs.level;
	switch (coeffs.type) {
	case Exciter::STRIKE: {
		if (state.position >= coeffs.length) {
			return false;
		}
		// 16·(u(1 − u))², u = position / length: one smooth hump, 0 once u reaches 1
		Argon<float> u = (lanes + static_cast<float>(state.position)) * coeffs.step;
		const Argon<float> u_step{4.f * coeffs.step}; // (a vector: as a scalar it's loaded and duplicated every loop)
		for (int32_t i = 0; i < n; i += 4) {
			const Argon<float> clamped = u.Min(Argon<float>{1.f});
			const Argon<float> hump = clamped.MultiplySubtract(clamped, clamped); // u − u²
			((hump * hump) * (16.f * gain)).StoreTo(out + i);
			u = u + u_step;
		}
		break;
	}
	case Exciter::PLUCK: {
		if (state.position >= coeffs.length) {
			return false;
		}
		// Noise fading out across the pluck, straight down to 0
		filtered(n, lowpass(coeffs.pole, gain), state, out,
		         [&](Argon<uint32_t>& random, int32_t offset) __attribute__((always_inline)) {
			         const Argon<float> envelope = Argon<float>{1.f}.MultiplySubtract(
			             lanes + (static_cast<float>(state.position) + static_cast<float>(offset)),
			             Argon<float>{coeffs.step});
			         return bipolar(next(random)) * envelope.Max(Argon<float>{0.f});
		         });
		break;
	}
	case Exciter::NOISE:
		if (coeffs.threshold == kNoGate) {
			filtered(n, lowpass(coeffs.pole, gain), state, out,
			         [](Argon<uint32_t>& random, int32_t)
			             __attribute__((always_inline)) { return bipolar(next(random)); });
			return true;
		}
		{
			// Dust: only the samples within the threshold's distance of ±1 let through, so the clicks are full size
			// (the generator's top bits, which this reads, are its best)
			const Argon<int32_t> threshold{static_cast<int32_t>(coeffs.threshold)};
			filtered(n, lowpass(coeffs.pole, gain), state, out,
			         [threshold](Argon<uint32_t>& random, int32_t) __attribute__((always_inline)) {
				         const Argon<int32_t> r = next(random).As<int32_t>();
				         const auto through = r.Absolute() >= threshold; // (−2^31 stays negative: never let through)
				         return through.Select(r.ConvertTo<float, 31>(), Argon<float>{0.f});
			         });
		}
		return true;
	}
	state.position += static_cast<uint32_t>(n);
	if (state.position >= coeffs.length) {
		state.position = ExciterState::kOver; // so the next block needn't even work out its coefficients
	}
	return true;
}

} // namespace deluge::dsp::fixed::physical
