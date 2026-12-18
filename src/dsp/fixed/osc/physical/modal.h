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
#include "dsp/core/neon_estimates.h"
#include "dsp/fixed/osc/physical/common.h"
#include "dsp/fixed/osc/physical/state.h"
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
	std::array<Argon<float>, 2> b{Argon<float>{0.f}, Argon<float>{0.f}}; ///< Read only by the input specialization
};

namespace modal_internal {

/// A set of mode ratios to the fundamental, their weights, and how much faster a mode decays per unit of its ratio
/// above the fundamental (the slope: steep, and the upper modes are a short clang at the strike)
struct Structure {
	std::array<float, kNumModes> ratios;
	std::array<float, kNumModes> weights;
	float damping;
};
/// Each modal family's two structures for blending from the first (0) to the second (1)
// clang-format off
inline constexpr std::array<std::array<Structure, 2>, 3> kFamilies{{
    // A free bar's, then a marimba bar's (tuned 1 : 4 : 10)
    {{
        {.ratios  = {1.f,   2.756f, 5.404f, 8.933f, 13.344f, 18.638f, 24.814f, 31.870f},
         .weights = {0.45f, 0.22f,  0.12f,  0.08f,  0.05f,   0.04f,   0.02f,   0.02f},
         .damping = 0.4f},
        {.ratios  = {1.f,  4.f,  10.f, 17.f,  23.5f, 30.f,  37.f,  44.f},
         .weights = {0.5f, 0.2f, 0.1f, 0.06f, 0.04f, 0.03f, 0.02f, 0.02f},
         .damping = 0.6f},
    }},
    // Super arbitrary, first one is meant to be like a church bell and second like a glass one.
	// making the church bell not give organ took a bunch of tweaks, dunno if it's at all realistic
    // now but it sounds good!
    {{
        {.ratios  = {0.5f,  1.f,  1.004f, 1.183f, 2.f,  2.514f, 8.2f,  3.2f},
         .weights = {0.15f, 0.2f, 0.15f,  0.12f,  0.2f, 0.06f,  0.03f, 0.05f},
         .damping = 1.2f},
        {.ratios  = {1.f,   2.32f, 4.25f, 6.63f, 9.38f, 12.6f, 16.2f, 20.2f},
         .weights = {0.45f, 0.25f, 0.12f, 0.07f, 0.05f, 0.03f, 0.02f, 0.01f},
         .damping = 0.3f},
    }},
    // An ideal membrane's (the zeros of Bessel's functions), then a timpani's (the air loading it near harmonic)
    {{
        {.ratios  = {1.f,  1.594f, 2.136f, 2.296f, 2.653f, 2.918f, 3.156f, 3.501f},
         .weights = {0.4f, 0.25f,  0.2f,  0.18f,  0.1f,   0.08f,  0.06f,  0.05f},
         .damping = 5.f},
        {.ratios  = {1.f,   1.5f, 1.74f, 1.98f, 2.27f, 2.44f, 2.89f, 3.32f},
         .weights = {0.45f, 0.3f, 0.1f,  0.15f, 0.12f, 0.12f, 0.05f, 0.04f},
         .damping = 4.f},
    }},
}};
// clang-format on

/// Whether every mode of every structure decays: one under the fundamental decays slower the steeper the slope (a
/// bell's hum rings on), and at 1 + slope·(ratio − 1) ≤ 0 it would grow instead
consteval bool every_mode_decays() {
	for (const auto& family : kFamilies) {
		for (const Structure& structure : family) {
			for (const float ratio : structure.ratios) {
				if (1.f + (structure.damping * (ratio - 1.f)) <= 0.f) {
					return false;
				}
			}
		}
	}
	return true;
}
static_assert(every_mode_decays(), "a slope too steep for a mode under the fundamental: it would grow");

/// How far sharp a family starts when struck or plucked, as a fraction of its pitch, for each family in kFamilies'
/// order. A drum's head is stretched by the strike, which raises its pitch, and settles back as it dies away
/// (part.cpp's stretched_increment()). Starting values, to be tuned by ear
inline constexpr std::array<float, 3> kPitchDrop{0.f, 0.f, 0.12f};

/// The head's energy (part.cpp's modal_stretch(): its modes' amplitude² times their ratio², full scale 1) at which
/// it's stretched kPitchDrop: the default drum's strike, at timbre 0 and the default osc volume. Twice it stretches
/// it a third further, and however much more, never past twice kPitchDrop
inline constexpr float kStretchEnergy = 1.25e-4f;

/// The modes' input level. A mode takes in a pulse's area where a string takes its height, so struck by the same
/// pulse the modes come out far louder: this brings them down to about the string's level. (Not kInput: the input
/// templates' flag is named that, and would hide it)
inline constexpr float kInputLevel = 1.f / 32.f;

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

struct Recurrence {
	Argon<float> a1;
	Argon<float> minus_a2;
	Argon<float> sine;
};

[[gnu::always_inline]] inline Recurrence modal_recurrence(Argon<float> ratios, float half_angle, float rate,
                                                          float damping) {
	const Argon<float> half = ratios * half_angle;
	Argon<float> sine;
	Argon<float> cosine;
	sin_cos(half.Min(Argon<float>{1.5707963f}), sine, cosine);
	// r = 2^(−rate·(1 + damping·(ratio − 1)))
	const Argon<float> r = fast_exp2(Argon<float>{1.f - damping}.MultiplyAdd(ratios, damping) * -rate);
	// cos ω = 1 − 2·sin²(ω/2), sin ω = 2·sin(ω/2)·cos(ω/2)
	const Argon<float> cos_w = Argon<float>{1.f}.MultiplySubtract(sine + sine, sine);
	const Argon<float> sin_w = (sine + sine) * cosine;
	const auto heard = half < Argon<float>{0.45f * 3.14159265f};
	const Argon<float> none{0.f};
	return {
	    .a1 = heard.Select((r + r) * cos_w, none),
	    .minus_a2 = heard.Select(-(r * r), none),
	    .sine = heard.Select(sin_w, none),
	};
}

[[gnu::always_inline]] inline Argon<float> modal_input_weights(Argon<float> ratios, Argon<float> weights,
                                                               float position, float over_bandwidth,
                                                               Argon<float>& power, Argon<float>& struck_power) {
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
	return weights;
}

[[gnu::always_inline]] inline Argon<float> modal_sine(Argon<float> ratios, float half_angle) {
	const Argon<float> half = ratios * half_angle;
	Argon<float> sine;
	Argon<float> cosine;
	sin_cos(half.Min(Argon<float>{1.5707963f}), sine, cosine);
	const Argon<float> sin_w = (sine + sine) * cosine;
	return (half < Argon<float>{0.45f * 3.14159265f}).Select(sin_w, Argon<float>{0.f});
}

[[gnu::always_inline]] inline std::array<Argon<float>, 2>
modal_input_coeffs(Resonator family, uint32_t increment, float structure, float position, float bandwidth) {
	const float blend = Argon<float>{structure}.Min(Argon<float>{1.f}).GetLane<0>();
	const auto index = std::clamp<int32_t>(static_cast<int32_t>(family) - static_cast<int32_t>(Resonator::BAR), 0, 2);
	const Structure& from = kFamilies[index][0];
	const Structure& to = kFamilies[index][1];
	const float half_angle = static_cast<float>(increment) * (3.14159265f / 4294967296.f);
	const float over_bandwidth =
	    position > 0.f && bandwidth > 0.f ? neon::reciprocal<2>(Argon<float>{bandwidth}).GetLane<0>() : 0.f;
	Argon<float> power{0.f};
	Argon<float> struck_power{0.f};
	std::array<Argon<float>, 2> b;
	for (size_t h = 0; h < 2; h++) {
		const Argon<float> r0 = Argon<float>::Load(&from.ratios[4 * h]);
		const Argon<float> ratios = r0.MultiplyAdd(Argon<float>::Load(&to.ratios[4 * h]) - r0, blend);
		const Argon<float> w0 = Argon<float>::Load(&from.weights[4 * h]);
		Argon<float> weights = w0.MultiplyAdd(Argon<float>::Load(&to.weights[4 * h]) - w0, blend) * kInputLevel;
		if (position > 0.f) {
			weights = modal_input_weights(ratios, weights, position, over_bandwidth, power, struck_power);
		}
		b[h] = modal_sine(ratios, half_angle) * weights;
	}
	if (position > 0.f) {
		// √(power / struck power), at most 8: power·(1/√power)·(1/√struck power), with no divide
		ArgonHalf<float> sums = power.GetLow().PairwiseAdd(power.GetHigh());
		sums = sums.PairwiseAdd(struck_power.GetLow().PairwiseAdd(struck_power.GetHigh())); // [power, struck]
		Argon<float> both{sums, sums};
		Argon<float> roots = neon::reciprocal_sqrt<2>(both.Max(Argon<float>{1e-12f}));
		const float makeup = Argon<float>{both.GetLane<0>() * roots.GetLane<0>() * roots.GetLane<1>()}
		                         .Min(Argon<float>{8.f})
		                         .GetLane<0>();
		b[0] = b[0] * makeup;
		b[1] = b[1] * makeup;
	}
	return b;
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
template <bool kInput>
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
	const float slope = from.damping + ((to.damping - from.damping) * blend); // the upper modes' decay, blended too
	[[maybe_unused]] Argon<float> power{0.f};        // Σ weight², as they'd be struck at an end ...
	[[maybe_unused]] Argon<float> struck_power{0.f}; // ... and as they're struck at the position
	[[maybe_unused]] float over_bandwidth = 0.f;
	if constexpr (kInput) {
		if (position > 0.f && bandwidth > 0.f) {
			over_bandwidth = neon::reciprocal<2>(Argon<float>{bandwidth}).GetLane<0>();
		}
	}
	ModalCoeffs coeffs;
	for (size_t h = 0; h < 2; h++) {
		const Argon<float> r0 = Argon<float>::Load(&from.ratios[4 * h]);
		const Argon<float> ratios = r0.MultiplyAdd(Argon<float>::Load(&to.ratios[4 * h]) - r0, blend);
		[[maybe_unused]] Argon<float> weights{0.f};
		if constexpr (kInput) {
			const Argon<float> w0 = Argon<float>::Load(&from.weights[4 * h]);
			weights = w0.MultiplyAdd(Argon<float>::Load(&to.weights[4 * h]) - w0, blend) * kInputLevel;
			if (position > 0.f) {
				weights = modal_input_weights(ratios, weights, position, over_bandwidth, power, struck_power);
			}
		}
		const Recurrence recurrence = modal_recurrence(ratios, half_angle, rate, slope);
		coeffs.a1[h] = recurrence.a1;
		coeffs.minus_a2[h] = recurrence.minus_a2;
		if constexpr (kInput) {
			coeffs.b[h] = recurrence.sine * weights;
		}
	}
	if constexpr (kInput) {
		if (position > 0.f) {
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
	Argon<float> ba{0.f};
	Argon<float> bb{0.f};
	if constexpr (kInput) {
		ba = coeffs.b[0];
		bb = coeffs.b[1];
	}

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
