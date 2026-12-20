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
/// Each family (Resonator's BAR, BELL, DRUM) has one set of modes, and the structure param bends all of them at once
/// (a bar undercut, a bell retuned from minor to major, a kettle's air on a drum's head), each evenly in pitch, so
/// every shape between the ends is the same object a little further along: no mode wanders off on its own or passes
/// another. The weights and the decay slope blend from structure 0's to 1's. Higher modes die away faster.
namespace deluge::dsp::fixed::physical {

/// A modal resonator's coefficients for a block (modal_coeffs()): a1, −a2 and b for each mode.
///
/// Each mode rings by y[n] = a1·y[n−1] − a2·y[n−2] + b·x[n], where a1 = 2r·cos ω, a2 = r² and b = weight·sin ω. The
/// eight modes sit in two vectors: [0] holds modes 0–3 and [1] holds modes 4–7.
struct ModalCoeffs {
	std::array<Argon<float>, 2> a1;
	std::array<Argon<float>, 2> minus_a2;
	std::array<Argon<float>, 2> b{Argon<float>{0.f}, Argon<float>{0.f}}; ///< Read only by the input specialization
};

namespace modal_internal {

using Modes = std::array<float, kNumModes>;

/// log2 @p x, for x > 0, at compile time (std::log2 isn't constexpr everywhere): x's octave, and the rest by
/// ln m = 2·atanh((m − 1)/(m + 1)), m in [1, 2), whose series is down to 1e-19 by its 20th term
consteval float log2_of(double x) {
	int32_t octave = 0;
	while (x >= 2.) {
		x /= 2.;
		octave++;
	}
	while (x < 1.) {
		x *= 2.;
		octave--;
	}
	const double t = (x - 1.) / (x + 1.);
	double sum = 0.;
	double term = t;
	for (int32_t k = 1; k < 40; k += 2) {
		sum += term / k;
		term *= t * t;
	}
	return static_cast<float>(octave + (2. * sum / 0.69314718055994530942));
}

/// How far each of @p ratios moves by structure 1, in octaves, raised to @p power: a bar undercut deeper spreads its
/// upper modes, the further up the further. (Not for anything with consonant partials: every interval widens by the
/// power, so an octave passes through every interval up to its new width)
consteval Modes power_bend(const Modes& ratios, float power) {
	Modes shifts{};
	for (size_t m = 0; m < kNumModes; m++) {
		shifts[m] = (power - 1.f) * log2_of(ratios[m]);
	}
	return shifts;
}

/// How far each of @p ratios moves by structure 1, in octaves, to land on @p to: a bellfounder's retuning, partial by
/// partial, those left where they are not moving at all
consteval Modes retuned(const Modes& ratios, const Modes& to) {
	Modes shifts{};
	for (size_t m = 0; m < kNumModes; m++) {
		shifts[m] = log2_of(to[m]) - log2_of(ratios[m]);
	}
	return shifts;
}

/// How far each mode moves by structure 1, in octaves, with every mode but the fundamental (the first) lowered by
/// @p lowered of its pitch: a kettle's air, squeezed only by the head's fundamental, stiffens that one mode against
/// the rest
consteval Modes air_loaded(float lowered) {
	Modes shifts{};
	for (size_t m = 1; m < kNumModes; m++) {
		shifts[m] = log2_of(1. - lowered);
	}
	return shifts;
}

/// A modal family: its modes' ratios to the fundamental at structure 0, low to high, and how far each has moved by
/// structure 1, in octaves (each moves there evenly in pitch). Then the weights at structure 0 and at 1, and the
/// slope at each (how much faster a mode decays per unit of its ratio above the fundamental: steep, and the upper modes
/// are a short clang at the strike), blended between
struct Family {
	Modes ratios;
	Modes shifts;
	std::array<Modes, 2> weights;
	std::array<float, 2> damping;
};

/// A free bar's modes (their wavenumbers squared, (2n + 1)² near enough); undercut into a marimba's they're raised to
/// a power, the one that tunes its second mode to 4: its third lands on 10, the 1 : 4 : 10 a marimba's tuned to
inline constexpr Modes kFreeBar{1.f, 2.756f, 5.404f, 8.933f, 13.344f, 18.638f, 24.814f, 31.870f};
inline constexpr float kMarimbaPower = 2.f / log2_of(2.756);

/// A minor-third church bell's modes: hum, a beating prime doublet, tierce (a minor third, 25 cents flat), nominal,
/// tenth, minor thirteenth (16/5) and an 8.2 out of tune with everything. Retuned into a major-third bell (to tune by
/// ear), the tierce goes to a major third and the thirteenth to a major one (10/3), the tierce still 25 cents flat:
/// the rest stay put. (Not to whole-number ratios: 0.5, 1, 2, 3, 4 and 8, all harmonics of the hum, are an organ's
/// stops)
inline constexpr Modes kChurchBell{0.5f, 1.f, 1.004f, 1.183f, 2.f, 2.514f, 3.2f, 8.2f};
inline constexpr Modes kMajorBell{0.5f, 1.f, 1.004f, 1.25f * (1.183f / 1.2f), 2.f, 2.514f, 10.f / 3.f, 8.2f};

/// An ideal membrane's lowest eight modes, the Bessel zeros j(m,k) over j(0,1): (0,1), (1,1), (2,1), (0,2), (3,1),
/// (1,2), (4,1), (2,2). On a kettle the air lowers all but the fundamental by kAirLoading, which takes (1,1) to 1.5 and
/// the other (m,1) to about 2, 2.5 and 3: a timpani's near-harmonic series
inline constexpr Modes kMembrane{1.f, 1.594f, 2.136f, 2.296f, 2.653f, 2.918f, 3.156f, 3.501f};
inline constexpr float kAirLoading = 1.f - (1.5f / 1.594f);

// clang-format off
inline constexpr std::array<Family, 3> kFamilies{
    {
        // A free bar to a marimba's (at 1: 1, 4, 10.0, 20.0, 34.6, 54.6, 80.8, 113.7)
        {
            .ratios = kFreeBar,
            .shifts = power_bend(kFreeBar, kMarimbaPower),
            .weights = {
                {
                    {0.45f, 0.22f, 0.12f, 0.08f, 0.05f, 0.04f, 0.02f, 0.02f},
                    {0.5f, 0.2f, 0.1f, 0.06f, 0.04f, 0.03f, 0.02f, 0.02f}
                }
            },
            .damping = {0.4f, 0.6f}
        },
        // A minor-third church bell to a major-third one. Making the church bell not sound like an organ took a bunch of
        // tweaks; dunno if it's at all realistic, but it sounds good. The major bell's character is its third, louder, and
        // its longer ring (the shallower slope)
        {
            .ratios = kChurchBell,
            .shifts = retuned(kChurchBell, kMajorBell),
            .weights = {
                {
                    {0.15f, 0.2f, 0.15f, 0.12f, 0.2f, 0.06f, 0.05f, 0.03f},
                    {0.12f, 0.25f, 0.15f, 0.15f, 0.2f, 0.08f, 0.06f, 0.03f}
                }
            },
            .damping = {1.2f, 0.3f}
        },
        // A membrane to a timpani's (at 1: 1, 1.5, 2.01, 2.16, 2.50, 2.75, 2.97, 3.29). The timpani's (m,2) modes, at
        // 2.16, 2.75 and 3.29, are faint
        {
            .ratios = kMembrane,
            .shifts = air_loaded(kAirLoading),
            .weights = {
                {
                    {0.4f, 0.25f, 0.2f, 0.18f, 0.1f, 0.08f, 0.06f, 0.05f},
                    {0.45f, 0.3f, 0.15f, 0.03f, 0.12f, 0.02f, 0.05f, 0.04f}
                }
            },
            .damping = {8.f, 1.5f}
        },
    }};
// clang-format on

/// Whether every family's modes are in order, low to high, at structure 0 and at 1. Each moves evenly in pitch
/// between, so in order at both ends they're in order all the way: none passes another. (Every mode decaying at every
/// structure is physical_modal_spec's to check)
consteval bool modes_stay_in_order() {
	for (const auto& family : kFamilies) {
		for (size_t m = 1; m < kNumModes; m++) {
			const float below = log2_of(family.ratios[m - 1]);
			const float above = log2_of(family.ratios[m]);
			if (above <= below || above + family.shifts[m] <= below + family.shifts[m - 1]) {
				return false;
			}
		}
	}
	return true;
}
static_assert(modes_stay_in_order(), "a family's modes out of order, or bent past each other");

/// @p family's entry in kFamilies
[[gnu::always_inline]] inline const Family& family_of(Resonator family) {
	return kFamilies[std::clamp<int32_t>(static_cast<int32_t>(family) - static_cast<int32_t>(Resonator::BAR), 0, 2)];
}

/// How far from structure 0's to 1's @p structure is, 0 to 1
[[gnu::always_inline]] inline float structure_blend(float structure) {
	return clamp_lane(structure, 0.f, 1.f);
}

/// @p family's mode ratios at @p structure: each its ratio at 0 times 2^(blend · its shift). Worked out only when the
/// structure changes (part.cpp's cached_modal_coeffs() keeps them), as the pitch moves on every block
[[gnu::always_inline]] inline std::array<Argon<float>, 2> modal_ratios(Resonator family, float structure) {
	const Family& modes = family_of(family);
	const float blend = structure_blend(structure);
	std::array<Argon<float>, 2> ratios;
	for (size_t h = 0; h < 2; h++) {
		ratios[h] =
		    Argon<float>::Load(&modes.ratios[4 * h]) * fast_exp2(Argon<float>::Load(&modes.shifts[4 * h]) * blend);
	}
	return ratios;
}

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

/// The fundamental's half angle, ω/2 per sample, for its phase @p increment (UQ32 per sample). A mode's is this times
/// its ratio.
[[gnu::always_inline]] inline float modal_half_angle(uint32_t increment) {
	return static_cast<float>(increment) * (3.14159265f / 4294967296.f);
}

/// The sine and cosine of four modes' half angles, ω/2 per sample, and which of the modes are heard: what
/// modal_angle() works out.
struct ModeAngle {
	Argon<float> sine;
	Argon<float> cosine;
	/// True for a mode below 0.45 of the sample rate. The rest are silenced.
	decltype(Argon<float>{} < Argon<float>{}) heard;
};

/// Work out sin and cos of four modes' half angles, and which of the modes are heard.
///
/// @param ratios The four modes' ratios to the fundamental.
/// @param half_angle The fundamental's half angle, ω/2 per sample.
///
/// The half angle given to sin_cos() is held to π/2, Nyquist.
///
/// A mode whose half angle is 0.45π or more is not heard. That is a mode at 0.45 of the sample rate or above, 0.9 of
/// Nyquist. Such a mode is silenced: modal_recurrence() sets its a1, −a2 and sin ω to 0, and modal_sine() its sin ω.
[[gnu::always_inline]] inline ModeAngle modal_angle(Argon<float> ratios, float half_angle) {
	const Argon<float> half = ratios * half_angle;
	Argon<float> sine;
	Argon<float> cosine;
	sin_cos(half.Min(Argon<float>{1.5707963f}), sine, cosine);
	return {.sine = sine, .cosine = cosine, .heard = half < Argon<float>{0.45f * 3.14159265f}};
}

/// Four modes' recurrence coefficients (modal_recurrence()): a1, −a2, and sin ω, which the weights scale into b.
struct Recurrence {
	Argon<float> a1;
	Argon<float> minus_a2;
	Argon<float> sine;
};

/// Work out four modes' recurrence coefficients, and silence the modes too high to play.
///
/// @param ratios The four modes' ratios to the fundamental.
/// @param half_angle The fundamental's half angle, ω/2 per sample.
/// @param rate The fundamental's decay exponent per sample (decay_rate()).
/// @param damping How much faster a mode decays per unit of its ratio above the fundamental: the family's slope.
///
/// Each mode's r is 2^(−rate·(1 + damping·(ratio − 1))). cos ω and sin ω come from sin and cos of ω/2, which keeps a
/// low mode in tune (sin_cos()).
///
/// A mode that modal_angle() marks as not heard is silenced: its a1, −a2 and sin ω are 0.
[[gnu::always_inline]] inline Recurrence modal_recurrence(Argon<float> ratios, float half_angle, float rate,
                                                          float damping) {
	const ModeAngle angle = modal_angle(ratios, half_angle);
	const Argon<float> sine = angle.sine;
	// r = 2^(−rate·(1 + damping·(ratio − 1)))
	const Argon<float> r = fast_exp2(Argon<float>{1.f - damping}.MultiplyAdd(ratios, damping) * -rate);
	// cos ω = 1 − 2·sin²(ω/2), sin ω = 2·sin(ω/2)·cos(ω/2)
	const Argon<float> cos_w = Argon<float>{1.f}.MultiplySubtract(sine + sine, sine);
	const Argon<float> sin_w = (sine + sine) * angle.cosine;
	const Argon<float> none{0.f};
	return {
	    .a1 = angle.heard.Select((r + r) * cos_w, none),
	    .minus_a2 = angle.heard.Select(-(r * r), none),
	    .sine = angle.heard.Select(sin_w, none),
	};
}

/// Weight four modes by where they're struck, and add their power before and after to the make-up's sums.
///
/// Struck at @p position, a mode at ratio r takes in |sin(π·r·p)| of its weight: nothing where it has a node. Returns
/// @p weights times that.
///
/// @param ratios The four modes' ratios to the fundamental.
/// @param weights Their weights as struck at an end.
/// @param position Where they're struck, 0 to 0.5 of the way along.
/// @param over_bandwidth 1 / the excitation's bandwidth in harmonics, or 0 for none.
/// @param power Adds each mode's reached · weight²: its power as struck at an end.
/// @param struck_power Adds each mode's reached · (weight · |sin(π·r·p)|)²: its power as struck at @p position.
///
/// reached is 1 / (1 + (r · over_bandwidth)²): how much of the mode the excitation reaches, a lowpass at the bandwidth.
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

/// sin ω for four modes at @p ratios, @p half_angle being the fundamental's ω/2 per sample. 0 for a mode that
/// modal_recurrence() silences, at 0.45 of the sample rate or above. It is modal_recurrence()'s sin ω, for when the
/// input coefficients are redone without the recurrence.
[[gnu::always_inline]] inline Argon<float> modal_sine(Argon<float> ratios, float half_angle) {
	const ModeAngle angle = modal_angle(ratios, half_angle);
	const Argon<float> sin_w = (angle.sine + angle.sine) * angle.cosine;
	return angle.heard.Select(sin_w, Argon<float>{0.f});
}

/// Work out the modes' input coefficients, b in modal_coeffs(): each mode's sin ω times its weight, struck at a
/// position and made up.
///
/// @param family The modes' family: BAR, BELL or DRUM.
/// @param ratios The modes' ratios to the fundamental, modal_ratios() at @p structure.
/// @param sine The modes' sin ω, modal_recurrence()'s or modal_sine()'s.
/// @param structure How far the weights are blended from structure 0's to 1's, 0 to 1.
/// @param position Where the modes are struck, 0 to 0.5 of the way along. 0 leaves the weights as they are.
/// @param bandwidth How many of the note's harmonics the excitation reaches, or 0 for none.
///
/// Struck at p, a mode at ratio r takes in |sin(π·r·p)| of its weight: nothing where it has a node
/// (modal_input_weights()). That's exact for harmonic modes and near enough for a bar's, a bell's or a drum's.
///
/// The weights are then made up to the power they had, by as much as 8 times. So moving the position changes the tone
/// and not much the level. The power counted is that of the modes the excitation reaches, each mode's through a lowpass
/// at the bandwidth. A soft strike's level is all in its lowest modes, and a position near the end takes those out.
[[gnu::always_inline]] inline std::array<Argon<float>, 2>
modal_input_coeffs(Resonator family, const std::array<Argon<float>, 2>& ratios, const std::array<Argon<float>, 2>& sine,
                   float structure, float position, float bandwidth) {
	const Family& modes = family_of(family);
	const float blend = structure_blend(structure);
	const float over_bandwidth = position > 0.f && bandwidth > 0.f ? reciprocal_lane(bandwidth) : 0.f;
	Argon<float> power{0.f};        // Σ reached · weight², as they'd be struck at an end ...
	Argon<float> struck_power{0.f}; // ... and as they're struck at the position
	std::array<Argon<float>, 2> b;
	for (size_t h = 0; h < 2; h++) {
		const Argon<float> w0 = Argon<float>::Load(&modes.weights[0][4 * h]);
		Argon<float> weights = w0.MultiplyAdd(Argon<float>::Load(&modes.weights[1][4 * h]) - w0, blend) * kInputLevel;
		if (position > 0.f) {
			weights = modal_input_weights(ratios[h], weights, position, over_bandwidth, power, struck_power);
		}
		b[h] = sine[h] * weights;
	}
	if (position > 0.f) {
		// √(power / struck power), at most 8: power·(1/√power)·(1/√struck power), with no divide
		ArgonHalf<float> sums = power.GetLow().PairwiseAdd(power.GetHigh());
		sums = sums.PairwiseAdd(struck_power.GetLow().PairwiseAdd(struck_power.GetHigh())); // [power, struck]
		Argon<float> both{sums, sums}; // (not const: GetLane() needs it so)
		Argon<float> roots = neon::reciprocal_sqrt<2>(both.Max(Argon<float>{1e-12f})); // 1/√power, 1/√struck
		const float makeup = Argon<float>{both.GetLane<0>() * roots.GetLane<0>() * roots.GetLane<1>()}
		                         .Min(Argon<float>{8.f})
		                         .GetLane<0>();
		b[0] = b[0] * makeup;
		b[1] = b[1] * makeup;
	}
	return b;
}

/// The modes' input coefficients for @p family at @p structure, its modes at @p ratios (modal_ratios() there) and
/// @p increment being the fundamental's phase increment. It works out sin ω first, by modal_sine(), for when the
/// weights are redone without the recurrence.
[[gnu::always_inline]] inline std::array<Argon<float>, 2> modal_input_coeffs(Resonator family,
                                                                             const std::array<Argon<float>, 2>& ratios,
                                                                             uint32_t increment, float structure,
                                                                             float position, float bandwidth) {
	const float half_angle = modal_half_angle(increment);
	return modal_input_coeffs(family, ratios, {modal_sine(ratios[0], half_angle), modal_sine(ratios[1], half_angle)},
	                          structure, position, bandwidth);
}
} // namespace modal_internal

/// A modal resonator's coefficients: its @p family (BAR, BELL or DRUM), its fundamental's phase @p increment (UQ32 per
/// sample), @p damping (0 to 1, as decay_rate()), @p structure (0 to 1: how far its modes are bent, @p ratios being
/// modal_ratios() there) and where it's struck, @p position (0 to 0.5 of the way along it; 0 leaves the weights as
/// they are), by an excitation reaching @p bandwidth of the note's harmonics (0 if there's none this block: the weights
/// go unused).
///
/// It works out each half's recurrence by modal_recurrence(). With kInput it then works out the input coefficients from
/// the recurrence's sin ω by modal_input_coeffs(), which weights the modes by the position and makes up their level.
///
/// Works out the coefficients once per block, each block just continues with the decaying sine wave filters
template <bool kInput>
[[gnu::always_inline]] inline ModalCoeffs modal_coeffs(Resonator family, const std::array<Argon<float>, 2>& ratios,
                                                       uint32_t increment, float damping, float structure,
                                                       float position, float bandwidth) {
	using namespace modal_internal;
	const Family& modes = family_of(family);
	const float blend = structure_blend(structure);
	// A mode's half angle ω/2 per unit ratio, and its decay exponent per sample
	const float half_angle = modal_half_angle(increment);
	const float rate = decay_rate(damping);
	// the upper modes' decay, blended too
	const float slope = modes.damping[0] + ((modes.damping[1] - modes.damping[0]) * blend);
	ModalCoeffs coeffs;
	[[maybe_unused]] std::array<Argon<float>, 2> sine;
	for (size_t h = 0; h < 2; h++) {
		const Recurrence recurrence = modal_recurrence(ratios[h], half_angle, rate, slope);
		coeffs.a1[h] = recurrence.a1;
		coeffs.minus_a2[h] = recurrence.minus_a2;
		if constexpr (kInput) {
			sine[h] = recurrence.sine; // for b, which only an input needs
		}
	}
	if constexpr (kInput) {
		coeffs.b = modal_input_coeffs(family, ratios, sine, structure, position, bandwidth);
	}
	return coeffs;
}

/// The same, working out the ratios first
template <bool kInput>
[[gnu::always_inline]] inline ModalCoeffs modal_coeffs(Resonator family, uint32_t increment, float damping,
                                                       float structure, float position, float bandwidth) {
	return modal_coeffs<kInput>(family, modal_internal::modal_ratios(family, structure), increment, damping, structure,
	                            position, bandwidth);
}

/// The modes, @p n samples into @p out (Q31), with @p input (floats, gain applied, if kInput) striking them. Returns
/// the loudest output sample, full scale 1.
///
/// A sample at a time: each half's chain waits on its multiply-accumulate every sample, so the two halves interleave.
/// (Two samples at a time from the two before, which halves the waits, measured slower: its extra coefficients don't
/// fit in NEON's registers alongside the state, and come back from memory every loop)
template <bool kInput, bool kAdd>
[[gnu::noinline]] float render_modal(int32_t* out, int32_t n, const float* input, const ModalCoeffs& coeffs,
                                     ModalState& state) {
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
	// just worked out would hold the A9 up. So the output is a sample late, as the virtual analog engine's is)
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
