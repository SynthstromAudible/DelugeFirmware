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
/// Each family (Resonator's BAR, BELL, DRUM) has one set of base modes, and the structure param bends all of them at
/// once through the mode transforms, bend_power() and the rest: a bar undercut, a bell retuned from minor to major, a
/// drum's head stretched to a timpani's. A family's bends at structure 0 and at 1 are blended, so every shape between
/// the ends is the same object a little further along, and each transform keeps the modes in order: no mode wanders off
/// on its own or passes another. The weights blend from structure 0's to 1's. How fast each mode decays is set by bends
/// too: the slope, by which higher modes die away faster; the radiation, by which a drum's thud and its (0,2) mode,
/// which push air, die sooner than the note; and the decay, by which the whole family rings shorter or longer at the
/// same colour.
namespace deluge::dsp::fixed::physical {

/// A modal resonator's coefficients for a block (modal_coeffs()): a1, −a2 and b for each mode.
///
/// Each mode rings by y[n] = a1·y[n−1] − a2·y[n−2] + b·x[n], where a1 = 2r·cos ω, a2 = r² and b = weight·sin ω. The
/// eight modes sit in two vectors: [0] holds modes 0–3 and [1] holds modes 4–7.
struct ModalCoeffs {
	std::array<Argon<float>, 2> a1;
	std::array<Argon<float>, 2> minus_a2;
	std::array<Argon<float>, 2> b{Argon<float>{0.f}, Argon<float>{0.f}}; ///< The input's; 0 while they aren't struck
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

/// A modal family: its base modes, and the bends and weights that shape them from structure 0 to 1.
///
/// The base modes are ratios to the fundamental, low to high. at_zero and at_one are the bends at structure 0 and at 1:
/// family_bends() blends the two, and modal_ratios() and modal_decays() run the base modes through the blend. Each
/// end's slope is how much faster a mode decays per unit of its ratio above the fundamental. A steep slope makes the
/// upper modes a short clang at the strike. The weights at structure 0 and at 1 are blended the same way.
struct Family {
	Modes ratios;
	Modes radiation; ///< how much of the bends' radiation each mode takes (the membrane's m = 0 modes 1, the rest 0)
	ModeBends at_zero;
	ModeBends at_one;
	std::array<Modes, 2> weights;
};

inline constexpr double kPi = 3.14159265358979323846;

/// cos x at compile time (std::cos isn't constexpr everywhere): x brought into [-π, π] by whole turns, then its Taylor
/// series, down to 1e-16 by the 14th term there
consteval double cos_of(double x) {
	constexpr double kTwoPi = 2. * kPi;
	x -= kTwoPi * static_cast<double>(static_cast<int64_t>(x / kTwoPi + (x < 0. ? -0.5 : 0.5)));
	double sum = 1.;
	double term = 1.;
	for (int32_t k = 1; k < 16; k++) {
		term *= -x * x / ((2 * k - 1) * (2 * k));
		sum += term;
	}
	return sum;
}

/// exp x at compile time: the series of x/32, squared five times (the series alone needs ~80 terms at x = 25)
consteval double exp_of(double x) {
	x /= 32.;
	double sum = 1.;
	double term = 1.;
	for (int32_t k = 1; k < 16; k++) {
		term *= x / k;
		sum += term;
	}
	for (int32_t i = 0; i < 5; i++) {
		sum *= sum;
	}
	return sum;
}

/// The Bessel function J_m(x) at compile time, from the first 30 terms of its power series. For x < 9 the last of them
/// is under 1e-24, and stopping there is out by less than the first term left off, under 3e-26
consteval double bessel_j(int32_t m, double x) {
	const double h = x / 2.;
	double term = 1.;
	for (int32_t i = 1; i <= m; i++) {
		term *= h / i;
	}
	double sum = term;
	for (int32_t i = 1; i < 30; i++) {
		term *= -h * h / (static_cast<double>(i) * (i + m));
		sum += term;
	}
	return sum;
}

/// The k-th zero of J_m (k from 1). Scanning up for sign changes, not bracketing near an estimate: for m >= 3 the
/// usual estimates land on the wrong zero. Zeros are at least ~3 apart, so 0.05 steps can't skip a pair
consteval double bessel_zero(int32_t m, int32_t k) {
	double lo = m + 0.01;
	double f_lo = bessel_j(m, lo);
	for (int32_t found = 0;;) {
		const double hi = lo + 0.05;
		const double f_hi = bessel_j(m, hi);
		if ((f_lo < 0.) != (f_hi < 0.)) {
			if (++found == k) {
				double a = lo;
				double b = hi;
				for (int32_t i = 0; i < 50; i++) {
					const double mid = 0.5 * (a + b);
					if ((bessel_j(m, mid) < 0.) == (f_lo < 0.)) {
						a = mid;
					}
					else {
						b = mid;
					}
				}
				return 0.5 * (a + b);
			}
		}
		lo = hi;
		f_lo = f_hi;
	}
}

/// The n-th (from 1) root β of cos β = 1/cosh β, the free-free bar's wavenumbers: near (n + ½)π, which brackets it
consteval double bar_root(int32_t n) {
	const auto f = [](double beta) { return cos_of(beta) - 2. / (exp_of(beta) + exp_of(-beta)); };
	double a = (n + 0.5) * kPi - 0.2;
	double b = (n + 0.5) * kPi + 0.2;
	const bool a_negative = f(a) < 0.;
	for (int32_t i = 0; i < 50; i++) {
		const double mid = 0.5 * (a + b);
		if ((f(mid) < 0.) == a_negative) {
			a = mid;
		}
		else {
			b = mid;
		}
	}
	return 0.5 * (a + b);
}

/// A free-free Euler-Bernoulli bar's eight modes: its roots' squares (frequency goes as β²) over the first's
consteval Modes free_bar_modes() {
	Modes modes{};
	const double first = bar_root(1);
	for (int32_t n = 1; n <= static_cast<int32_t>(kNumModes); n++) {
		const double beta = bar_root(n) / first;
		modes[n - 1] = static_cast<float>(beta * beta);
	}
	return modes;
}

/// The drum's eight modes as (m, k), the number of nodal diameters and of nodal rings: a circular membrane's seven
/// lowest, with (1,1) twice. A mode with nodal diameters is a pair at right angles, the same pitch on a perfect head
/// and split on a real one (kHeadSplitCents); the note's pair is the one that's heard
inline constexpr int32_t kMembraneOrders[] = {0, 1, 1, 2, 0, 3, 1, 4};
inline constexpr int32_t kMembraneRings[] = {1, 1, 1, 1, 2, 1, 2, 1};

/// How far the note's pair is split, in cents (to tune by ear): a real head's uneven tension and the air pull the two
/// apart, so the note beats (at 8, about 0.5 Hz on a 110 Hz note, 1 Hz on 220) instead of ringing as a pure tone
inline constexpr double kHeadSplitCents = 8.;

/// A circular membrane's modes, each its Bessel zero j(m,k) over j(1,1). The (m, k) are kMembraneOrders' and
/// kMembraneRings': (0,1), (1,1) twice, (2,1), (0,2), (3,1), (1,2) and (4,1). (1,1) is the mode a drum is tuned to, so
/// (0,1), the thud, sits under the note. The second (1,1) is kHeadSplitCents sharp of the first.
consteval Modes membrane_modes() {
	Modes modes{};
	const double note = bessel_zero(1, 1);
	const double split = exp_of(kHeadSplitCents / 1200. * 0.69314718055994530942); // 2^(cents / 1200)
	for (size_t i = 0; i < kNumModes; i++) {
		modes[i] = static_cast<float>(bessel_zero(kMembraneOrders[i], kMembraneRings[i]) / note);
		if (i > 0 && kMembraneOrders[i] == kMembraneOrders[i - 1] && kMembraneRings[i] == kMembraneRings[i - 1]) {
			modes[i] = static_cast<float>(modes[i] * split);
		}
	}
	return modes;
}

/// How much each membrane mode radiates: the m = 0 modes move the whole head's air in one direction, so they radiate
/// (1), and the modes with nodal diameters cancel themselves out (0)
consteval Modes membrane_radiation() {
	Modes modes{};
	for (size_t i = 0; i < kNumModes; i++) {
		modes[i] = kMembraneOrders[i] == 0 ? 1.f : 0.f;
	}
	return modes;
}

/// A free bar's modes, and the power that makes them a marimba bar's. The power tunes the second mode to 4, which puts
/// the third at 10.04, kFreeBar[2] raised to it: the 1 : 4 : 10 a marimba bar is tuned to
inline constexpr Modes kFreeBar = free_bar_modes();
inline constexpr float kMarimbaPower = 2.f / log2_of(kFreeBar[1]);

/// A minor-third church bell's modes: hum, a beating prime doublet, tierce (a minor third, 25 cents flat), nominal,
/// tenth, minor thirteenth (16/5) and an 8.2 out of tune with everything
inline constexpr Modes kChurchBell{0.5f, 1.f, 1.004f, 1.183f, 2.f, 2.514f, 3.2f, 8.2f};

/// How far the major-third bell's octave warp bends the church bell's modes (to tune by ear). The warp leaves the
/// octaves where they are (the hum, prime and nominal don't move) and moves what's between them: at 0.32 the tierce
/// lands on 1.232, a major third 25 cents flat, with the modes above it moved by their own place in their octaves
inline constexpr float kBellWarp = 0.32f;

/// A membrane's modes, the Bessel zeros j(m,k) over j(1,1): (0,1), (1,1) and its split pair, (2,1), (0,2), (3,1),
/// (1,2), (4,1). The note is (1,1), as a timpani's is, (0,1) dies quickly and mostly thumps
inline constexpr Modes kMembrane = membrane_modes();
inline constexpr Modes kMembraneRadiation = membrane_radiation();

/// How far the drum shape stretches the membrane's modes about its (1,1) mode, by bend_stretch(). At 1.5 the (m,1)
/// modes land near 1, 1.5, 2 and 2.5 and the thud near 0.5: a harmonic series on half the note. (0,2) and (1,2) land
/// between, near 1.66 and 2.25
inline constexpr float kTimpaniStretch = 1.5f;

/// How much faster the drum's radiating modes decay. A mode's decay factor is how many times as fast as the note it
/// decays, and modal_decays() adds this to the factor of each mode that radiates, the thud and (0,2). With it the thud,
/// which by the slope alone would ring longer than the note, decays about 2.4 times as fast
inline constexpr float kDrumRadiation = 2.f;

/// How many times as fast the whole drum decays (to tune by ear): at 2.5 its longest setting (colour 0) falls 60 dB in
/// about 3 s
inline constexpr float kDrumDecay = 2.5f;

// clang-format off
inline constexpr std::array<Family, 3> kFamilies{
    {
        // A free bar to a marimba's (at 1: 1, 4, 10.0, 20.0, 34.6, 54.6, 80.7, 113.6), by a power
        {
            .ratios = kFreeBar,
            .at_zero{.slope = 0.4f},
            .at_one{.power = kMarimbaPower, .slope = 0.6f},
            .weights = {
                {
                    {0.45f, 0.22f, 0.12f, 0.08f, 0.05f, 0.04f, 0.02f, 0.02f},
                    {0.5f, 0.2f, 0.1f, 0.06f, 0.04f, 0.03f, 0.02f, 0.02f}
                }
            },
        },
        // A minor-third church bell to a major-third one, by an octave warp. The hum, prime and nominal sit on 0.5, 1
        // and 2, octaves of each other. The church bell's other partials are set by ear off whole-number ratios, so it
        // doesn't sound like an organ. The major bell's character is its third, louder, and its longer ring (the
        // shallower slope)
        {
            .ratios = kChurchBell,
            .at_zero{.slope = 1.2f},
            .at_one{.warp = kBellWarp, .slope = 0.3f},
            .weights = {
                {
                    {0.15f, 0.2f, 0.15f, 0.12f, 0.2f, 0.06f, 0.05f, 0.03f},
                    {0.12f, 0.25f, 0.15f, 0.15f, 0.2f, 0.08f, 0.06f, 0.03f}
                }
            },
        },
        // An ideal membrane to a timpani, by a stretch about the note. The membrane's note, its (1,1) mode, is a
        // pair split by kHeadSplitCents. The membrane's m = 0 modes radiate, so they die sooner, and kDrumDecay
        // shortens the whole drum's ring
        {
            .ratios = kMembrane,
            .radiation = kMembraneRadiation,
            .at_zero{.slope = 1.9f, .radiation = kDrumRadiation, .decay = kDrumDecay},
            .at_one{.stretch = kTimpaniStretch, .slope = 1.3f, .radiation = kDrumRadiation, .decay = kDrumDecay},
            .weights = {
                {
                    {0.4f, 0.25f, 0.15f, 0.1f, 0.12f, 0.1f, 0.08f, 0.06f},
                    {0.45f, 0.3f, 0.18f, 0.15f, 0.03f, 0.12f, 0.02f, 0.05f}
                }
            },
        },
    }};
// clang-format on

/// Whether every family's base modes are in order, low to high. The transforms keep them so (each is increasing, or
/// non-decreasing for loading, over its range), so in order here they're in order at every structure. (Every mode
/// decaying at every structure is physical_modal_spec's to check)
consteval bool modes_stay_in_order() {
	for (const auto& family : kFamilies) {
		for (size_t m = 1; m < kNumModes; m++) {
			if (family.ratios[m] <= family.ratios[m - 1]) {
				return false;
			}
		}
	}
	return true;
}
static_assert(modes_stay_in_order(), "a family's base modes out of order");

/// @p family's entry in kFamilies
[[gnu::always_inline]] inline const Family& family_of(Resonator family) {
	return kFamilies[std::clamp<int32_t>(static_cast<int32_t>(family) - static_cast<int32_t>(Resonator::BAR), 0, 2)];
}

/// How far from structure 0's to 1's @p structure is, 0 to 1
[[gnu::always_inline]] inline float structure_blend(float structure) {
	return clamp_lane(structure, 0.f, 1.f);
}

// Mode transforms. Each maps a mode's frequency ratio r (the fundamental is 1) to a new one, keeps 1 at 1, and is
// increasing in r over its range below, so any chain of them keeps modes in order. The amounts are assumed already in
// range, as clamp_bends() holds them; at a transform's identity amount it returns r to within the fast log/exp's error,
// and the caller skips it there when it needs r exactly.

/// r^@p p: every mode's distance from the fundamental in octaves scaled by p. A power under 1 draws all the modes
/// towards the fundamental and one over 1 spreads them all, on both sides of it. Stands for a change to the
/// structure's dispersion as a whole. Increasing as x -> x^p is, for p > 0.
[[gnu::always_inline]] inline Argon<float> bend_power(Argon<float> r, float p) {
	return fast_exp2(fast_log2(r) * Argon<float>{p});
}

/// r·√((1 + @p b·r²)/(1 + b)): the stiff bar's inharmonicity, with b the stiffness (0 leaves r alone), the overtones
/// sharpened more the higher they are. Increasing: r² and the root of a product of increasing positive factors both
/// are.
[[gnu::always_inline]] inline Argon<float> bend_stiffness(Argon<float> r, float b) {
	const Argon<float> q = (Argon<float>{1.f} + (Argon<float>{b} * r * r)) * Argon<float>{reciprocal_lane(1.f + b)};
	return r * q * neon::reciprocal_sqrt<2>(q);
}

/// The ratios' spacing scaled by @p c about the fundamental: 1 + c·(r − 1) above it, and r^c below, where a straight
/// line would cross zero. Stands for a change in how tightly the modes are spaced (a stretched or compressed
/// structure). Both pieces are 1 at r = 1 and increasing for c > 0, so they join in order.
[[gnu::always_inline]] inline Argon<float> bend_stretch(Argon<float> r, float c) {
	const Argon<float> above = Argon<float>{1.f} + (Argon<float>{c} * (r - Argon<float>{1.f}));
	const Argon<float> below = fast_exp2(fast_log2(r) * Argon<float>{c});
	return (r < Argon<float>{1.f}).Select(below, above);
}

/// max(1, r·(1 − @p k)) above the fundamental, r below it: the modes pulled down by a mass on the structure, those
/// pulled to the fundamental or below it merged onto it. Flat then rising, so non-decreasing, and equal to r (at most
/// 1) below 1, so joined in order at 1.
[[gnu::always_inline]] inline Argon<float> bend_loading(Argon<float> r, float k) {
	const Argon<float> pulled = (r * Argon<float>{1.f - k}).Max(Argon<float>{1.f});
	return (r > Argon<float>{1.f}).Select(pulled, r);
}

/// 2^(x + @p a·t·(1 − t)) for x = log2 r and t the fraction of x's octave: a bump within each octave that moves the
/// modes inside it and leaves the octaves themselves alone (an octave warp: 0 leaves r alone). The slope in x is
/// 1 + a·(1 − 2t), at least 1 − |a| > 0 for |a| < 1, and the bump is 0 at both ends of an octave, so it's increasing
/// and continuous across them.
[[gnu::always_inline]] inline Argon<float> bend_warp(Argon<float> r, float a) {
	const Argon<float> x = fast_log2(r);
	// floor(x): the truncation steps down when it came out above x
	const Argon<float> truncated = x.ConvertTo<int32_t>().ConvertTo<float>();
	const Argon<float> floored = (truncated > x).Select(truncated - Argon<float>{1.f}, truncated);
	const Argon<float> t = x - floored;
	return fast_exp2(x + (Argon<float>{a} * t * (Argon<float>{1.f} - t)));
}

/// The span an amount may take, where its transform stays increasing
struct BendRange {
	float low;
	float high;
};
inline constexpr BendRange kPowerRange{0.5f, 2.f};
inline constexpr BendRange kStiffnessRange{0.f, 4.f};
inline constexpr BendRange kStretchRange{0.25f, 1.75f};
inline constexpr BendRange kLoadingRange{0.f, 0.3f};
inline constexpr BendRange kWarpRange{-0.9f, 0.9f};
inline constexpr BendRange kSlopeRange{0.f, 10.f};
inline constexpr BendRange kRadiationRange{0.f, 20.f};
inline constexpr BendRange kDecayRange{0.25f, 4.f};

/// @p bends with each amount held to its range
[[gnu::always_inline]] inline ModeBends clamp_bends(const ModeBends& bends) {
	const auto held = [](float amount, BendRange range) { return clamp_lane(amount, range.low, range.high); };
	return {
	    .power = held(bends.power, kPowerRange),
	    .stiffness = held(bends.stiffness, kStiffnessRange),
	    .stretch = held(bends.stretch, kStretchRange),
	    .loading = held(bends.loading, kLoadingRange),
	    .warp = held(bends.warp, kWarpRange),
	    .slope = held(bends.slope, kSlopeRange),
	    .radiation = held(bends.radiation, kRadiationRange),
	    .decay = held(bends.decay, kDecayRange),
	};
}

/// @p family's bends at @p structure: each amount blended from structure 0's to 1's, from + (to − from)·blend, four
/// amounts to a vector
[[gnu::always_inline]] inline ModeBends family_bends(Resonator family, float structure) {
	const ModeBends& from = family_of(family).at_zero;
	const ModeBends& to = family_of(family).at_one;
	const Argon<float> blend{structure_blend(structure)};
	const auto between = [blend](Argon<float> low, Argon<float> high) { return low + ((high - low) * blend); };
	Argon<float> first = between(Argon<float>{from.power, from.stiffness, from.stretch, from.loading},
	                             Argon<float>{to.power, to.stiffness, to.stretch, to.loading});
	Argon<float> second = between(Argon<float>{from.warp, from.slope, from.radiation, from.decay},
	                              Argon<float>{to.warp, to.slope, to.radiation, to.decay});
	return {
	    .power = first.GetLane<0>(),
	    .stiffness = first.GetLane<1>(),
	    .stretch = first.GetLane<2>(),
	    .loading = first.GetLane<3>(),
	    .warp = second.GetLane<0>(),
	    .slope = second.GetLane<1>(),
	    .radiation = second.GetLane<2>(),
	    .decay = second.GetLane<3>(),
	};
}

/// How much faster than decay_rate() @p resonator's mode at the note's pitch dies away at @p structure, in every lane:
/// a family's decay, as family_bends() and clamp_bends() have it, and 1 for a string, or with no resonator
[[gnu::always_inline]] inline Argon<float> relative_decay(Resonator resonator, float structure) {
	const Family& family = family_of(resonator);
	const Argon<float> from{family.at_zero.decay};
	const Argon<float> blend = Argon<float>{structure}.Max(Argon<float>{0.f}).Min(Argon<float>{1.f});
	const Argon<float> decay = (from + ((Argon<float>{family.at_one.decay} - from) * blend))
	                               .Max(Argon<float>{kDecayRange.low})
	                               .Min(Argon<float>{kDecayRange.high});
	// (By masks, not branches: GCC can't overlap what's either side of a branch)
	const Argon<uint32_t> modal{0u - static_cast<uint32_t>(resonator > Resonator::STRING)};
	return modal.BitwiseSelect(decay, Argon<float>{1.f});
}

/// @p family's mode ratios under @p bends: its base ratios through each transform in turn, power, stiffness, stretch,
/// loading and warp, each skipped at its identity amount, so no bends leaves the base ratios exactly as they are.
/// part.cpp's cached_modal_coeffs() works them out only on its first block, after its cache held a string's
/// coefficients, and when the family or the structure changes, as the pitch moves on every block
[[gnu::noinline]] inline std::array<Argon<float>, 2> modal_ratios(Resonator family, const ModeBends& bends) {
	const Family& modes = family_of(family);
	const ModeBends held = clamp_bends(bends);
	std::array<Argon<float>, 2> ratios;
	for (size_t h = 0; h < 2; h++) {
		Argon<float> r = Argon<float>::Load(&modes.ratios[4 * h]);
		if (!is_bits(held.power, 1.f)) {
			r = bend_power(r, held.power);
		}
		if (!is_zero_bits(held.stiffness)) {
			r = bend_stiffness(r, held.stiffness);
		}
		if (!is_bits(held.stretch, 1.f)) {
			r = bend_stretch(r, held.stretch);
		}
		if (!is_zero_bits(held.loading)) {
			r = bend_loading(r, held.loading);
		}
		if (!is_zero_bits(held.warp)) {
			r = bend_warp(r, held.warp);
		}
		ratios[h] = r;
	}
	return ratios;
}

/// How far sharp a family starts when struck or plucked, as a fraction of its pitch, for each family in kFamilies'
/// order. A drum's head is stretched by the strike, which raises its pitch, and settles back as it dies away
/// (part.cpp's stretched_increment()). Starting values, to be tuned by ear
inline constexpr std::array<float, 3> kPitchDrop{0.f, 0.f, 0.2f};

/// The head's energy at which it's stretched kPitchDrop. part.cpp's modal_stretch() takes the energy as the modes'
/// amplitude² times their ratio² to the note, full scale 1, and stretches the head 2E / (E + this) of kPitchDrop. The
/// default drum strike, at timbre 0, the default osc volume and undamped, was measured leaving a little under this as
/// the strike ends: 4.2e-5 at structure 0 to 4.8e-5 at 1, which no spec checks. So it starts 0.87 to 0.93 of
/// kPitchDrop sharp. Twice this energy stretches it a third further, and however much more, never past twice
/// kPitchDrop
inline constexpr float kStretchEnergy = 5.48e-5f;

/// The modes' input level. A mode takes in a pulse's area where a string takes its height, so struck by the same
/// pulse the modes come out far louder: this brings them down to about the string's level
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

/// The lowest ratio and decay factor a mode is given. Free combinations of bends can put a mode far under the
/// fundamental, which would put its frequency at or below zero, and a factor could still come out near zero and leave
/// it ringing for ever. The ratio floor keeps such a mode's frequency positive: modal_angle() applies it, for the
/// recurrence and the input sine alike, and modal_decays() before the slope's log. The factor floor keeps the mode
/// decaying, in modal_decays()
inline constexpr float kMinRatio = 0.01f;
inline constexpr float kMinDecayFactor = 0.05f;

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
/// @param ratios The four modes' ratios to the fundamental. Each is held to at least kMinRatio here.
/// @param half_angle The fundamental's half angle, ω/2 per sample.
///
/// The half angle given to sin_cos() is held to π/2, Nyquist.
///
/// A mode whose half angle is 0.45π or more is not heard. That is a mode at 0.45 of the sample rate or above, 0.9 of
/// Nyquist. Such a mode is silenced: modal_recurrence() sets its a1, −a2 and sin ω to 0, and modal_sine() its sin ω.
[[gnu::always_inline]] inline ModeAngle modal_angle(Argon<float> ratios, float half_angle) {
	const Argon<float> half = ratios.Max(Argon<float>{kMinRatio}) * half_angle;
	Argon<float> sine;
	Argon<float> cosine;
	sin_cos(half.Min(Argon<float>{1.5707963f}), sine, cosine);
	return {.sine = sine, .cosine = cosine, .heard = half < Argon<float>{0.45f * 3.14159265f}};
}

/// How many times as fast as the fundamental a mode at ratio r decays, under the decay @p slope.
///
/// At and above the fundamental it's 1 + slope·(r − 1). Below the fundamental it's r^slope, where the straight line
/// would cross zero and a mode would grow. Both pieces are 1 at r = 1, so they join there. Below the fundamental the
/// factor is positive and at most 1, exactly 1 at slope 0. So by the slope alone a low mode, such as a bell's hum,
/// rings at least as long as the note. A drum's thud dies sooner all the same, because it radiates: see modal_decays().
/// Expects r above 0, as the ratio floor kMinRatio keeps it.
[[gnu::always_inline]] inline Argon<float> slope_factor(Argon<float> ratios, float slope) {
	const Argon<float> above = Argon<float>{1.f}.MultiplyAdd(ratios - Argon<float>{1.f}, slope);
	const Argon<float> below = fast_exp2(fast_log2(ratios) * Argon<float>{slope});
	return (ratios < Argon<float>{1.f}).Select(below, above);
}

/// The modes' decay factors (how many times as fast each decays as the fundamental) under @p bends, for the modes'
/// @p ratios, plus the bends' radiation on the modes that radiate, floored so a mode never grows, then all times the
/// bends' decay. Worked out with the ratios and kept with them: nothing here changes with the pitch
[[gnu::noinline]] inline std::array<Argon<float>, 2> modal_decays(Resonator family, const ModeBends& bends,
                                                                  const std::array<Argon<float>, 2>& ratios) {
	const ModeBends held = clamp_bends(bends);
	const Argon<float> radiation = Argon<float>{held.radiation};
	std::array<Argon<float>, 2> factors;
	for (size_t h = 0; h < 2; h++) {
		const Argon<float> radiates = Argon<float>::Load(&family_of(family).radiation[4 * h]);
		factors[h] = slope_factor(ratios[h].Max(Argon<float>{kMinRatio}), held.slope)
		                 .MultiplyAdd(radiates, radiation)
		                 .Max(Argon<float>{kMinDecayFactor})
		             * held.decay;
	}
	return factors;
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
/// @param factors How many times as fast each mode decays as the fundamental, from modal_decays().
/// @param half_angle The fundamental's half angle, ω/2 per sample.
/// @param rate The fundamental's decay exponent per sample (decay_rate()).
///
/// Each mode's r is 2^(−rate·factor). cos ω and sin ω come from sin and cos of ω/2, which keeps a low mode in tune:
/// see sin_cos().
///
/// A mode that modal_angle() marks as not heard is silenced: its a1, −a2 and sin ω are 0.
[[gnu::always_inline]] inline Recurrence modal_recurrence(Argon<float> ratios, Argon<float> factors, float half_angle,
                                                          float rate) {
	const ModeAngle angle = modal_angle(ratios, half_angle);
	const Argon<float> sine = angle.sine;
	// r = 2^(−rate·factor), the factor arriving floored so a mode never grows
	const Argon<float> r = fast_exp2(factors * -rate);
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

/// √(@p power / @p struck_power), each summed over its four lanes, at most 8: the make-up that brings modes struck at a
/// position back to the power they'd have struck at an end (modal_input_weights())
[[gnu::always_inline]] inline float struck_makeup(Argon<float> power, Argon<float> struck_power) {
	// power·(1/√power)·(1/√struck power), with no divide
	ArgonHalf<float> sums = power.GetLow().PairwiseAdd(power.GetHigh());
	sums = sums.PairwiseAdd(struck_power.GetLow().PairwiseAdd(struck_power.GetHigh())); // [power, struck]
	Argon<float> both{sums, sums};                                                 // (not const: GetLane() needs it so)
	Argon<float> roots = neon::reciprocal_sqrt<2>(both.Max(Argon<float>{1e-12f})); // 1/√power, 1/√struck
	return Argon<float>{both.GetLane<0>() * roots.GetLane<0>() * roots.GetLane<1>()}
	    .Min(Argon<float>{8.f})
	    .GetLane<0>();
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
/// @param ratios The modes' ratios to the fundamental, modal_ratios() under the bends at @p structure.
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
	// Struck away from the end, and reached by a bandwidth: each tested by is_positive_bits(), which decides as > 0
	// does for every number. A NaN position or bandwidth with its sign bit clear counts as above 0, where > 0 says not
	const bool struck = is_positive_bits(position);
	const bool lowpassed = struck && is_positive_bits(bandwidth);
	const float over_bandwidth = lowpassed ? reciprocal_lane(bandwidth) : 0.f;
	Argon<float> power{0.f};        // Σ reached · weight², as they'd be struck at an end ...
	Argon<float> struck_power{0.f}; // ... and as they're struck at the position
	std::array<Argon<float>, 2> b;
	for (size_t h = 0; h < 2; h++) {
		const Argon<float> w0 = Argon<float>::Load(&modes.weights[0][4 * h]);
		Argon<float> weights = w0.MultiplyAdd(Argon<float>::Load(&modes.weights[1][4 * h]) - w0, blend) * kInputLevel;
		if (struck) {
			weights = modal_input_weights(ratios[h], weights, position, over_bandwidth, power, struck_power);
		}
		b[h] = sine[h] * weights;
	}
	if (struck) {
		const float makeup = struck_makeup(power, struck_power);
		b[0] = b[0] * makeup;
		b[1] = b[1] * makeup;
	}
	return b;
}

/// The make-up modal_input_coeffs() folds into the modes' input coefficients, for an excitation reaching @p bandwidth
/// of the note's harmonics struck at @p position: √(power / struck power), at most 8, 1 at position 0. The resonator's
/// position shapes its weights, and each exciter feeding it has its own make-up there, by its own bandwidth.
///
/// @param family The modes' family: BAR, BELL or DRUM.
/// @param ratios The modes' ratios to the fundamental, modal_ratios() under the bends at @p structure.
/// @param structure How far the weights are blended from structure 0's to 1's, 0 to 1.
/// @param position Where the modes are struck, 0 to 0.5 of the way along.
/// @param bandwidth How many of the note's harmonics the excitation reaches, or 0 for none.
[[gnu::always_inline]] inline float position_makeup(Resonator family, const std::array<Argon<float>, 2>& ratios,
                                                    float structure, float position, float bandwidth) {
	// Struck away from the end and reached by a bandwidth, each tested as modal_input_coeffs() tests it
	if (!is_positive_bits(position)) {
		return 1.f;
	}
	const Family& modes = family_of(family);
	const float blend = structure_blend(structure);
	const float over_bandwidth = is_positive_bits(bandwidth) ? reciprocal_lane(bandwidth) : 0.f;
	Argon<float> power{0.f};
	Argon<float> struck_power{0.f};
	for (size_t h = 0; h < 2; h++) {
		const Argon<float> w0 = Argon<float>::Load(&modes.weights[0][4 * h]);
		const Argon<float> weights =
		    w0.MultiplyAdd(Argon<float>::Load(&modes.weights[1][4 * h]) - w0, blend) * kInputLevel;
		modal_input_weights(ratios[h], weights, position, over_bandwidth, power, struck_power);
	}
	return struck_makeup(power, struck_power);
}

/// The modes' input coefficients for @p family at @p structure, its modes at @p ratios (modal_ratios() under the bends
/// there) and @p increment being the fundamental's phase increment. It works out sin ω first, by modal_sine(), for
/// when the weights are redone without the recurrence.
[[gnu::always_inline]] inline std::array<Argon<float>, 2> modal_input_coeffs(Resonator family,
                                                                             const std::array<Argon<float>, 2>& ratios,
                                                                             uint32_t increment, float structure,
                                                                             float position, float bandwidth) {
	const float half_angle = modal_half_angle(increment);
	return modal_input_coeffs(family, ratios, {modal_sine(ratios[0], half_angle), modal_sine(ratios[1], half_angle)},
	                          structure, position, bandwidth);
}
} // namespace modal_internal

/// A modal resonator's coefficients for a block.
///
/// @param family The family: BAR, BELL or DRUM.
/// @param ratios The modes' ratios to the fundamental, modal_ratios() under the bends at the structure.
/// @param factors The modes' decay factors, modal_decays() under the same bends.
/// @param increment The fundamental's phase increment, UQ32 per sample.
/// @param damping 0 to 1, as decay_rate() takes it.
/// @param structure 0 to 1. Here it only blends the weights: the bends arrive in @p ratios and @p factors.
/// @param position Where it's struck, 0 to 0.5 of the way along it. 0 leaves the weights as they are.
/// @param bandwidth How many of the note's harmonics the excitation reaches. 0 if there's no excitation this block,
///   and then the weights go unused.
///
/// @param excited Whether the modes are struck this block. If not, the input coefficients b are left at 0, and
///   @p position and @p bandwidth aren't read.
///
/// It works out each half's recurrence by modal_recurrence(). If excited it then works out the input coefficients from
/// the recurrence's sin ω by modal_input_coeffs(), which weights the modes by the position and makes up their level.
///
/// Works out the coefficients once per block, each block just continues with the decaying sine wave filters
[[gnu::always_inline]] inline ModalCoeffs modal_coeffs(Resonator family, const std::array<Argon<float>, 2>& ratios,
                                                       const std::array<Argon<float>, 2>& factors, uint32_t increment,
                                                       float damping, float structure, float position, float bandwidth,
                                                       bool excited) {
	using namespace modal_internal;
	// A mode's half angle ω/2 per unit ratio, and its decay exponent per sample
	const float half_angle = modal_half_angle(increment);
	const float rate = decay_rate(damping);
	ModalCoeffs coeffs;
	std::array<Argon<float>, 2> sine;
	for (size_t h = 0; h < 2; h++) {
		const Recurrence recurrence = modal_recurrence(ratios[h], factors[h], half_angle, rate);
		coeffs.a1[h] = recurrence.a1;
		coeffs.minus_a2[h] = recurrence.minus_a2;
		sine[h] = recurrence.sine; // for b
	}
	if (excited) {
		coeffs.b = modal_input_coeffs(family, ratios, sine, structure, position, bandwidth);
	}
	return coeffs;
}

/// The same, working out the ratios and their decay factors from the structure first
[[gnu::always_inline]] inline ModalCoeffs modal_coeffs(Resonator family, uint32_t increment, float damping,
                                                       float structure, float position, float bandwidth, bool excited) {
	const ModeBends bends = modal_internal::family_bends(family, structure);
	const std::array<Argon<float>, 2> ratios = modal_internal::modal_ratios(family, bends);
	return modal_coeffs(family, ratios, modal_internal::modal_decays(family, bends, ratios), increment, damping,
	                    structure, position, bandwidth, excited);
}

/// The modes, @p n samples added into @p out (Q31), scaled by @p level (common.h's OutputLevel), with @p input (floats,
/// gain applied) striking them. Returns the loudest sample of the modes' own, before they're scaled, full scale 1.
/// Unless @p feed is null, the modes' own samples, times @p feed_scale, also go to @p feed (floats), for another
/// resonator to take in.
///
/// Every block plays through the one loop, so the modes cost the same struck or ringing. It always adds to @p out,
/// which a caller with nothing there yet clears first. It always takes @p input in: with no excitation the caller
/// passes zeros, and then @p coeffs' b can be anything finite.
///
/// A sample at a time: each half's chain waits on its multiply-accumulate every sample, so the two halves interleave.
/// (Two samples at a time from the two before, which halves the waits, measured slower: its extra coefficients don't
/// fit in NEON's registers alongside the state, and come back from memory every loop)
///
/// GCC allocates its registers over the whole function at once (MODAL_REGISTERS). Allocated loop by loop, as it is by
/// default, the level and the feed leave it short of registers in the loop, and it copies each sample's new modes
/// into another register while the next sample waits on them: 115 cycles every four samples in llvm-mca's
/// Cortex-A9 model, against 85 allocated at once.
#if defined(__GNUC__) && !defined(__clang__)
#define MODAL_REGISTERS gnu::optimize("ira-region=one")
#else
#define MODAL_REGISTERS
#endif
[[gnu::noinline, MODAL_REGISTERS]] inline float render_modal(int32_t* out, int32_t n, const OutputLevel& level,
                                                             const float* input, const ModalCoeffs& coeffs,
                                                             ModalState& state, float* feed = nullptr,
                                                             float feed_scale = 0.f) {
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
	// just worked out would hold the A9 up. So the output is a sample late, as the virtual analog engine's is)
	const auto step = [&](auto x) __attribute__((always_inline)) {
		Argon<float> ya = ma2a * y2a;
		Argon<float> yb = ma2b * y2b;
		const Argon<float> before = y1a + y1b;
		// (Into a sum of their own, kept off the chain from the last sample; Multiply() by lane, where operator*
		// would duplicate the lane into a vector first)
		ya = ya + ba.Multiply(x);
		yb = yb + bb.Multiply(x);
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

	// The output's level, stepped before each four it scales
	Argon<float> scale{level.start};
	const Argon<float> scale_step{level.step};
	const Argon<float> feed_vector{feed_scale};
	Argon<float> loudest{0.f};
	const int32_t vectors = n >> 2;
	for (int32_t v = 0; v < vectors; v++) {
		Argon<float> x = Argon<float>::Load(input + (4 * v)); // (not const: GetLane() needs it so)
		const Argon<float> s0 = step(x.GetLane<0>());
		const Argon<float> s1 = step(x.GetLane<1>());
		const Argon<float> s2 = step(x.GetLane<2>());
		const Argon<float> s3 = step(x.GetLane<3>());
		const Argon<float> sums = across(s0, s1, s2, s3);
		scale = scale + scale_step;
		const Argon<int32_t> sample = (sums * scale).ConvertTo<int32_t, 31>(); // saturates
		Argon<int32_t>::Load(out + (4 * v)).AddSaturate(sample).StoreTo(out + (4 * v));
		if (feed != nullptr) {
			(sums * feed_vector).StoreTo(feed + (4 * v));
		}
		loudest = loudest.Max(sums.Absolute());
	}
	// The last few, one at a time: the modes must move on by exactly the block. They're the block's last four, at the
	// level's last step
	scale = scale + scale_step;
	for (int32_t i = 4 * vectors; i < n; i++) {
		Argon<float> x{input[i]};
		const Argon<float> s = step(x.GetLane<0>());
		const Argon<float> total = across(s, s, s, s); // the sum in every lane
		const Argon<int32_t> sample = (total * scale).ConvertTo<int32_t, 31>();
		out[i] = Argon<int32_t>{out[i]}.AddSaturate(sample).GetLane<0>();
		if (feed != nullptr) {
			feed[i] = (total * feed_vector).GetLane<0>();
		}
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
#undef MODAL_REGISTERS

} // namespace deluge::dsp::fixed::physical
