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

#include "dsp/core/fast_math.h"
#include "dsp/fixed/osc/physical/state.h"
#include "dsp/fixed/osc/physical/string.h"
#include <algorithm>
#include <argon.hpp>
#include <array>
#include <cstdint>

/// @file
/// @brief The modal resonator: eight two-pole resonators, the modes, side by side in two vectors.
///
/// Each mode is y = a1·y1 − a2·y2 + b·x, with b = sin ω times the mode's weight, so struck it rings at its weight
/// whatever its pitch. Across the modes it's two vectors, each a chain of its own, so the A9's NEON unit has one to
/// work on while the other's multiply finishes: eight modes cost about what four would. A sample's output is the
/// modes' sum, four samples' sums at once from their vectors.
///
/// Each family (Resonator's BAR, BELL, DRUM) has two sets of mode ratios and weights, and the structure param blends
/// from one to the other. Higher modes die away faster.
namespace deluge::dsp::fixed::physical {

/// A modal resonator's coefficients for a block (modal_coeffs()): one per mode for each of a1, −a2 and b
/// the eight modes are in two vectors, [0] modes 0–3 and [1] modes 4–7
/// each will resonate per
/// y[n] = a1·y[n−1] − a2·y[n−2] + b·x[n]
/// a1 = 2r·cos ω     a2 = r²     b = weight·sin ω
struct ModalCoeffs {
	std::array<Argon<float>, 2> a1;
	std::array<Argon<float>, 2> minus_a2;
	std::array<Argon<float>, 2> b;
};

namespace modal_internal {

/// A set of mode ratios to the fundamental, then their weights
struct Structure {
	std::array<float, kNumModes> ratios;
	std::array<float, kNumModes> weights;
};
/// Each modal family's two structures, the structure param blending from the first (0) to the second (1), in the
/// order of Resonator's BAR, BELL, DRUM. Starting values, to be tuned by ear
inline constexpr std::array<std::array<Structure, 2>, 3> kFamilies{{
    // A free bar's, then a marimba bar's (tuned 1 : 4 : 10)
    {{{{1.f, 2.756f, 5.404f, 8.933f, 13.344f, 18.638f, 24.814f, 31.870f},
       {0.45f, 0.22f, 0.12f, 0.08f, 0.05f, 0.04f, 0.02f, 0.02f}},
      {{1.f, 4.f, 10.f, 17.f, 23.5f, 30.f, 37.f, 44.f}, {0.5f, 0.2f, 0.1f, 0.06f, 0.04f, 0.03f, 0.02f, 0.02f}}}},
    // A church bell's (its hum an octave down, its nominal an octave up), then a glass's
    {{{{0.5f, 1.f, 1.183f, 1.506f, 2.f, 2.514f, 2.662f, 3.011f},
       {0.15f, 0.25f, 0.12f, 0.12f, 0.2f, 0.06f, 0.05f, 0.05f}},
      {{1.f, 2.32f, 4.25f, 6.63f, 9.38f, 12.6f, 16.2f, 20.2f},
       {0.45f, 0.25f, 0.12f, 0.07f, 0.05f, 0.03f, 0.02f, 0.01f}}}},
    // An ideal membrane's (the zeros of Bessel's functions), then a timpani's (the air loading it near harmonic)
    {{{{1.f, 1.594f, 2.136f, 2.296f, 2.653f, 2.918f, 3.156f, 3.501f},
       {0.4f, 0.25f, 0.15f, 0.12f, 0.1f, 0.08f, 0.06f, 0.05f}},
      {{1.f, 1.5f, 1.74f, 1.98f, 2.27f, 2.44f, 2.89f, 3.32f}, {0.45f, 0.3f, 0.1f, 0.15f, 0.08f, 0.08f, 0.05f, 0.04f}}}},
}};

/// How much faster a mode decays per unit of its ratio above the fundamental
inline constexpr float kDamping = 0.3f;

/// The modes' input level. A mode takes in a pulse's area where a string takes its height, so struck by the same
/// pulse the modes come out far louder: this brings them down to about the string's level
inline constexpr float kInput = 1.f / 32.f;

/// sin and cos of @p x, 0 to π/2, by their Taylor series to x^9 / x^8 (relative error a few 1e-6 at π/2, far less
/// below): close enough near 0 that 1 − 2·sin²(ω/2), a low mode's cos ω, keeps it in tune
[[gnu::always_inline]] inline void sin_cos(Argon<float> x, Argon<float>& sine, Argon<float>& cosine) {
	const Argon<float> x2 = x * x;
	Argon<float> s{1.f / 362880.f};
	s = Argon<float>{-1.f / 5040.f}.MultiplyAdd(s, x2);
	s = Argon<float>{1.f / 120.f}.MultiplyAdd(s, x2);
	s = Argon<float>{-1.f / 6.f}.MultiplyAdd(s, x2);
	s = Argon<float>{1.f}.MultiplyAdd(s, x2);
	sine = s * x;
	Argon<float> c{1.f / 40320.f};
	c = Argon<float>{-1.f / 720.f}.MultiplyAdd(c, x2);
	c = Argon<float>{1.f / 24.f}.MultiplyAdd(c, x2);
	c = Argon<float>{-0.5f}.MultiplyAdd(c, x2);
	cosine = Argon<float>{1.f}.MultiplyAdd(c, x2);
}

} // namespace modal_internal

/// A modal resonator's coefficients: its @p family (BAR, BELL or DRUM), its fundamental's phase @p increment (UQ32 per
/// sample), @p damping (0 to 1, as decay_rate()), @p structure (0 to 1: the family's first structure to its second)
/// and where it's struck, @p position (0 to 0.5 of the way along it; 0 leaves the weights as they are), by an
/// excitation reaching @p bandwidth of the note's harmonics (0 if there's none this block: the weights go unused).
///
/// Struck at p, a mode at ratio r takes in |sin(π·r·p)| of its weight: nothing where it has a node. That's exact for
/// harmonic modes and near enough for a bar's, a bell's or a drum's. The weights are then made up, by as much as 8
/// times, to the power they had, so moving the position changes the tone and not much the level: the power of the
/// modes the excitation reaches, each mode's counted through a lowpass at the bandwidth (a soft strike's level is all
/// in its lowest modes, and it's those a position near the end takes out)
///
/// Works out the coefficients once per block, each block just continues with the decaying sine wave filters
[[gnu::always_inline]] inline ModalCoeffs modal_coeffs(Resonator family, uint32_t increment, float damping,
                                                       float structure, float position, float bandwidth) {
	using namespace modal_internal;
	const float blend = Argon<float>{structure}.Max(Argon<float>{0.f}).Min(Argon<float>{1.f}).GetLane<0>();
	const auto index = std::clamp<int32_t>(static_cast<int32_t>(family) - static_cast<int32_t>(Resonator::BAR), 0, 2);
	const Structure& from = kFamilies[index][0];
	const Structure& to = kFamilies[index][1];
	// A mode's half angle ω/2 per unit ratio, and its decay exponent per sample
	const float half_angle = static_cast<float>(increment) * (3.14159265f / 4294967296.f);
	const float rate = decay_rate(damping);
	const bool struck_along = position > 0.f;
	Argon<float> power{0.f};        // Σ weight², as they'd be struck at an end ...
	Argon<float> struck_power{0.f}; // ... and as they're struck at the position
	const float over_bandwidth = bandwidth > 0.f ? neon::reciprocal<2>(Argon<float>{bandwidth}).GetLane<0>() : 0.f;
	ModalCoeffs coeffs;
	for (size_t h = 0; h < 2; h++) {
		const Argon<float> r0 = Argon<float>::Load(&from.ratios[4 * h]);
		const Argon<float> ratios = r0.MultiplyAdd(Argon<float>::Load(&to.ratios[4 * h]) - r0, blend);
		const Argon<float> w0 = Argon<float>::Load(&from.weights[4 * h]);
		Argon<float> weights = w0.MultiplyAdd(Argon<float>::Load(&to.weights[4 * h]) - w0, blend) * kInput;
		if (struck_along) {
			// |sin(πx)|, x = r·p ≥ 0: x's fraction t, and sin(π·min(t, 1 − t)), its angle within sin_cos()'s 0 to π/2
			const Argon<float> x = ratios * position;
			const Argon<float> t = x - x.ConvertTo<int32_t>().ConvertTo<float>();
			Argon<float> node_sine;
			Argon<float> node_cosine;
			sin_cos(t.Min(Argon<float>{1.f} - t) * 3.14159265f, node_sine, node_cosine);
			// 1 / (1 + (ratio / bandwidth)²): how much of each mode the excitation reaches
			const Argon<float> over = ratios * over_bandwidth;
			const Argon<float> reached = neon::reciprocal<2>(Argon<float>{1.f}.MultiplyAdd(over, over));
			const Argon<float> counted = weights * reached;
			power = power.MultiplyAdd(counted, weights);
			weights = weights * node_sine;
			struck_power = struck_power.MultiplyAdd(counted * node_sine, weights);
		}
		const Argon<float> half = ratios * half_angle;
		Argon<float> sine;
		Argon<float> cosine;
		sin_cos(half.Min(Argon<float>{1.5707963f}), sine, cosine);
		// r = 2^(−rate·(1 + damping·(ratio − 1)))
		const Argon<float> r = fast_exp2(Argon<float>{1.f - kDamping}.MultiplyAdd(ratios, kDamping) * -rate);
		// cos ω = 1 − 2·sin²(ω/2), sin ω = 2·sin(ω/2)·cos(ω/2)
		const Argon<float> cos_w = Argon<float>{1.f}.MultiplySubtract(sine + sine, sine);
		const Argon<float> sin_w = (sine + sine) * cosine;
		// Modes past 0.45 of the sample rate (ω/2 past 0.45π/2) are left out: all three coefficients 0
		const auto heard = half < Argon<float>{0.45f * 3.14159265f};
		const Argon<float> none{0.f};
		coeffs.a1[h] = heard.Select((r + r) * cos_w, none);
		coeffs.minus_a2[h] = heard.Select(-(r * r), none);
		coeffs.b[h] = heard.Select(sin_w * weights, none);
	}
	if (struck_along) {
		// √(power / struck power), at most 8: power·(1/√power)·(1/√struck power), with no divide
		ArgonHalf<float> sums = power.GetLow().PairwiseAdd(power.GetHigh());
		sums = sums.PairwiseAdd(struck_power.GetLow().PairwiseAdd(struck_power.GetHigh())); // [power, struck]
		Argon<float> both{sums, sums}; // (not const: GetLane() needs it so)
		Argon<float> roots = neon::reciprocal_sqrt<2>(both.Max(Argon<float>{1e-12f})); // 1/√power, 1/√struck
		const float makeup = Argon<float>{both.GetLane<0>() * roots.GetLane<0>() * roots.GetLane<1>()}
		                         .Min(Argon<float>{8.f})
		                         .GetLane<0>();
		coeffs.b[0] = coeffs.b[0] * makeup;
		coeffs.b[1] = coeffs.b[1] * makeup;
	}
	return coeffs;
}

/// The modes, @p n samples into @p out (Q31), with @p input (floats, gain applied, if kInput) striking them. Returns
/// the loudest output sample, full scale 1.
///
/// A sample at a time: each half's chain waits on its multiply-accumulate every sample, so the two halves interleave.
/// (Two samples at a time from the two before, which halves the waits, measured slower: its extra coefficients don't
/// fit in NEON's registers alongside the state, and come back from memory every loop)
template <bool kInput, bool kAdd>
[[gnu::noinline]] float render_modal(int32_t* out, int32_t n, const float* input, const ModalCoeffs& coeffs,
                                     ResonatorState& state) {
	Argon<float> y1a = Argon<float>::Load(&state.modes[0]);
	Argon<float> y1b = Argon<float>::Load(&state.modes[4]);
	Argon<float> y2a = Argon<float>::Load(&state.previous[0]);
	Argon<float> y2b = Argon<float>::Load(&state.previous[4]);
	const Argon<float> a1a = coeffs.a1[0];
	const Argon<float> a1b = coeffs.a1[1];
	const Argon<float> ma2a = coeffs.minus_a2[0];
	const Argon<float> ma2b = coeffs.minus_a2[1];
	const Argon<float> ba = coeffs.b[0];
	const Argon<float> bb = coeffs.b[1];

	// One sample, @p x its input: the modes moved on, and the sample before's sum in a vector still to be added
	// across. (The sample before's: added as the modes start their next sample, it's long since ready, where the one
	// just worked out would hold the A9 up. So the output is a sample late, as the complex engine's is)
	const auto step = [&](auto x) __attribute__((always_inline)) {
		Argon<float> ya = ma2a * y2a;
		Argon<float> yb = ma2b * y2b;
		const Argon<float> before = y1a + y1b;
		if constexpr (kInput) {
			// (Into a sum of their own, kept off the chain from the last sample; Multiply() by lane, where operator*
			// would duplicate the lane into a vector first)
			ya = ya + ba.Multiply(x);
			yb = yb + bb.Multiply(x);
		}
		ya = ya.MultiplyAdd(a1a, y1a);
		yb = yb.MultiplyAdd(a1b, y1b);
		y2a = y1a;
		y2b = y1b;
		y1a = ya;
		y1b = yb;
		return before;
	};
	// Each of four vectors' sums across its lanes, four at once
	const auto across = [](Argon<float> s0, Argon<float> s1, Argon<float> s2, Argon<float> s3)
	                        __attribute__((always_inline)) {
		                        const ArgonHalf<float> p0 = s0.GetLow().PairwiseAdd(s0.GetHigh());
		                        const ArgonHalf<float> p1 = s1.GetLow().PairwiseAdd(s1.GetHigh());
		                        const ArgonHalf<float> p2 = s2.GetLow().PairwiseAdd(s2.GetHigh());
		                        const ArgonHalf<float> p3 = s3.GetLow().PairwiseAdd(s3.GetHigh());
		                        return Argon<float>{p0.PairwiseAdd(p1), p2.PairwiseAdd(p3)};
	                        };

	Argon<float> loudest{0.f};
	const int32_t vectors = n >> 2;
	for (int32_t v = 0; v < vectors; v++) {
		Argon<float> x{0.f};
		if constexpr (kInput) {
			x = Argon<float>::Load(input + (4 * v));
		}
		const Argon<float> s0 = step(x.GetLane<0>());
		const Argon<float> s1 = step(x.GetLane<1>());
		const Argon<float> s2 = step(x.GetLane<2>());
		const Argon<float> s3 = step(x.GetLane<3>());
		const Argon<float> sums = across(s0, s1, s2, s3);
		Argon<int32_t> sample = sums.ConvertTo<int32_t, 31>(); // saturates
		if constexpr (kAdd) {
			sample = Argon<int32_t>::Load(out + (4 * v)).AddSaturate(sample);
		}
		sample.StoreTo(out + (4 * v));
		loudest = loudest.Max(sums.Absolute());
	}
	// The last few, one at a time: the modes must move on by exactly the block
	for (int32_t i = 4 * vectors; i < n; i++) {
		Argon<float> x{kInput ? input[i] : 0.f};
		const Argon<float> s = step(x.GetLane<0>());
		const Argon<float> total = across(s, s, s, s); // the sum in every lane
		Argon<int32_t> sample = total.ConvertTo<int32_t, 31>();
		if constexpr (kAdd) {
			sample = Argon<int32_t>{out[i]}.AddSaturate(sample);
		}
		out[i] = sample.GetLane<0>();
		loudest = loudest.Max(total.Absolute());
	}
	y1a.StoreTo(&state.modes[0]);
	y1b.StoreTo(&state.modes[4]);
	y2a.StoreTo(&state.previous[0]);
	y2b.StoreTo(&state.previous[4]);
	ArgonHalf<float> l2 = loudest.GetLow().PairwiseMax(loudest.GetHigh());
	l2 = l2.PairwiseMax(l2);
	return l2.GetLane<0>();
}

} // namespace deluge::dsp::fixed::physical
