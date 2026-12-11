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
/// The structure param moves the modes' ratios from harmonic (a string's, 0) through a free bar's (0.5) to a bell's
/// (1), their weights with them. Higher modes die away faster.
namespace deluge::dsp::fixed::physical {

/// A modal resonator's settings for a block (modal_coeffs()): each a vector of four modes, for each half of the eight
struct ModalCoeffs {
	std::array<Argon<float>, 2> a1;
	std::array<Argon<float>, 2> minus_a2;
	std::array<Argon<float>, 2> b;
};

namespace modal_internal {

/// Each structure's mode ratios to the fundamental, then their weights: harmonic, a free bar's, a bell's (its hum an
/// octave down, its nominal an octave up)
struct Structure {
	std::array<float, kNumModes> ratios;
	std::array<float, kNumModes> weights;
};
inline constexpr std::array<Structure, 3> kStructures{{
    {{1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 7.f, 8.f}, {0.32f, 0.2f, 0.14f, 0.1f, 0.08f, 0.06f, 0.05f, 0.05f}},
    {{1.f, 2.756f, 5.404f, 8.933f, 13.344f, 18.638f, 24.814f, 31.870f},
     {0.45f, 0.22f, 0.12f, 0.08f, 0.05f, 0.04f, 0.02f, 0.02f}},
    {{0.5f, 1.f, 1.183f, 1.506f, 2.f, 2.514f, 2.662f, 3.011f}, {0.15f, 0.25f, 0.12f, 0.12f, 0.2f, 0.06f, 0.05f, 0.05f}},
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

/// A modal resonator's coefficients: its fundamental's phase @p increment (UQ32 per sample), @p damping (0 to 1, as
/// decay_rate()) and @p structure (0 harmonic, 0.5 bar, 1 bell)
[[gnu::always_inline]] inline ModalCoeffs modal_coeffs(uint32_t increment, float damping, float structure) {
	using namespace modal_internal;
	structure = Argon<float>{structure}.Max(Argon<float>{0.f}).Min(Argon<float>{1.f}).GetLane<0>() * 2.f;
	const bool upper = structure > 1.f;
	const float blend = upper ? structure - 1.f : structure;
	const Structure& from = kStructures[upper ? 1 : 0]; // harmonic to bar, or bar to bell
	const Structure& to = kStructures[upper ? 2 : 1];
	// A mode's half angle ω/2 per unit ratio, and its decay exponent per sample
	const float half_angle = static_cast<float>(increment) * (3.14159265f / 4294967296.f);
	const float rate = decay_rate(damping);
	ModalCoeffs coeffs;
	for (size_t h = 0; h < 2; h++) {
		const Argon<float> r0 = Argon<float>::Load(&from.ratios[4 * h]);
		const Argon<float> ratios = r0.MultiplyAdd(Argon<float>::Load(&to.ratios[4 * h]) - r0, blend);
		const Argon<float> w0 = Argon<float>::Load(&from.weights[4 * h]);
		const Argon<float> weights = w0.MultiplyAdd(Argon<float>::Load(&to.weights[4 * h]) - w0, blend) * kInput;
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
