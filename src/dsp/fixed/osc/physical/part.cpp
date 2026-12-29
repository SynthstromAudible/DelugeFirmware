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
#include "dsp/fixed/osc/physical/part.h"

#include "dsp/core/buffer_view.h"
#include "dsp/core/neon_estimates.h"
#include "dsp/fixed/osc/analog/warp.h"
#include "dsp/fixed/osc/physical/common.h"
#include "dsp/fixed/osc/physical/modal.h"
#include "dsp/fixed/osc/physical/string.h"
#include <algorithm>
#include <argon.hpp>
#include <bit>

namespace deluge::dsp::fixed::physical {
// Named rather than anonymous: the DSP library is a unity build
namespace physical_part_internal {

/// A resonator with nothing coming in has died away once its level (ResonatorState::level) is 90 dB below how loud it
/// was struck, or below the output's last bit (Q31), where it can only come out as 0. Not a floor any higher: the
/// level here isn't the level heard (an exciter's gain is its osc's volume, scaled down by the filters' gain and the
/// velocity, and brought back up after), so a quietly struck note cut at a fixed −110 dBFS here was cut off audibly
constexpr float kQuietBelowStruck = 3.16e-5f;
constexpr float kQuietFloor = 0x1p-31f;
#if defined(DELUGE_PHYSICAL_TEST_INSTRUMENTATION)
static testing::CoefficientCacheStats cache_stats{};
#define PHYSICAL_COUNT(field) (++cache_stats.field)
#else
#define PHYSICAL_COUNT(field) ((void)0)
#endif

/// Decay over four samples, with the 32-sample reference kept exact at each eighth entry
constexpr float kDecayFourSamples = 0.991965138315f;
constexpr float kDecayOneSample = 0.997985203647f;
constexpr std::array<float, 4> kDecayRemainder{1.f, kDecayOneSample, kDecayOneSample* kDecayOneSample,
                                               kDecayOneSample* kDecayOneSample* kDecayOneSample};
constexpr std::array<float, kMaxBlock / 4 + 1> kDecayByFourSamples = [] {
	std::array<float, kMaxBlock / 4 + 1> decay{};
	decay[0] = 1.f;
	for (size_t i = 1; i < decay.size(); i++) {
		decay[i] = i % 8 == 0 ? decay[i - 8] * (15.f / 16.f) : decay[i - 1] * kDecayFourSamples;
	}
	return decay;
}();

static_assert(kOneOver.size() == (kMaxBlock / 4) + 1);

/// (15/16)^(samples/32), without a per-block pow
[[gnu::always_inline]] inline float decay_for_samples(int32_t samples) {
	return kDecayByFourSamples[static_cast<size_t>(samples) / 4] * kDecayRemainder[samples % 4];
}

/// How far a string's held level falls across one of its periods: 1 − this for each period's worth of samples, about
/// 2.6 dB a period
constexpr float kHoldDropPerPeriod = 0.3f;

/// A resonator's level moved on by @p samples whose loudest sample was @p loudest, and whether it's now quiet. A
/// string's (@p over_period, 1 / its loop in samples, 0 for the modes) is held across its period too: a low string's
/// ring is a pulse going by once a period, so blocks between pulses are far quieter than it is, and the plain hold
/// would have fallen some 19 dB by the next at 41 Hz
[[gnu::always_inline]] inline void measure(ResonatorState& resonator, float loudest, bool excited, int32_t samples,
                                           float over_period = 0.f) {
	// (By NEON's max throughout, which doesn't wait on a VFP compare as std::max would)
	Argon<float> hold{decay_for_samples(samples)};
	if (over_period > 0.f) {
		hold = hold.Max(Argon<float>{1.f - (kHoldDropPerPeriod * static_cast<float>(samples) * over_period)});
	}
	Argon<float> level = Argon<float>{loudest}.Max(hold * resonator.level);
	resonator.level = level.GetLane<0>();
	if (excited) {
		resonator.struck = level.Max(Argon<float>{resonator.struck}).GetLane<0>();
		resonator.quiet = false;
		return;
	}
	resonator.quiet = resonator.level < std::max(resonator.struck * kQuietBelowStruck, kQuietFloor);
}

/// Where an exciter strikes or plucks its resonator, 0 to 0.5 of the way along it, from its shape (0 to 1). 0 is off:
/// struck at an end, as if the position weren't there
/// From 0.05 at the knob's first step, so that step isn't so near the end that hardly anything's left
[[gnu::always_inline]] inline float strike_position(float shape) {
	// Not above 0, as <= 0 decides for every number: off. A NaN with its sign bit set is off too, where <= 0 says not
	if (!is_positive_bits(shape)) {
		return 0.f;
	}
	return 0.05f + (0.45f * min_lane(shape, 1.f));
}

/// What a string's comb (string.h's comb_excitation()) is scaled by, for an excitation reaching @p bandwidth of the
/// note's harmonics struck @p position of the way along, so it's about as loud wherever it's struck. The comb's
/// power gain, averaged over a flat spectrum up to the bandwidth, is 2·(1 − sinc(2·bandwidth·position)): 2 for a
/// bright excitation, which its dips and peaks average out to, and far less for a dull one near the end, whose
/// harmonics all sit in the comb's dip at 0 Hz. Made up by as much as 8 times
[[gnu::always_inline]] inline float comb_makeup(float bandwidth, float position) {
	const float x = 2.f * bandwidth * position;
	if (x >= 1.f) {
		return 0.70710678f; // 1 / √2, the average
	}
	Argon<float> sine;
	Argon<float> cosine;
	modal_internal::sin_cos(Argon<float>{3.14159265f * std::min(x, 1.f - x)}, sine, cosine); // sin(πx)
	Argon<float> pi_x{3.14159265f * x};
	const float sinc = sine.GetLane<0>() * neon::reciprocal<2>(pi_x.Max(Argon<float>{1e-6f})).GetLane<0>();
	const Argon<float> gain{2.f * (1.f - sinc)};
	return neon::reciprocal_sqrt<2>(gain.Max(Argon<float>{1.f / 64.f})).GetLane<0>();
}

/// Samples in a period at phase @p increment (UQ32)
[[gnu::always_inline]] inline float period_of(uint32_t increment) {
	// 1/x by NEON's estimate and two Newton steps (a VFP divide would hold the A9 up), times 2^32
	Argon<float> r = neon::reciprocal<2>(Argon<uint32_t>{increment}.ConvertTo<float>());
	return r.GetLane<0>() * 4294967296.f;
}

/// A periodic exciter's level before its colour make-up: its dry output mostly under half kExciterCeiling
constexpr float kPitchedNoiseLevel = 0.3f;
/// A pulse train's level before its colour make-up: its pulses, about 1 at their tallest, under half
/// kExciterCeiling
constexpr float kPulseLevel = 0.45f;

/// The least any make-up's power is taken as, so it's never 1 / √0
constexpr float kLeastPower = 1e-9f;

/// What a periodic exciter's sustain make-up (sustain_makeup()) is scaled by, so it's about as loud as noise into the
/// same resonator: one for each, as their dry levels differ. A periodic exciter's is centred on noise. A pulse train's
/// is 3.4 dB under that, about the most that keeps an undamped string at 220 Hz under clipping at half-scale gain
constexpr float kPitchedNoiseSustainMakeup = 0.441f;
constexpr float kPulseSustainMakeup = 1.78f;
/// A pulse train with its signs flipped at random (u = 1): its scale, which the steady train's (kPulseSustainMakeup)
/// fades to as μ² falls. Its pulses land on the same point of every period, so in a resonator at their pitch they add
/// up to one click going round with its height wandering, peakier than noise: at this scale an undamped string at
/// 220 Hz clips now and then, at half-scale gain. Kept for its level, louder over clipping
constexpr float kPulseNoisyMakeup = 1.f;

/// Whether @p exciter repeats at the note's period (PITCHED_NOISE, PULSED), so it builds up in a resonator at its
/// pitch
[[gnu::always_inline]] inline bool periodic(Exciter exciter) {
	return exciter == Exciter::PITCHED_NOISE || exciter == Exciter::PULSED;
}

/// How a periodic exciter's sustain make-up (sustain_makeup()) takes the signs of its pulses
struct SustainSigns {
	Argon<float> lined_up; ///< 2μ² − 1, μ being a pulse's sign on average: 1 for a periodic waveform, which has none
	Argon<float> scale;    ///< k: kPitchedNoiseSustainMakeup or kPulseSustainMakeup
};
/// @p exciter's, its pulses' signs flipped with a chance of @p flip
[[gnu::always_inline]] inline SustainSigns sustain_signs(Exciter exciter, Argon<float> flip) {
	const Argon<float> one{1.f};
	if (exciter == Exciter::PITCHED_NOISE) {
		return {.lined_up = one, .scale = Argon<float>{kPitchedNoiseSustainMakeup}};
	}
	const Argon<float> mean_sign = one - (flip + flip);
	const Argon<float> squared = mean_sign * mean_sign;
	return {.lined_up = (squared + squared) - one,
	        .scale = Argon<float>{kPulseNoisyMakeup} + (squared * (kPulseSustainMakeup - kPulseNoisyMakeup))};
}

/// How many octaves @p target's resonator falls by over one of its periods with no damping, in every lane: 16 to the
/// damping's menu value times that damped (decay_rate()). A string's fundamental decays at decay_rate(). A modal
/// family's mode at ratio 1 does at that times its bends' decay (modal_decays(): its slope factor is 1 there, and it
/// doesn't radiate), which is a drum's kDrumDecay
[[gnu::always_inline]] inline Argon<float> undamped_fall(const ExciterTarget& target) {
	const Argon<float> decay = modal_internal::relative_decay(target.resonator, target.shape);
	const Argon<float> increment = Argon<uint32_t>{target.increment}.ConvertTo<float>();
	const Argon<float> per_sample = decay * (kLongestDecayRate * 0x1p32f);
	return per_sample * neon::reciprocal<1>(increment * Argon<float>{target.ratio});
}

/// The most octaves a resonator is taken to fall by over a period: 0, near enough
constexpr float kMostFall = 64.f;

/// What a periodic exciter (@p coeffs) is scaled by into @p target's resonator, so a held note builds up in it about as
/// loud as noise does.
///
/// Its harmonics fall on the resonator's, so each period adds to what's still ringing. With g what the fundamental
/// decays to over the resonator's period, it builds up in power by (1 + g)/(1 − g) times what noise does, which adds
/// up in power only. A pulse train's signs, flipped with a chance f, line up by μ² = (1 − 2f)² besides, which makes it
/// 1 + μ²·2g/(1 − g). So it's scaled by k·√((1 − g)/(1 + (2μ² − 1)·g)), k being kPitchedNoiseSustainMakeup or
/// kPulseSustainMakeup, worked out as k·(1 − g)/√((1 − g)·(1 + (2μ² − 1)·g)).
///
/// With no flips, as a periodic waveform has none, μ² is exactly 1, so it's k·√((1 − g)/(1 + g)). It's worked out from
/// the settings, not from the output. 1 for any other exciter, and with no resonator.
///
/// An exciter's for the resonator it's rendered for is in its coefficients (ExciterCoeffs::sustain): periodic_coeffs()
/// works out the same thing alongside the rest
[[gnu::always_inline]] inline float sustain_makeup(const ExciterCoeffs& coeffs, const ExciterTarget& target) {
	if (!periodic(coeffs.type) || target.resonator == Resonator::OFF) {
		return 1.f;
	}
	const SustainSigns signs = sustain_signs(coeffs.type, Argon<float>{coeffs.flip});
	const Argon<float> damped = fast_exp2(menu_of(Argon<float>{target.damping}) * 4.f);
	const Argon<float> g = fast_exp2((damped * undamped_fall(target)).Min(Argon<float>{kMostFall}) * -1.f);
	const Argon<float> one{1.f};
	const Argon<float> lost = one - g;
	const Argon<float> root =
	    neon::reciprocal_sqrt<1>((lost * one.MultiplyAdd(g, signs.lined_up)).Max(Argon<float>{kLeastPower}));
	Argon<float> makeup = lost * root * signs.scale;
	return makeup.GetLane<0>();
}

/// log2 of the colour lowpass's pole for a cutoff at the sample rate, which it's held to: e^(−2π)
constexpr float kPoleOctaves = -6.28318531f * 1.44269504f;
/// The most a colour make-up may be
constexpr float kMostMakeup = 16.f;

/// White noise comes out of a lowpass with pole @p pole at √((1 − pole) / (1 + pole)) of its RMS: what makes that up,
/// to at most 16 times, so colour changes how bright noise is and not how loud. It's worked out as
/// (1 + pole)/√(1 − pole²)
[[gnu::always_inline]] inline Argon<float> colour_makeup(Argon<float> pole) {
	const Argon<float> one{1.f};
	const Argon<float> root = neon::reciprocal_sqrt<1>((one - (pole * pole)).Max(Argon<float>{kLeastPower}));
	return ((one + pole) * root).Min(Argon<float>{kMostMakeup});
}

/// Noise's level before its colour make-up. It doesn't stop, and a resonator builds it up
constexpr float kNoiseLevel = 0.125f;
/// What a burst of thinned noise is scaled by: its samples are ±1, so through the colour lowpass and its make-up its
/// RMS is kNoiseLevel times this, half the exciter's ceiling at 4. Thinned noise needs more than this to be as loud
/// as plain noise once under kBurstShare of its samples are let through: from there down its clicks get no taller,
/// and are let through as bursts that get longer instead
constexpr float kBurstBoost = 4.f;
/// The share of bursts let through, which at kBurstBoost are as loud as plain noise: 1 / (3·kBurstBoost²), plain
/// noise's power being a third of ±1's
constexpr float kBurstShare = 1.f / (3.f * kBurstBoost * kBurstBoost);
/// What thinned noise is made up by, to be as loud as all of it is. @p share of its samples are let through, those
/// within @p share of ±1: against all of them, that's share·(1 + t + t²) of the power, t = 1 − share, and this is
/// 1/√ of that. Never much over kBurstBoost: sparser than that, it's let through in bursts
[[gnu::always_inline]] inline Argon<float> dust_makeup(Argon<float> share) {
	const Argon<float> one{1.f};
	const Argon<float> rest = one - share;
	return neon::reciprocal_sqrt<1>(share * (one + (rest * (one + rest))));
}

/// How far held noise's holds vary in rate, either way, as a share of the rate. At 0 every hold is as long, which at
/// the top of the timbre, a hold of a period, is a null on every harmonic of the note: the more, the more the nulls
/// fill in, the higher harmonics' first. Tuned by ear. Under a half, so a hold's step stays over half the even one
constexpr float kHoldJitter = 0.15f;
static_assert(kHoldJitter >= 0.f && kHoldJitter < 0.5f);

/// colour_makeup() for noise held for @p hold samples, which has more of its power low down, so more of it gets
/// through the lowpass. With w the share of white noise's power that gets through and H the hold, held noise's share
/// is taken as H·w / (1 + (H − 1)·w): about H·w when the lowpass is well below the hold rate, and close to 1 when
/// it's well above
///
/// With p the pole, 1/√ of that share is √(t/b), t = (1 + p) + (H − 1)·(1 − p) and b = H·(1 − p), worked out as
/// t/√(t·b)
[[gnu::always_inline]] inline Argon<float> held_makeup(Argon<float> pole, Argon<float> hold) {
	const Argon<float> one{1.f};
	const Argon<float> lost = one - pole;
	const Argon<float> bottom = hold * lost;
	const Argon<float> top = (one + pole) + (bottom - lost);
	const Argon<float> root = neon::reciprocal_sqrt<1>((top * bottom).Max(Argon<float>{kLeastPower}));
	return (top * root).Min(Argon<float>{kMostMakeup});
}

/// @p x held to at most 1, in every lane, and 0 where it isn't over 0, as a NaN isn't
[[gnu::always_inline]] inline Argon<float> up_to_one(Argon<float> x) {
	const Argon<float> zero{0.f};
	return (x > zero).Select(x.Min(Argon<float>{1.f}), zero);
}

/// Timbre as one sweep from its bottom to its top, for the exciters it takes one way (PITCHED_NOISE, PULSED), in every
/// lane: u = (timbre + 1)/2, from 0 at −25 on the menu to 1 at +25. A NaN's 0
[[gnu::always_inline]] inline Argon<float> unipolar_timbre(float timbre) {
	return up_to_one((Argon<float>{timbre} + Argon<float>{1.f}) * 0.5f);
}

/// A strike's settings
[[gnu::always_inline]] inline ExciterCoeffs strike_coeffs(const SourceSetup& setup) {
	const float hard = (clamp_lane(setup.exciter_params.timbre, -1.f, 1.f) + 1.f) * 0.5f; // 0 to 1
	const float period = period_of(setup.increment);
	// 400 samples (9 ms, a felt mallet) down to 2 (a click), never longer than the note's period
	const float octaves = 7.64385619f * (1.f - hard);
	const float length =
	    Argon<float>{exp2_lane(octaves + 1.f)}.Min(Argon<float>{period}).Max(Argon<float>{2.f}).GetLane<0>();
	const float step = reciprocal_lane(length);
	// Taller the shorter it is, as √(28 / length) (at most 2), so it's about as loud at either end.
	Argon<float> level = (neon::reciprocal_sqrt<1>(Argon<float>{length}) * 5.29150262f).Min(Argon<float>{2.f});
	return {.type = Exciter::STRIKE,
	        .length = static_cast<uint32_t>(length),
	        .step = step,
	        .threshold = 0,
	        .pole = 0.f,
	        .level = level.GetLane<0>(),
	        .bandwidth = 2.f * period * step};
}

/// log2 of the colour lowpass's corner in harmonics of the note is this plus this times colour: 1 to 64
constexpr float kColourOctaves = 3.f;

/// Colour from a source's params, held to −1 to 1, in every lane
[[gnu::always_inline]] inline Argon<float> colour_of(const SourceParams& params) {
	return Argon<float>{params.colour}.Max(Argon<float>{-1.f}).Min(Argon<float>{1.f});
}

/// A pluck's settings: noise through the colour lowpass, two of the note's periods long down to a quarter of one
[[gnu::always_inline]] inline ExciterCoeffs pluck_coeffs(const SourceSetup& setup) {
	const Argon<float> hard =
	    (Argon<float>{clamp_lane(setup.exciter_params.timbre, -1.f, 1.f)} + Argon<float>{1.f}) * 0.5f;
	const Argon<float> colour = colour_of(setup.exciter_params);
	const Argon<float> increment = Argon<uint32_t>{setup.increment}.ConvertTo<float>();
	// Lane 0 the corner's harmonics, lane 1 the length in periods
	Argon<float> powers =
	    fast_exp2(Argon<float>{kColourOctaves, 1.f, 0.f, 0.f} + (colour * Argon<float>{kColourOctaves, 0.f, 0.f, 0.f})
	              + (hard * Argon<float>{0.f, -3.f, 0.f, 0.f}));
	const Argon<float> harmonics{powers.GetLane<0>()};
	const Argon<float> periods{powers.GetLane<1>()};
	Argon<float> pole =
	    fast_exp2(((harmonics * increment) * (kPoleOctaves * 0x1p-32f)).Max(Argon<float>{kPoleOctaves}));
	Argon<float> length =
	    (periods * neon::reciprocal<2>(increment) * 0x1p32f).Max(Argon<float>{4.f}).Min(Argon<float>{16384.f});
	Argon<float> step = neon::reciprocal<2>(length);
	return {.type = Exciter::PLUCK,
	        .length = length.ConvertTo<uint32_t>().GetLane<0>(),
	        .step = step.GetLane<0>(),
	        .threshold = 0,
	        .pole = pole.GetLane<0>(),
	        .level = colour_makeup(pole).GetLane<0>(),
	        .bandwidth = powers.GetLane<0>()}; // the colour lowpass's corner
}

/// A periodic exciter's settings (PITCHED_NOISE, PULSED), with its sustain make-up for the resonator it's rendered for,
/// @p target.
///
/// They come to seven powers and roots, some waiting on others. They're worked out as three vectors, a lane each, as
/// one power takes the A9 as long as four:
///
///             lane 0        lane 1                 lane 2                     lane 3
///     first   harmonics     harmonics / steps      16^damping (decay_rate())  steps
///     second  colour pole   pole over the steps    g (sustain_makeup())       1
///     third   its make-up   its make-up            sustain make-up            pulse rate level
///
/// The first two are powers of 2 and the third t/√(t·b), which is √(t/b).
///
/// PITCHED_NOISE has from 4 steps a period at u = 0 up to the most the note can use at 1, never more than it has
/// samples: 2^b steps, crossfaded between the step counts either side of b (pitched.h's steps_for()). Its steps are its
/// samples: it's flat up to half of them, where noise is flat up to half the sample rate. So its make-up is noise's at
/// the cutoff over the steps, and colour leaves it as loud at every pitch and step count. The steps are 2^b, b's
/// fraction and all, so the make-up follows the crossfade without a jump. It has no harmonics above half its steps.
///
/// PULSED flips each pulse's sign with a chance of u/2: a plain pulse train at u = 0, and at 1 signs as random as
/// velvet noise's. Noise's make-up leaves it as loud at every colour: a pulse train with a period of P samples has, in
/// any band that holds a few of its harmonics, 1/P of white noise's power, so the lowpass takes as much of it as of
/// noise. Its level for its rate, into a resonator or none, is √(P / P₂₂₀), P₂₂₀ being 220 Hz's period: a train's power
/// goes as its pulse rate, so this keeps it about as loud at every pitch as it is at 220 Hz. P / P₂₂₀ is held to at
/// most 4, so it's at most 2 and a note below 55 Hz is as loud as 55 Hz's, its pulses no taller
template <Exciter kType>
[[gnu::always_inline]] inline ExciterCoeffs periodic_coeffs(const SourceSetup& setup, const ExciterTarget& target) {
	constexpr bool kPulsed = kType == Exciter::PULSED;
	const Argon<float> u = unipolar_timbre(setup.exciter_params.timbre);
	const Argon<float> colour = colour_of(setup.exciter_params);
	const Argon<float> increment = Argon<uint32_t>{setup.increment}.ConvertTo<float>();
	Argon<float> flip = u * 0.5f;
	const SustainSigns signs = sustain_signs(kType, flip);
	const Argon<float> steps = kPulsed ? Argon<float>{0.f} : pitched::steps_log2(u, increment);

	// (Whatever's ready last goes in last)
	const Argon<float> damping = menu_of(Argon<float>{target.damping});
	Argon<float> first = fast_exp2(Argon<float>{kColourOctaves, kColourOctaves, 0.f, 0.f}
	                                   .MultiplyAdd(colour, Argon<float>{kColourOctaves, kColourOctaves, 0.f, 0.f})
	                                   .MultiplyAdd(damping, Argon<float>{0.f, 0.f, 4.f, 0.f})
	                                   .MultiplyAdd(steps, Argon<float>{0.f, -1.f, 0.f, 1.f}));

	const Argon<float> octaves = Argon<float>{0.f, kPoleOctaves, 0.f, 0.f}
	                                 .MultiplyAdd(increment, Argon<float>{kPoleOctaves * 0x1p-32f, 0.f, 0.f, 0.f})
	                                 .MultiplyAdd(undamped_fall(target), Argon<float>{0.f, 0.f, -1.f, 0.f});
	Argon<float> second = fast_exp2((first * octaves).Max(Argon<float>{kPoleOctaves, kPoleOctaves, -kMostFall, 0.f}));

	constexpr float kOver220 = 44100.f / (220.f * 4294967296.f);
	const Argon<float> rate = (increment * kOver220).Max(Argon<float>{0.25f}); // of 220 Hz's, no less than 55 Hz's
	const Argon<float> top = Argon<float>{1.f}.MultiplyAdd(second, Argon<float>{1.f, 1.f, -1.f, 0.f});
	Argon<float> signed_part{-1.f, -1.f, 1.f, 0.f};
	Argon<float> rest{1.f};
	if constexpr (kPulsed) {
		signed_part = Argon<float>{-1.f, -1.f, 0.f, 0.f}.MultiplyAdd(signs.lined_up, Argon<float>{0.f, 0.f, 1.f, 0.f});
		rest = Argon<float>{1.f, 1.f, 1.f, 0.f}.MultiplyAdd(rate, Argon<float>{0.f, 0.f, 0.f, 1.f});
	}
	const Argon<float> bottom = rest.MultiplyAdd(second, signed_part);
	const Argon<float> root = neon::reciprocal_sqrt<1>((top * bottom).Max(Argon<float>{kLeastPower}));
	const Argon<float> third = (top * root).Min(Argon<float>{kMostMakeup});

	const Argon<uint32_t> resonates{0u - static_cast<uint32_t>(target.resonator != Resonator::OFF)};
	Argon<float> sustain =
	    resonates.BitwiseSelect(Argon<float>{third.GetHigh(), third.GetHigh()} * signs.scale, Argon<float>{1.f});
	Argon<float> level = third * (kPulsed ? kPulseLevel : kPitchedNoiseLevel);
	Argon<float> after = kPulsed ? sustain * Argon<float>{third.GetHigh().GetLane<1>()} : sustain;
	// The colour lowpass's corner, and half the steps
	Argon<float> bandwidth = kPulsed ? first : first.Min(Argon<float>{first.GetLane<3>()} * 0.5f);

	return {.type = kType,
	        .length = 0,
	        .step = 0.f,
	        .threshold = 0,
	        .pole = second.GetLane<0>(),
	        .level = analog::scalar_lane<kPulsed ? 0 : 1>(level),
	        .bandwidth = bandwidth.GetLane<0>(),
	        .increment = setup.increment,
	        .steps = pitched::steps_for(steps),
	        .flip = kPulsed ? flip.GetLane<0>() : 0.f,
	        .sustain = sustain.GetLane<0>(),
	        .after = after.GetLane<0>()};
}

/// Sustained noise's settings. It costs the same wherever timbre is: what thins it below 0 and what holds it above are
/// both worked out every time, and do nothing on the other side.
///
/// At timbre 0 it's all of the noise. Below that it's thinned, to 1 sample in 2^12 at the bottom, and made up to be as
/// loud: as clicks, the samples within 2^(12·timbre) of ±1, or once those are too few, as bursts. So sparse that its
/// clicks would be taller than kBurstBoost, it's bursts of that height, kBurstShare of them let through, each
/// kBurstShare / share samples long, so there are as many as there'd be clicks.
///
/// From timbre 0 up it's held for P^timbre samples, P the note's period: a new value every sample at 0, about once a
/// period at +1, each hold's length varying (kHoldJitter)
[[gnu::always_inline]] inline ExciterCoeffs noise_coeffs(const SourceSetup& setup) {
	const Argon<float> timbre{setup.exciter_params.timbre};
	const Argon<float> below = up_to_one(-timbre);
	const Argon<float> above = up_to_one(timbre);
	const Argon<float> colour = colour_of(setup.exciter_params);
	const Argon<float> increment = Argon<uint32_t>{setup.increment}.ConvertTo<float>();
	const Argon<float> log2_period = Argon<float>{32.f} - fast_log2(increment);
	const Argon<float> log2_hold = above * log2_period;

	// Lane 0 the colour lowpass's corner in harmonics, lane 1 the share let through, lane 2 the hold in samples, lane 3
	// its clock's step, 2^32 / hold: just under 2^32 at the least hold, a new value nearly every sample
	constexpr float kMostStep = 4294967040.f;
	Argon<float> first = fast_exp2(Argon<float>{kColourOctaves, 0.f, 0.f, 32.f}
	                                   .MultiplyAdd(colour, Argon<float>{kColourOctaves, 0.f, 0.f, 0.f})
	                                   .MultiplyAdd(below, Argon<float>{0.f, -12.f, 0.f, 0.f})
	                                   .MultiplyAdd(log2_hold, Argon<float>{0.f, 0.f, 1.f, -1.f}))
	                         .Min(Argon<float>{kMostStep});
	const Argon<float> share{first.GetLane<1>()};
	const Argon<float> hold{first.GetLane<2>()};
	const Argon<float> even_step{first.GetLane<3>()};

	// Lane 0 the lowpass's pole, lane 1 how many harmonics the hold rate reaches, period / hold
	const Argon<float> cutoff = (first * (increment * (kPoleOctaves * 0x1p-32f))).Max(Argon<float>{kPoleOctaves});
	Argon<float> second = fast_exp2((cutoff * Argon<float>{1.f, 0.f, 0.f, 0.f})
	                                    .MultiplyAdd(log2_period - log2_hold, Argon<float>{0.f, 1.f, 0.f, 0.f}));
	const Argon<float> pole{second.GetLane<0>()};
	const Argon<float> one{1.f};

	// As loud thinned: made up as clicks, or in bursts by kBurstBoost
	const Argon<float> burst_share{kBurstShare};
	const auto bursts = share < burst_share;
	Argon<float> level =
	    held_makeup(pole, hold) * bursts.Select(Argon<float>{kBurstBoost}, dust_makeup(share)) * kNoiseLevel;
	// The hold clock's step: held, each is the even one give or take up to kHoldJitter of it, short of taking it past
	// the most it can be. In bursts it's 2^32 over their length
	const Argon<uint32_t> held{(above > Argon<float>{0.f}).native()};
	const Argon<uint32_t> step = even_step.ConvertTo<uint32_t>() & held;
	Argon<uint32_t> hold_step = bursts.Select((share * (4294967296.f / kBurstShare)).ConvertTo<uint32_t>(), step);
	Argon<uint32_t> jitter =
	    (even_step * kHoldJitter).Min(Argon<float>{kMostStep} - even_step).ConvertTo<uint32_t>() & held;
	Argon<uint32_t> threshold = ((one - bursts.Select(burst_share, share)) * 2147483647.f).ConvertTo<uint32_t>();
	Argon<uint32_t> bursting{bursts.native()};
	Argon<float> bandwidth = first.Min(Argon<float>{second.GetLane<1>()});

	// (Set one at a time: GCC clears a braced ExciterCoeffs by calling memset(), saving all of these around it)
	ExciterCoeffs coeffs;
	coeffs.type = Exciter::NOISE;
	coeffs.length = 0;
	coeffs.step = 0.f;
	coeffs.threshold = threshold.GetLane<0>();
	coeffs.pole = second.GetLane<0>();
	coeffs.level = level.GetLane<0>();
	coeffs.bandwidth = bandwidth.GetLane<0>();
	coeffs.hold = hold_step.GetLane<0>();
	coeffs.hold_jitter = jitter.GetLane<0>();
	coeffs.bursts = static_cast<bool>(bursting.GetLane<0>() & 1u);
	return coeffs;
}

/// An exciter's settings from its source's params and note, and the resonator it's rendered for. Timbre is how hard
/// (strike, pluck), how dense below 0 and how long held above it (noise), how many steps (periodic), or how many signs
/// are flipped (pulses); colour how bright, as a lowpass at 1 to 64 times the note's frequency
ExciterCoeffs exciter_coeffs(const SourceSetup& setup, const ExciterTarget& target) {
	switch (setup.exciter) {
	case Exciter::STRIKE:
		return strike_coeffs(setup);
	case Exciter::PLUCK:
		return pluck_coeffs(setup);
	case Exciter::PITCHED_NOISE:
		return periodic_coeffs<Exciter::PITCHED_NOISE>(setup, target);
	case Exciter::PULSED:
		return periodic_coeffs<Exciter::PULSED>(setup, target);
	default:
		return noise_coeffs(setup);
	}
}

/// What a periodic exciter's made up for in @p setup's resonator
[[gnu::always_inline]] inline ExciterTarget exciter_target(const SourceSetup& setup) {
	return {.increment = setup.increment,
	        .ratio = setup.ratio,
	        .damping = setup.resonator_params.colour,
	        .shape = setup.resonator_params.shape,
	        .resonator = setup.resonator};
}

/// @p key with @p value mixed in. Each step can be undone, so when just one of the values mixed into a key moves, the
/// key always does. When several move at once, one time in 2^32 it doesn't, and what's kept is a move behind
[[gnu::always_inline]] inline uint32_t mix(uint32_t key, uint32_t value) {
	key = (key ^ value) * 0x9E3779B1u;
	return key ^ (key >> 15);
}
[[gnu::always_inline]] inline uint32_t mix(uint32_t key, float value) {
	return mix(key, std::bit_cast<uint32_t>(value));
}

/// @p key with all a periodic exciter's made up for in @p target's resonator mixed in (exciter_target())
[[gnu::always_inline]] inline uint32_t mix_target(uint32_t key, const SourceSetup& target) {
	key = mix(key, target.increment);
	key = mix(key, target.ratio);
	key = mix(key, target.resonator_params.colour);
	key = mix(key, target.resonator_params.shape);
	return mix(key, static_cast<uint32_t>(target.resonator));
}

/// @p setup's exciter's settings to be rendered for @p target's resonator. A sustained one's are kept in its state, and
/// worked out again (exciter_coeffs()) only when something they come from has moved. A strike's or a pluck's aren't, as
/// it's soon over
[[gnu::always_inline]] inline ExciterCoeffs exciter_settings(const SourceSetup& setup, const SourceSetup& target) {
	const Exciter type = setup.exciter;
	if (!sustained(type)) {
		return exciter_coeffs(setup, exciter_target(target));
	}
	uint32_t key = mix(static_cast<uint32_t>(type), setup.increment);
	key = mix(key, setup.exciter_params.timbre);
	key = mix(key, setup.exciter_params.colour);
	if (periodic(type)) {
		key = mix_target(key, target);
	}
	KeptSettings& kept = setup.state->exciter.kept;
	if (!kept.valid || kept.key != key) {
		const ExciterCoeffs coeffs = exciter_coeffs(setup, exciter_target(target));
		kept.key = key;
		kept.pole = coeffs.pole;
		kept.level = coeffs.level;
		kept.bandwidth = coeffs.bandwidth;
		if (type == Exciter::NOISE) {
			kept.threshold = coeffs.threshold;
			kept.hold = coeffs.hold;
			kept.hold_jitter = coeffs.hold_jitter;
			kept.bursts = coeffs.bursts;
		}
		else {
			if (type == Exciter::PULSED) {
				kept.flip = coeffs.flip;
			}
			else {
				kept.blend = coeffs.steps.blend;
				kept.coarse = static_cast<uint8_t>(coeffs.steps.coarse);
			}
			kept.sustain = coeffs.sustain;
			kept.after = coeffs.after;
		}
		kept.valid = true;
		kept.cross_valid = false;
		return coeffs;
	}
	ExciterCoeffs coeffs;
	coeffs.type = type;
	coeffs.length = 0;
	coeffs.step = 0.f;
	coeffs.threshold = 0;
	coeffs.pole = kept.pole;
	coeffs.level = kept.level;
	coeffs.bandwidth = kept.bandwidth;
	if (type == Exciter::NOISE) {
		coeffs.threshold = kept.threshold;
		coeffs.hold = kept.hold;
		coeffs.hold_jitter = kept.hold_jitter;
		coeffs.bursts = kept.bursts;
		return coeffs;
	}
	coeffs.increment = setup.increment;
	if (type == Exciter::PULSED) {
		coeffs.flip = kept.flip;
	}
	else {
		coeffs.steps = {.coarse = kept.coarse,
		                .fine = std::min<uint32_t>(kept.coarse + 1u, pitched::kStepsLog2),
		                .blend = kept.blend};
	}
	coeffs.sustain = kept.sustain;
	coeffs.after = kept.after;
	return coeffs;
}

/// Bring a source's string coefficients (string_coeffs()) up to date in its @p cache, and return whether they changed.
/// If they did, @p before is given the last ones, which is where a glide starts from (plan_glide()).
///
/// They're worked out again only when their inputs change: the period after legal_string_period(), the damping clamped
/// to 1e-12 to 1, and the stiffness as passed, which the one caller keeps within 0 to kStiffestString. The
/// tone comes from the damping. If the cache last held modal coefficients, it's reset first, so the first call always
/// works them out.
[[gnu::noinline]] bool update_string_coeffs(CoefficientCache& cache, float period, float damping, float stiffness,
                                            CoefficientCache::String& before) {
	const float effective_period = legal_string_period(period);
	const float effective_damping = clamp_lane(damping, 1e-12f, 1.f);
	if (cache.kind != CoefficientCache::Kind::STRING) {
		cache.payload.string = {};
		cache.kind = CoefficientCache::Kind::STRING;
	}
	CoefficientCache::String& saved = cache.payload.string;
	// The keys compare by their bits, by same_bits(). The period is at least kMinStringPeriod, the damping 1e-12,
	// and a stiffness of 0 comes out +0, never −0
	if (same_bits(saved.period_input, effective_period) && same_bits(saved.damping, effective_damping)
	    && same_bits(saved.stiffness, stiffness)) {
		PHYSICAL_COUNT(string_hits);
		return false;
	}
	before = saved;
	// Darker as it's damped: its tone falls from kUndampedStringTone to 0 in a straight line across the damping's menu
	// (a square law, undone by menu_of())
	const float tone = kUndampedStringTone * (1.f - menu_of(damping));
	saved.coeffs = string_coeffs(effective_period, effective_damping, tone, stiffness);
	saved.period_input = effective_period;
	saved.damping = effective_damping;
	saved.tone = tone;
	saved.stiffness = stiffness;
	PHYSICAL_COUNT(string_recomputes);
	return true;
}

/// Bring a source's modal coefficients (modal_coeffs()) up to date in its cache, recomputing only the parts whose
/// inputs change, and return them.
///
/// The cache holds three parts, each with its own key:
/// - The mode ratios and their decay factors, from modal_ratios() and modal_decays(), keyed on the family and the
///   structure held to 0 to 1. Everything that reads the structure holds it to that range, family_bends() for the
///   bends and structure_blend() for the weights, so a structure moving outside it changes nothing and recomputes
///   nothing. The pitch moves far more often than these.
/// - The recurrence, a1 and −a2, keyed on the family, @p increment, the damping (clamped to 1e-12 to 1) and the held
///   structure.
/// - The input weights b, only if @p excited: the modes are being struck this block. Keyed on the position and
///   bandwidth, each held to at least 0, and recomputed whenever the recurrence is. A recurrence recomputed while not
///   excited marks the weights stale.
///
/// If the source's cache last held string coefficients, it's reset first. While not excited, b is left as it was, and
/// @p position and @p bandwidth aren't read.
[[gnu::noinline]] CoefficientCache::Modal& update_modal_coeffs(SourceState& source, Resonator family,
                                                               uint32_t increment, float damping, float structure,
                                                               float position, float bandwidth, bool excited) {
	CoefficientCache& cache = source.coefficients;
	if (cache.kind != CoefficientCache::Kind::MODAL) {
		cache.payload.modal = {};
		cache.kind = CoefficientCache::Kind::MODAL;
	}
	CoefficientCache::Modal& saved = cache.payload.modal;
	const float effective_damping = clamp_lane(damping, 1e-12f, 1.f);
	const float effective_structure = clamp_lane(structure, 0.f, 1.f);
	// Each held to at least 0: the value itself when is_positive_bits() says it's above 0, as > 0 decides for every
	// number, else +0, so −0 comes out +0 and the keys don't flip between the two. A NaN with its sign bit clear is
	// kept as it is, where > 0 would give 0
	const float effective_position = is_positive_bits(position) ? position : 0.f;
	const float effective_bandwidth = is_positive_bits(bandwidth) ? bandwidth : 0.f;
	const uint8_t family_key = static_cast<uint8_t>(family);
	// The float keys compare by their bits, by same_bits(). None of them can come out −0 here: the damping is at least
	// 1e-12, NEON's max makes −0 +0 for the structure, and the position and bandwidth are held as above
	const bool structure_changed = !same_bits(saved.structure, effective_structure);
	const bool recurrence_changed = !saved.recurrence_valid || saved.family != family_key
	                                || saved.increment != increment || !same_bits(saved.damping, effective_damping)
	                                || structure_changed;
	if (recurrence_changed) {
		if (!saved.recurrence_valid || saved.family != family_key || structure_changed) {
			const ModeBends bends = modal_internal::family_bends(family, effective_structure);
			const std::array<Argon<float>, 2> ratios = modal_internal::modal_ratios(family, bends);
			ratios[0].StoreTo(&saved.ratios[0]);
			ratios[1].StoreTo(&saved.ratios[4]);
			const std::array<Argon<float>, 2> factors = modal_internal::modal_decays(family, bends, ratios);
			factors[0].StoreTo(&saved.factors[0]);
			factors[1].StoreTo(&saved.factors[4]);
			PHYSICAL_COUNT(modal_ratio_recomputes);
		}
		const std::array<Argon<float>, 2> ratios{Argon<float>::Load(&saved.ratios[0]),
		                                         Argon<float>::Load(&saved.ratios[4])};
		const std::array<Argon<float>, 2> factors{Argon<float>::Load(&saved.factors[0]),
		                                          Argon<float>::Load(&saved.factors[4])};
		ModalCoeffs computed = modal_coeffs(family, ratios, factors, increment, effective_damping, effective_structure,
		                                    effective_position, effective_bandwidth, excited);
		for (size_t h = 0; h < 2; h++) {
			computed.a1[h].StoreTo(&saved.a1[4 * h]);
			computed.minus_a2[h].StoreTo(&saved.minus_a2[4 * h]);
		}
		saved.family = family_key;
		saved.increment = increment;
		saved.damping = effective_damping;
		saved.structure = effective_structure;
		saved.recurrence_valid = true;
		saved.weights_valid = false;
		PHYSICAL_COUNT(modal_recurrence_recomputes);
		if (excited) {
			for (size_t h = 0; h < 2; h++) {
				computed.b[h].StoreTo(&saved.b[4 * h]);
			}
			saved.position = effective_position;
			saved.bandwidth = effective_bandwidth;
			saved.weights_valid = true;
			PHYSICAL_COUNT(modal_weight_recomputes);
		}
	}
	else {
		PHYSICAL_COUNT(modal_recurrence_hits);
		if (excited) {
			if (!saved.weights_valid || !same_bits(saved.position, effective_position)
			    || !same_bits(saved.bandwidth, effective_bandwidth)) {
				const std::array<Argon<float>, 2> ratios{Argon<float>::Load(&saved.ratios[0]),
				                                         Argon<float>::Load(&saved.ratios[4])};
				// The recurrence's sin ω is worked out again from the cached ratios.
				// It isn't cached, which keeps the cache small.
				std::array<Argon<float>, 2> weights = modal_internal::modal_input_coeffs(
				    family, ratios, increment, effective_structure, effective_position, effective_bandwidth);
				for (size_t h = 0; h < 2; h++) {
					weights[h].StoreTo(&saved.b[4 * h]);
				}
				saved.position = effective_position;
				saved.bandwidth = effective_bandwidth;
				saved.weights_valid = true;
				PHYSICAL_COUNT(modal_weight_recomputes);
			}
			else {
				PHYSICAL_COUNT(modal_weight_hits);
			}
		}
	}
	return saved;
}

/// The exciter's block, from @p excitation, times @p scale, added into @p out (no resonator)
[[gnu::noinline]] void write_excitation(int32_t* out, int32_t n, const float* excitation, float scale) {
	const Argon<float> scale_vector{scale};
	for (int32_t i = 0; i < n; i += 4) {
		const Argon<int32_t> sample = (Argon<float>::Load(excitation + i) * scale_vector).ConvertTo<int32_t, 31>();
		Argon<int32_t>::Load(out + i).AddSaturate(sample).StoreTo(out + i);
	}
}

/// How far sharp @p family starts when struck or plucked at its stretch level: a string's kStringPitchDrop, or
/// modal.h's kPitchDrop
[[gnu::always_inline]] inline float pitch_drop(Resonator family) {
	if (family == Resonator::STRING) {
		return kStringPitchDrop;
	}
	const auto index = std::clamp<int32_t>(static_cast<int32_t>(family) - static_cast<int32_t>(Resonator::BAR), 0, 2);
	return modal_internal::kPitchDrop[index];
}

/// A resonator's @p increment, pulled sharp by its stretch: a modal head's from stretch_at(), a string's from
/// string_stretch(), each as its last block ended. Anything under kStretchFloor, a cent sharp, is left at pitch, so
/// the coefficients stay cached once it's settled
[[gnu::always_inline]] inline uint32_t stretched_increment(uint32_t increment, float depth,
                                                           const ResonatorState& resonator) {
	if (depth <= 0.f) {
		return increment;
	}
	if (resonator.stretch < kStretchFloor) {
		return increment;
	}
	const float stretched = static_cast<float>(increment) * (1.f + resonator.stretch);
	return static_cast<uint32_t>(std::min(stretched, 2147483520.f));
}

/// How often a resonator's stretch, and a string's stiffness, are moved on, in samples: 6 ms.
///
/// They drift for the first quarter second or so of a note, a drum's for as long as it rings. Each time they move, the
/// resonator's coefficients are worked out again, which at every block is a good part of what it costs. In between
/// they're left where they are, so the coefficients stay cached unless the note's own pitch moves
constexpr uint32_t kSettleEvery = 256;

/// Whether what a strike does to a resonator's pitch is moved on this block of @p n samples (kSettleEvery): the samples
/// since it last was, or 0 to leave it. A note on moves it on in its first block, by that block's worth. For any
/// resonator whose pitch goes by how it's struck, called once a block
///
/// @param always Move it on whether it's due or not
[[gnu::always_inline]] inline uint32_t settle(ResonatorState& resonator, int32_t n, bool always = false) {
	const auto samples = static_cast<uint32_t>(n);
	const uint32_t elapsed = resonator.since_settled + samples;
	if (!always && elapsed < kSettleEvery) {
		resonator.since_settled = static_cast<uint16_t>(elapsed);
		return 0;
	}
	resonator.since_settled = 0;
	return elapsed >= ResonatorState::kSettleNow ? samples : elapsed;
}

/// Follow what comes into a resonator (InputTrack): @p level, the level of the exciters feeding it this block of @p n
/// samples (Excitation::level), 0 with none.
///
/// A burst of noise and the start of a bowed note are the same until one of them stops, so every note starts fresh, as
/// if struck. It gets less fresh by the square of its level against the loudest it's been: gone in 200 ms if it holds
/// steady (a bow), hardly changed if it falls away (a pluck made of noise and an envelope). With nothing coming in it
/// stays as it is, so a tail doesn't change as it rings. What comes in after that starts it afresh, and so does a leap
/// to four times the level, as when an LFO lets noise in again.
///
/// The level is the exciters' gains, which are the envelope already, so no samples need measuring.
///
/// @param held Whether it's to stay at its freshest for now
///
/// It decides by the bits of numbers already in memory, so the core never waits for the NEON unit
[[gnu::always_inline]] inline void follow_input(InputTrack& track, float level, bool held, int32_t n) {
	constexpr float kSmoothing = 1.f / (0.025f * 44100.f); // small enough a block for a line to do for e^−x
	constexpr float kFading = 1.f / 44100.f;
	constexpr float kStaling = 1.f / (0.2f * 44100.f);
	constexpr int32_t kFourTimes = 2 << 23; // added to a float's bits
	static_assert(kSmoothing * static_cast<float>(kMaxBlock) < 0.25f);
	if (!is_positive_bits(level)) {
		track.level = 0.f;
		return;
	}
	const auto samples = static_cast<float>(n);
	const float before = track.level;
	const float now = before + ((level - before) * (samples * kSmoothing));
	track.level = now;
	if (std::bit_cast<int32_t>(level) > std::bit_cast<int32_t>(before) + kFourTimes) {
		track.fresh = InputTrack::kFreshest;
		track.most = now;
		return;
	}
	const float most = Argon<float>{track.most * (1.f - (samples * kFading))}.Max(Argon<float>{now}).GetLane<0>();
	track.most = most;
	if (!held && is_positive_bits(track.fresh)) {
		const float share = now * reciprocal_lane(most);
		track.fresh =
		    Argon<float>{track.fresh - (share * share * (samples * kStaling))}.Max(Argon<float>{0.f}).GetLane<0>();
	}
}

/// A modal resonator's head's energy after its block, which sets its stretch (stretch_at()).
///
/// @param coeffs What this block was rendered with, at its stretched pitch.
/// @param at_rest The fundamental's increment, unstretched.
///
/// Each mode's energy is y1² − a1·y1·y2 + a2·y2², which is its amplitude² times sin² ω. So it holds steady through the
/// mode's cycle, and it's weighted by the mode's frequency², as the stretch a mode makes is. The modes' sum is divided
/// by the fundamental's ω² as it was tuned: @p at_rest times 1 + the stretch. That leaves each mode's amplitude² times
/// its ratio², so the same strike stretches it as far whatever the note.
[[gnu::always_inline]] inline float modal_energy(const CoefficientCache::Modal& coeffs, const ResonatorState& resonator,
                                                 uint32_t at_rest) {
	Argon<float> sum{0.f};
	for (size_t h = 0; h < 2; h++) {
		const Argon<float> y1 = Argon<float>::Load(&resonator.modal.modes[4 * h]);
		const Argon<float> y2 = Argon<float>::Load(&resonator.modal.previous[4 * h]);
		Argon<float> q = y1 * y1;
		q = q.MultiplySubtract(Argon<float>::Load(&coeffs.a1[4 * h]) * y1, y2);
		q = q.MultiplySubtract(Argon<float>::Load(&coeffs.minus_a2[4 * h]) * y2, y2); // + a2·y2², minus_a2 being −a2
		sum = sum + q;
	}
	ArgonHalf<float> pairs = sum.GetLow().PairwiseAdd(sum.GetHigh());
	pairs = pairs.PairwiseAdd(pairs);
	// The fundamental's ω as it was tuned (sin ω near enough ω, for any fundamental that rings)
	const float omega = static_cast<float>(at_rest) * (6.28318531f / 4294967296.f) * (1.f + resonator.stretch);
	return pairs.GetLane<0>() * reciprocal_lane(omega * omega);
}

/// How far sharp a resonator is stretched at @p energy: @p depth · 2E / (E + @p reference), as fresh as @p input is. So
/// it's @p depth at the reference and twice it at most, and falls to none as what comes in goes on
[[gnu::always_inline]] inline float stretch_at(float energy, float reference, float depth, const InputTrack& input) {
	return 2.f * depth * min_lane(input.fresh, 1.f) * energy * reciprocal_lane(energy + reference);
}

/// The squares of @p count samples of a string's @p line, from @p at on its ring, summed
[[gnu::always_inline]] inline float ring_squares(const float* line, uint32_t at, uint32_t count) {
	float total = 0.f;
	while (count > 0) {
		const uint32_t run = std::min(count, static_cast<uint32_t>(kStringLength) - at);
		Argon<float> sum{0.f};
		uint32_t i = 0;
		for (; i + 4 <= run; i += 4) {
			const Argon<float> y = Argon<float>::Load(line + at + i);
			sum = sum.MultiplyAdd(y, y);
		}
		const ArgonHalf<float> half = sum.GetLow().PairwiseAdd(sum.GetHigh());
		total += half.PairwiseAdd(half).GetLane<0>();
		for (; i < run; i++) {
			total += line[at + i] * line[at + i];
		}
		count -= run;
		at = 0;
	}
	return total;
}

/// How many blocks a string's energy is moved on between fresh sums (StringState::resum)
constexpr uint32_t kResumBlocks = 32;

/// Whether a string's energy's to be summed afresh for this block of @p n samples, its window to be @p window samples,
/// rather than moved on: now and then, or when there's no window (none yet, or it wasn't followed last block), or
/// either window's no longer than the block
[[gnu::always_inline]] inline bool resum_energy(const StringState& string, int32_t n, uint32_t window) {
	const auto samples = static_cast<uint32_t>(n);
	return string.window == 0 || string.resum == 0 || window <= samples || string.window <= samples;
}

/// A string's energy before its block of @p n samples, to go from @p start in its @p line, is played: the samples
/// leaving its window (StringState::window_squares) taken out, as it moves on to the block's end and to @p window
/// samples (its taps' whole period). Before, as the block's samples will write over some of them: they're at most
/// kMaxStringPeriod back from start, inside the ring. If it's to be summed afresh instead (resum_energy()), nothing.
/// Called only for the blocks in which the string's energy is measured (render_string_source()'s measuring).
[[gnu::always_inline]] inline void string_energy_before(StringState& string, const float* line, uint32_t start,
                                                        int32_t n, uint32_t window) {
	if (resum_energy(string, n, window)) {
		return;
	}
	const auto samples = static_cast<uint32_t>(n);
	const uint32_t was = string.window;
	// The window was [start − was, start); it's to be [start + n − window, start + n)
	float drop = ring_squares(line, ring_back(start, was), samples); // the n oldest go
	if (window > was) {
		drop -= ring_squares(line, ring_back(start, window - samples), window - was); // older ones come in
	}
	else if (window < was) {
		drop += ring_squares(line, ring_back(start, was - samples), was - window); // and more go
	}
	string.window_squares = std::max(string.window_squares - drop, 0.f);
}

/// Update a string's energy after its block, and return the energy its loop holds.
///
/// The block's new samples are added to the window's sum. When resum_energy() says so, the whole window is summed
/// afresh instead. Called only for the blocks in which the string's energy is measured (render_string_source()'s
/// measuring), so the first block it's measured again sums it afresh.
///
/// @param start Where the block's first sample went in @p line.
/// @param window The window's new length: the taps' whole period.
/// @param fraction How far the period runs past @p window, 0 to 1.
/// @param coeffs The block's coefficients, for the allpass's a.
///
/// The energy returned is the sum of three parts:
/// - The window's squares (StringState::window_squares).
/// - The square of the sample just past the window, times @p fraction. Why: as the fraction carries a bright string's
///   pulse round, the pulse crosses the window's end. Without this part, the energy would jump by a sample's worth.
/// - What the allpass holds, its last four q's squares times (1 − a²), with a its coefficient. Why: the line and the
///   allpass together hold what the loop keeps, losses aside. That stays true however a stiff string's dispersion
///   reshapes its period.
[[gnu::always_inline]] inline float string_energy_after(StringState& string, const float* line, uint32_t start,
                                                        int32_t n, uint32_t window, float fraction,
                                                        const StringCoeffs& coeffs) {
	const uint32_t end = ring_wrap(start + static_cast<uint32_t>(n));
	if (resum_energy(string, n, window)) {
		string.window_squares = ring_squares(line, ring_back(end, window), window);
		string.resum = kResumBlocks;
	}
	else {
		string.window_squares += ring_squares(line, start, static_cast<uint32_t>(n));
		string.resum--;
	}
	string.window = window;
	const float edge = line[ring_back(end, window + 1)];
	const Argon<float> q = Argon<float>::Load(string.allpass.data());
	const Argon<float> squares = q * q;
	ArgonHalf<float> sums = squares.GetLow().PairwiseAdd(squares.GetHigh());
	sums = sums.PairwiseAdd(sums);
	const float a = coeffs.allpass;
	return string.window_squares + (fraction * edge * edge) + (sums.GetLane<0>() * (1.f - (a * a)));
}

/// Set a string's stretch for its next block, from the energy its loop holds.
///
/// @param energy From string_energy_after().
/// @param over_period 1 / the loop's length in samples. @p energy times it is the mean square E.
/// @param depth How far sharp it is at kStringStretchLevel.
///
/// The stretch is stretch_at()'s. A louder string is pulled tighter, so it's sharper, as a real string is.
///
/// Why the energy the loop holds, not the peak or the squares over a period or a block:
/// - A stiff string's overtones go round faster than its fundamental. So the shape of its period keeps changing, and
///   with it the peak and the squares over any stretch of samples. The loop's energy doesn't. A stretch set from those
///   wandered by cents from one period to the next.
/// - A low string's ring is a pulse once a period, which a block catches or misses.
///
/// Limit: this goes by the string's displacement, not its slope, which is what a real string's stretch goes by. So a
/// bright pluck goes no sharper than a dull one as loud.
[[gnu::always_inline]] inline void string_stretch(ResonatorState& resonator, float energy, float over_period,
                                                  float depth) {
	resonator.stretch =
	    stretch_at(energy * over_period, kStringStretchLevel * kStringStretchLevel, depth, resonator.input);
}

/// The most whole periods a string's glide passes in a block: past that (a new note, a jump in pitch) it steps
constexpr uint32_t kMaxGlideWholes = 4;
// Keeps clear_unwritten() and the taps off the comb's history, a glide's runs included (string.h's clear_unwritten()).
// state.h's assert on kCombMaxPeriod is the same sum, with (kMaxBlock − 1) + kMaxGlideWholes + 3 written in as 134.
static_assert(kCombOffset + (kMaxBlock - 1) + kCombMaxPeriod + kMaxGlideWholes + 3 < kStringLength);

/// Part of a string's block whose taps glide on one whole period (string.h's render_string_wide())
struct StringRun {
	StringCoeffs from; ///< The taps as they were just before its first sample
	StringCoeffs to;   ///< And for its last four
	int32_t start;     ///< Its first sample in the block
	int32_t length;    ///< Samples
};

/// string_coeffs_on(), once: a glide's runs need it only now and then, at most a few times a block. The loop's
/// allpass (@p to's) delays the fundamental by @p extra (it hardly changes over a glide), on top of the taps'
/// @p period
[[gnu::noinline]] StringCoeffs glide_coeffs(float period, uint32_t whole, float damping, float tone, float extra,
                                            const StringCoeffs& to) {
	const float loop = period + extra;
	const float over_loop = reciprocal_lane(loop);
	return string_coeffs_on(period, whole, damping, tone, loop, over_loop, sin_pi_times(over_loop), to.allpass);
}

/// Scale @p coeffs's taps by @p gain (string.h's string_moving_gain())
[[gnu::always_inline]] inline void scale_taps(StringCoeffs& coeffs, float gain) {
	Argon<float>::Load(coeffs.taps.data()).Multiply(gain).StoreTo(coeffs.taps.data());
}

/// Plan how a string's taps glide across a block of @p n samples, and return how many runs it takes.
///
/// The period moves in a straight line from @p before's to @p to's. Each time it passes a whole number of samples, a
/// new run starts with its taps on the next whole. That is seamless: at a whole period, the taps on either whole give
/// the same filter (string_coeffs_on()).
///
/// @param before The taps as they were: the coefficient cache's.
/// @param to The taps for the end of the block.
/// @param damping What @p to was worked out for, as the cache keeps it. It moves to this during the first run.
/// @param tone The same for the tone.
/// @param clear The longest period whose taps stay off what the comb has kept.
/// @param runs Filled with the runs: each one's start, length, and taps at both ends.
///
/// Every run starts on a multiple of 8, as the eight-wide loop goes. Every run plays through @p to's allpass, with its
/// taps moved in as far as @p to's are.
///
/// Called only when something's changed. Returns 0, to play the whole block on @p to, when:
/// - the old period was past @p clear, so its taps would reach what the comb has kept;
/// - the allpass came or went (string.h's kMinStiffLoop), so the taps' periods aren't of the same loop;
/// - the period passes more than kMaxGlideWholes wholes, or more than the block has room for runs of eight.
uint32_t plan_glide(const CoefficientCache::String& before, const StringCoeffs& to, float damping, float tone,
                    int32_t n, float clear, std::array<StringRun, kMaxGlideWholes + 1>& runs) {
	const float p0 = before.coeffs.period_samples;
	const float p1 = to.period_samples;
	if (p0 > clear) {
		return 0;
	}
	if (is_negative_bits(before.coeffs.allpass - 1.f) != is_negative_bits(to.allpass - 1.f)) {
		return 0;
	}
	const bool up = p1 > p0;
	const float low = up ? p0 : p1;
	const float high = up ? p1 : p0;
	// The wholes strictly between them
	const uint32_t first = static_cast<uint32_t>(low) + 1;
	auto last = static_cast<uint32_t>(high);
	if (static_cast<float>(last) == high) {
		last--;
	}
	const uint32_t wholes = last >= first ? last - first + 1 : 0;
	if (wholes > kMaxGlideWholes || n < static_cast<int32_t>(8 * (wholes + 1))) {
		return 0;
	}

	// The periods the runs go between, and where each starts: where the line from p0 to p1 passes each whole, to the
	// nearest eight, each at least eight on from the last and leaving the rest room for theirs
	std::array<float, kMaxGlideWholes + 2> points{};
	std::array<int32_t, kMaxGlideWholes + 2> starts{};
	points[0] = p0;
	points[wholes + 1] = p1;
	starts[0] = 0;
	starts[wholes + 1] = n;
	if (wholes > 0) {
		const float per_sample = static_cast<float>(n) * reciprocal_lane(p1 - p0);
		const int32_t latest = ((n - 1) & ~7) - static_cast<int32_t>(8 * wholes);
		for (uint32_t j = 1; j <= wholes; j++) {
			points[j] = static_cast<float>(up ? first + j - 1 : last + 1 - j);
			const auto at = static_cast<int32_t>(((points[j] - p0) * per_sample * 0.125f) + 0.5f) * 8;
			starts[j] = std::clamp(at, starts[j - 1] + 8, latest + static_cast<int32_t>(8 * j));
		}
	}

	// The last block's taps, through this block's allpass
	StringCoeffs was = before.coeffs;
	was.allpass = to.allpass;
	const float extra = to.loop_samples - to.period_samples;
	for (uint32_t j = 0; j <= wholes; j++) {
		const float a = points[j];
		const float b = points[j + 1];
		const auto whole = static_cast<uint32_t>(std::min(a, b));
		StringRun& run = runs[j];
		if (j == 0) {
			run.from = whole == was.period ? was : glide_coeffs(a, whole, before.damping, before.tone, extra, to);
		}
		else {
			run.from = glide_coeffs(a, whole, damping, tone, extra, to);
		}
		run.to = j == wholes && whole == to.period ? to : glide_coeffs(b, whole, damping, tone, extra, to);
		run.start = starts[j];
		run.length = starts[j + 1] - starts[j];
	}
	return wholes + 1;
}

/// What resonator 1's own samples, before its level, are scaled by into resonator 2 (Routing::CHAIN). No more than a
/// fixed scale: two resonances in series multiply where their peaks meet, and the feed is never made up or limited.
///
/// A default string (a pluck, timbre and colour 0, at the default osc volume) at 220 Hz into an undamped body at
/// ratio 1 and structure 0.5 is to ring the body no louder than the body's own default strike (physical_routing_spec's
/// "bounds the feed"). Fed at 1, the bar and bell peak 1.2 and 1.4 s in, the drum 0.3 s, at:
/// - a bar 0.0697, struck 0.00897: 0.129 of it;
/// - a bell 0.0781, struck 0.00986: 0.126;
/// - a drum 0.0272, struck 0.0130: 0.479.
///
/// The largest power of two under all three is 1/8, halved for margin. That leaves the bar and bell 6 dB under their
/// strikes and the drum 18. At structure 0 and 1 the least is a bar at 1, 0.092, still over 1/16
constexpr float kChainFeed = 0x1p-4f;

/// Zero @p block past its @p n samples to the next multiple of 8, as far as the loops read
[[gnu::always_inline]] inline void pad_block(float* block, int32_t n) {
	if ((n & 7) != 0) {
		std::fill(block + n, block + ((n + 7) & ~7), 0.f);
	}
}

/// An exciter's block
struct Excitation {
	const float* samples; ///< The part's scratch block it's in, or null if it wrote nothing this block
	/// How many of the note's harmonics it reaches (exciter_coeffs())
	float bandwidth;
	/// The exciter's gain, full scale 1, while it runs, written or not, and 0 when it doesn't
	float level;
	/// What its block's scaled by into each source's resonator: 1 for the one it was rendered for, and cross_scale()
	/// for the other
	std::array<float, 2> scales;
	bool hit; ///< It's a strike or a pluck
};

/// Whether a source's exciter runs this block: it's part of the note, its gain isn't 0 and, for a strike or a pluck,
/// it isn't over
[[gnu::always_inline]] inline bool exciter_runs(const SourceSetup& setup) {
	const bool over = !sustained(setup.exciter) && setup.state->exciter.position == ExciterState::kOver;
	return setup.exciter_on && !setup.gain.is_zero() && !over;
}

/// Whether an exciter is taken in by its area into @p resonator, so scaled by 28·step: a strike into the modes, or
/// into no resonator. The modes take in a strike's area where a string takes its height, and the area grows with the
/// strike's length: brought back to the area of the 28-sample strike (timbre 0, where its height is 1), so a harder,
/// shorter strike is louder on the modes as it is on the string
[[gnu::always_inline]] inline bool by_area(const ExciterCoeffs& coeffs, Resonator resonator) {
	return coeffs.type == Exciter::STRIKE && resonator != Resonator::STRING;
}

/// Render a source's exciter, which runs this block (exciter_runs()), for a block of @p n samples into @p excitation
/// with its @p coeffs, and return the block.
///
/// It's rendered for the resonator @p coeffs were worked out for, @p target. Its gain is the source's, averaged over
/// the block, and scaled by 28·step if that resonator takes it in by its area (by_area()). It's soft-clipped and scaled
/// by its make-up for the resonator as it's rendered, and a written excitation is zeroed past @p n to the next multiple
/// of 8, as far as the loops read.
Excitation render_exciter_block(const SourceSetup& setup, const ExciterCoeffs& coeffs, Resonator target, int32_t n,
                                float* excitation) {
	constexpr float kQ31 = 1.f / 2147483648.f;
	float gain = (setup.gain.start + setup.gain.end) * (0.5f * kQ31);
	Excitation block{.samples = nullptr,
	                 .bandwidth = coeffs.bandwidth,
	                 .level = gain,
	                 .scales = {1.f, 1.f},
	                 .hit = !sustained(coeffs.type)};
	if (by_area(coeffs, target)) {
		gain *= 28.f * coeffs.step;
	}
	if (render_exciter(coeffs, gain, n, setup.state->exciter, excitation)) {
		pad_block(excitation, n);
		block.samples = excitation;
	}
	return block;
}

/// What @p setup's exciter, rendered with @p coeffs for @p rendered_for's resonator, is scaled by into @p target's.
/// It's two things:
/// - Its strike scaling there over the one it's rendered with, which is 28·step where a resonator takes it in by its
///   area (by_area()) and 1 otherwise.
/// - If it's periodic, its sustain make-up there (sustain_makeup()) over the one it's rendered with
///   (ExciterCoeffs::sustain). Kept with its settings till something it comes from moves
[[gnu::always_inline]] inline float cross_scale(const SourceSetup& setup, const ExciterCoeffs& coeffs,
                                                const SourceSetup& rendered_for, const SourceSetup& target) {
	if (!periodic(coeffs.type)) {
		const bool into_area = by_area(coeffs, target.resonator);
		if (into_area == by_area(coeffs, rendered_for.resonator)) {
			return 1.f;
		}
		const float area = 28.f * coeffs.step;
		return into_area ? area : reciprocal_lane(area);
	}
	KeptSettings& kept = setup.state->exciter.kept; // (exciter_settings() has just brought it up to date)
	const uint32_t key = mix_target(kept.key, target);
	if (!kept.cross_valid || kept.cross_key != key) {
		kept.cross = sustain_makeup(coeffs, exciter_target(target)) * reciprocal_lane(coeffs.sustain);
		kept.cross_key = key;
		kept.cross_valid = true;
	}
	return kept.cross;
}

/// An exciter that wrote this block, feeding a resonator, or Chain's resonator 1 feeding resonator 2
struct Feeder {
	const float* samples; ///< Its block
	float scale;          ///< What that's scaled by into this resonator (cross_scale())
	float bandwidth;      ///< Its bandwidth (exciter_coeffs()), for its make-up at the resonator's position
	bool home;            ///< It's the resonator's own source's exciter
};

/// What drives a resonator for a block: whatever feeds it, and the settings that come from that
struct ResonatorDrive {
	/// What's coming in, the first @p count of them. The first one's make-up at the resonator's position is folded into
	/// the resonator's own (the comb's scale, the modes' weights), and the second is scaled to its own over that
	std::array<Feeder, 2> feeders;
	size_t count;
	/// The gains of the exciters feeding it, summed, whether they wrote or not, or for Chain's resonator 2 those
	/// feeding resonator 1: what it hears through it (follow_input())
	float level;
	/// Where the resonator is struck (strike_position()), from the home exciter's shape whichever exciters feed it
	float position;
	/// How far sharp it's pulled at its stretch level (pitch_drop()): 0 for Chain's resonator 2
	float depth;
	bool hit; ///< A strike or a pluck is still going in
	/// A scratch block for the resonator to work in. It may be the one its only feeder's in, if nothing reads that
	/// after
	float* work;
	/// Where the resonator's own samples, before its level, go on to another, times kChainFeed, or null. Zeroed past
	/// the block to the next multiple of 8, as far as the loops read
	float* feed;

	/// Take in @p excitation, scaled by @p scale, if it wrote anything
	[[gnu::always_inline]] void take(const Excitation& excitation, bool home, float scale) {
		level += excitation.level;
		if (excitation.samples != nullptr) {
			hit = hit || excitation.hit;
			feeders[count++] = {
			    .samples = excitation.samples, .scale = scale, .bandwidth = excitation.bandwidth, .home = home};
		}
	}
};

/// What drives a source's resonator before anything's coming in
[[gnu::always_inline]] inline ResonatorDrive undriven(const SourceSetup& setup, float* work) {
	ResonatorDrive drive; // (its feeders are left as they are till there's one)
	drive.count = 0;
	drive.level = 0.f;
	drive.position = strike_position(setup.exciter_params.shape);
	drive.depth = pitch_drop(setup.resonator);
	drive.hit = false;
	drive.work = work;
	drive.feed = nullptr;
	return drive;
}

/// A resonator's input: a block, and what it's still to be scaled by
struct ResonatorInput {
	const float* samples;
	float scale;
};

/// A resonator's input from what's feeding it, as far as the loops read, the second scaled by @p second besides its own
/// scale. One feeder's block is used where it is, two are summed into the drive's work block, and with none that's
/// zeroed: a resonator's loop always takes a block in
[[gnu::always_inline]] inline ResonatorInput resonator_input(const ResonatorDrive& drive, int32_t n, float second) {
	const Feeder& first = drive.feeders[0];
	if (drive.count == 1) {
		return {.samples = first.samples, .scale = first.scale};
	}
	const int32_t rounded = (n + 7) & ~7;
	float* const to = drive.work;
	if (drive.count == 0) {
		std::fill_n(to, rounded, 0.f);
		return {.samples = to, .scale = 1.f};
	}
	// The first as it is, the second at its own scale over the first's, and the sum still to be scaled by the first's
	float over = drive.feeders[1].scale * second;
	if (!is_bits(first.scale, 1.f)) {
		over *= reciprocal_lane(first.scale);
	}
	const Argon<float> scale{over};
	const float* const a = first.samples;
	const float* const b = drive.feeders[1].samples;
	for (int32_t i = 0; i < rounded; i += 8) {
		const Argon<float> low = Argon<float>::Load(b + i) * scale;
		const Argon<float> high = Argon<float>::Load(b + i + 4) * scale;
		(Argon<float>::Load(a + i) + low).StoreTo(to + i);
		(Argon<float>::Load(a + i + 4) + high).StoreTo(to + i + 4);
	}
	return {.samples = to, .scale = first.scale};
}

/// What @p feeder is scaled by going into a string's comb at @p position: its make-up there over the scale the comb has
/// for its run, so it comes out of the comb at its own. That's 1 for the exciter the scale's for, whose own make-up is
/// held for the run
[[gnu::always_inline]] inline float comb_factor(const Feeder& feeder, float position, const CombState& comb) {
	if (feeder.home != comb.crossed) {
		return 1.f;
	}
	return comb_makeup(feeder.bandwidth, position) * reciprocal_lane(comb.scale);
}

/// A string's input for a block, from what's feeding it, and whether there's anything in it
struct StringInput {
	const float* samples; ///< Everything's scaled already
	bool sounds;
};

/// Work out a string's input, combed for where it's struck (string.h's comb_excitation()) while anything's coming in
/// and for the comb's delay after, so its copy goes in whole: a strike can be over long before it's due.
///
/// The comb's scale is held for its run, so the copy comes back out at the scale it went in at. It's for the first
/// exciter in as the run starts, the string's own if it's one of them, and the other goes in at comb_factor()
[[gnu::always_inline]] inline StringInput string_input(const ResonatorDrive& drive, int32_t n,
                                                       const StringCoeffs& coeffs, float* line, StringState& string) {
	CombState& comb = string.comb;
	const uint32_t delay = comb_delay(drive.position, coeffs);
	const bool coming_in = drive.count > 0;
	if (delay == 0 || (!coming_in && comb.left == 0)) {
		comb.primed = false;
		comb.left = 0;
		comb.since = static_cast<uint16_t>(std::min<uint32_t>(comb.since + static_cast<uint32_t>(n), kStringLength));
		ResonatorInput input = resonator_input(drive, n, 1.f);
		if (!is_bits(input.scale, 1.f)) {
			copy_from_ring(input.samples, 0, static_cast<uint32_t>((n + 7) & ~7), input.scale, drive.work);
			input.samples = drive.work;
		}
		return {.samples = input.samples, .sounds = coming_in};
	}
	float first = 1.f;
	float second = 1.f;
	if (coming_in) {
		if (!comb.primed) {
			comb.scale = comb_makeup(drive.feeders[0].bandwidth, drive.position);
			comb.crossed = !drive.feeders[0].home;
		}
		first = comb_factor(drive.feeders[0], drive.position, comb);
		if (drive.count > 1) {
			second = comb_factor(drive.feeders[1], drive.position, comb);
		}
	}
	// (Two are summed before the first's factor, so the second's is over it. Only one of them's ever not 1)
	const ResonatorInput input = resonator_input(drive, n, is_bits(first, 1.f) ? second : reciprocal_lane(first));
	comb_excitation(input.samples, input.scale * first, drive.work, n, delay, comb.scale, line, string);
	comb.left = static_cast<uint16_t>(coming_in ? delay : comb.left - std::min<uint32_t>(comb.left, n));
	comb.since = 0;
	return {.samples = drive.work, .sounds = true};
}

/// What the second exciter in is scaled by into the modes of @p family, besides its own scale: its make-up at their
/// position over the first's, which the modes' input weights have folded in (@p saved, as update_modal_coeffs() left
/// it)
[[gnu::always_inline]] inline float modal_cross_makeup(const ResonatorDrive& drive, Resonator family,
                                                       const CoefficientCache::Modal& saved) {
	if (drive.count < 2 || !is_positive_bits(drive.position)) {
		return 1.f;
	}
	const float bandwidth = drive.feeders[1].bandwidth;
	const std::array<Argon<float>, 2> ratios{Argon<float>::Load(&saved.ratios[0]),
	                                         Argon<float>::Load(&saved.ratios[4])};
	const float own = modal_internal::position_makeup(family, ratios, saved.structure, drive.position, bandwidth);
	const float first =
	    modal_internal::position_makeup(family, ratios, saved.structure, drive.position, drive.feeders[0].bandwidth);
	return own * reciprocal_lane(first);
}

/// A string whose loop is longer than this, in samples (below 68 Hz), is settled every block (settle()): a drift of its
/// pitch is more samples, and kSettleEvery's worth at once could pass more whole periods than a glide can
/// (kMaxGlideWholes), and step
constexpr float kLongestSettled = 650.f;

/// How stiff a string is for a block of @p n samples: its shape's @p asked (string_stiffness()), as fresh as what comes
/// in is (follow_input()), so none once that's gone on for a while.
///
/// Also updates the input track in place
///
/// A bow that repeats at the note's pitch has only exact harmonics, and a stiff string's overtones run sharp.
/// They will get lower and lower power until one overtone lines up with the wrong harmonic and whistles.
/// Fix this by having a sustained input drive the stiffness down to 0.
///
/// @param last How stiff it was last block, or null if this is its first, which starts where it's going. From there it
/// moves no faster than kStiffnessStep, and while it's still getting stiffer, what comes in gets no less fresh: so a
/// loosened string that's struck again gets all of it back.
/// @param elapsed Samples since it was last moved on, this block's included, or 0 to leave it as it was last block
[[gnu::always_inline]] inline float fresh_stiffness(InputTrack& input, float asked, const float* last, float level,
                                                    int32_t n, uint32_t elapsed) {
	// Hold freshness while a struck string is stiffening so it maxes out before starting to decay
	const bool rising =
	    last != nullptr && is_bits(input.fresh, InputTrack::kFreshest) && is_negative_bits(*last - asked);
	follow_input(input, level, rising, n);
	const float target = asked * min_lane(input.fresh, 1.f);
	if (last == nullptr) {
		return target;
	}
	if (elapsed == 0) {
		return *last;
	}
	const float most = kStiffnessStep * static_cast<float>(elapsed);
	return clamp_lane(target, *last - most, *last + most);
}

/// Render a string resonator's block, driven by @p drive, added into @p out.
///
/// The string is pulled sharp by how loud it is, and its taps glide from the last block's to this block's. What goes in
/// is combed for where it's struck along the string. The block's level says when the string has gone quiet. While its
/// energy is followed, that energy sets its stretch for the next block. Its output steps from the last block's output
/// level to this one's (common.h's OutputLevel).
///
/// @param drive What drives it, summed and combed by string_input(). Its feed, if any, is copied from the line once the
/// block's played.
[[gnu::noinline]] void render_string_source(int32_t* out, int32_t n, const SourceSetup& setup,
                                            const ResonatorDrive& drive) {
	SourceState& state = *setup.state;
	ResonatorState& resonator = state.resonator;
	StringState& string = resonator.string;
	const SourceParams& params = setup.resonator_params;
	// Pulled sharp by how loud it is (string_stretch())
	const float depth = drive.depth;
	const uint32_t increment =
	    stretched_increment(analog::ratio_increment(setup.increment, setup.ratio), depth, resonator);
	// Its taps kept off what the comb's kept, till it's written over it (state.h's kCombClearPeriod)
	const auto clear = static_cast<float>(kCombClearPeriod - 1 + string.comb.since);
	const float period = min_lane(period_of(increment), clear);
	CoefficientCache& cache = state.coefficients;
	const bool cached = cache.kind == CoefficientCache::Kind::STRING;
	// Whether its stiffness and stretch are moved on this block
	const uint32_t settled_by = settle(resonator, n, !cached || period > kLongestSettled);
	const bool settling = settled_by != 0;
	// Its shape stiffens it, sustained input loosens it
	const float stiffness =
	    fresh_stiffness(resonator.input, string_stiffness(params.shape),
	                    cached ? &cache.payload.string.stiffness : nullptr, drive.level, n, settled_by);
	// Gliding from the last block's taps to this one's, if they've changed (plan_glide())
	CoefficientCache::String before; // filled in only if they have
	const bool changed = update_string_coeffs(cache, period, params.colour, stiffness, before) && cached;
	CoefficientCache::String& now = cache.payload.string;
	const StringCoeffs& coeffs = now.coeffs;
	std::array<StringRun, kMaxGlideWholes + 1> runs;
	const uint32_t glides = changed ? plan_glide(before, coeffs, now.damping, now.tone, n, clear, runs) : 0;
	// What it plays through if it doesn't glide
	const StringCoeffs* held = &coeffs;
	StringCoeffs scaled;
	const float moved = changed ? coeffs.period_samples - before.coeffs.period_samples : 0.f;
	if (!is_zero_bits(moved) || !is_zero_bits(now.move.rate) || now.move.leapt > 0) {
		// Its period's moving, or has only just stopped, and neither its line nor its allpass is to gain energy by it
		if (changed && !same_bits(before.coeffs.allpass, coeffs.allpass)) {
			carry_allpass(string, before.coeffs.allpass, coeffs.allpass);
		}
		const float last = now.move.rate;
		now.move = string_move(moved, now.move, n);
		const float gain = string_moving_gain(now.move.rate, last);
		scaled = coeffs;
		scale_taps(scaled, gain);
		held = &scaled;
		for (uint32_t r = 0; r < glides; r++) {
			scale_taps(runs[r].from, gain);
			scale_taps(runs[r].to, gain);
		}
	}
	const StringInput excitation = string_input(drive, n, coeffs, setup.line, string);
	const bool input = excitation.sounds;
	// A line handed on from an old note: none of its samples within the taps' reach (state.h's StringState::clean),
	// as far as any glide's run's whole reaches
	uint32_t reach = coeffs.period + 3;
	for (uint32_t r = 0; r < glides; r++) {
		reach = std::max(reach, runs[r].to.period + 3);
	}
	clear_unwritten(setup.line, string, reach);
	const uint32_t start = string.write; // where this block's samples go in the line
	// Its energy is followed while something comes in or its stretch is at least kStretchFloor. With nothing
	// coming in, the loop's gain is at most 1 at every frequency, so its energy only falls. The stretch measured
	// from it can still wobble back over the floor by a fraction of a cent, from a change of pitch or from the
	// sample at the window's edge. That is left at pitch: once the stretch is under kStretchFloor, it stays 0 until
	// the string is struck again. Not following sets the stretch and the window to 0, so the string needs no more
	// state to stay settled.
	// Not followed once input is stale (nothing coming in)
	const bool following =
	    depth > 0.f && is_positive_bits(resonator.input.fresh) && (input || resonator.stretch >= kStretchFloor);
	const bool measuring = following && settling;
	if (measuring) {
		string_energy_before(string, setup.line, start, n, coeffs.period);
	}
	const OutputLevel level = ramp_level(resonator.output_level, setup.level, n);
	// One run of the block, its taps stepping from from's to to's. Its output level takes up the block's where the run
	// starts, on a multiple of 8
	const auto play = [&](int32_t offset, int32_t length, const StringCoeffs& to, const StringCoeffs& from) {
		const OutputLevel run_level{.start = level.start + (level.step * static_cast<float>(offset / 4)),
		                            .step = level.step};
		return to.period >= kMinWideStringPeriod
		           ? render_string_wide(out + offset, length, run_level, excitation.samples + offset, to, from,
		                                setup.line, string)
		           : render_string_narrow(out + offset, length, run_level, excitation.samples + offset, to, from,
		                                  setup.line, string);
	};
	float loudest = 0.f; // its peak says when it's quiet
	if (glides == 0) {
		// No glide: its taps at both ends, so they step by exactly 0
		loudest = play(0, n, *held, *held);
	}
	for (uint32_t r = 0; r < glides; r++) {
		const StringRun& run = runs[r];
		loudest = std::max(loudest, play(run.start, run.length, run.to, run.from));
	}
	if (drive.feed != nullptr) {
		// What it played, before its level, is what it wrote into its line
		copy_from_ring(setup.line, start, static_cast<uint32_t>(n), kChainFeed, drive.feed);
		pad_block(drive.feed, n);
	}
	resonator.output_level = setup.level;
	// Its samples, all clean, and everything else n further back
	string.clean = std::min<uint32_t>(string.clean + static_cast<uint32_t>(n), kStringLength);
	measure(resonator, loudest, input, n, coeffs.over_loop);
	if (measuring) {
		const float energy = string_energy_after(string, setup.line, start, n, coeffs.period,
		                                         coeffs.period_samples - static_cast<float>(coeffs.period), coeffs);
		string_stretch(resonator, energy, coeffs.over_loop, depth);
	}
	else {
		// Its stretch left as it is till it's next measured, or at its pitch if it isn't followed. Its window's summed
		// afresh then
		if (!following) {
			resonator.stretch = 0.f;
		}
		string.window = 0;
	}
}

/// Render a modal resonator's block, a bar, bell or drum, added into @p out.
///
/// A drum's modes are pulled sharp by how loud they ring. A bar's and a bell's never are (pitch_drop()), nor any that's
/// bowed for long (follow_input()). The modes' coefficients come from the source's cache. The block's level says when
/// the modes have gone quiet. Its output steps from the last block's output level to this one's (common.h's
/// OutputLevel).
///
/// @param drive What drives it. The first exciter's bandwidth sets the modes' input weights, and the second, if there
/// is one, is summed in once they're known (modal_cross_makeup()). Its feed, if any, is copied once the modes have
/// played.
[[gnu::noinline]] void render_modal_source(int32_t* out, int32_t n, const SourceSetup& setup,
                                           const ResonatorDrive& drive) {
	SourceState& state = *setup.state;
	ResonatorState& resonator = state.resonator;
	const SourceParams& params = setup.resonator_params;
	const bool excited = drive.count > 0;
	const float depth = drive.depth;
	follow_input(resonator.input, drive.level, false, n);
	const uint32_t at_rest = analog::ratio_increment(setup.increment, setup.ratio);
	const uint32_t increment = stretched_increment(at_rest, depth, resonator);
	const OutputLevel level = ramp_level(resonator.output_level, setup.level, n);
	// The bandwidth only counts away from the end
	const float bandwidth = excited && is_positive_bits(drive.position) ? drive.feeders[0].bandwidth : 0.f;
	CoefficientCache::Modal& coeffs = update_modal_coeffs(state, setup.resonator, increment, params.colour,
	                                                      params.shape, drive.position, bandwidth, excited);
	const ResonatorInput input = resonator_input(drive, n, modal_cross_makeup(drive, setup.resonator, coeffs));
	float* const samples = drive.work; // the modes' own, from here
	render_modal(n, input.samples, samples, input.scale, coeffs, resonator.modal);
	pad_block(samples, n);
	const float loudest = add_output(out, n, level, samples);
	if (drive.feed != nullptr) {
		copy_from_ring(samples, 0, static_cast<uint32_t>((n + 7) & ~7), kChainFeed, drive.feed);
	}
	if (depth > 0.f) {
		// However much more comes in, from more osc volume or a harder strike, it's stretched further. A bright hit's
		// high modes stretch it most and die soonest, so it falls fast at first, then settles slowly with the low ones
		// It's followed every block while a hit's still going in, so it's as sharp as the hit makes it straight away
		const bool settling = settle(resonator, n, drive.hit) != 0;
		if (!is_positive_bits(resonator.input.fresh)) {
			resonator.stretch = 0.f;
		}
		else if (settling) {
			resonator.stretch = stretch_at(modal_energy(coeffs, resonator, at_rest), modal_internal::kStretchEnergy,
			                               depth, resonator.input);
		}
	}
	resonator.output_level = setup.level;
	measure(resonator, loudest, excited, n);
}

/// Render a source's resonator for a block from @p drive, added into @p out, and return whether it ran.
///
/// A string with no delay line stays silent, and a resonator with nothing coming in that has died away is skipped:
/// either way it takes its output level as set, so it's heard from there when it next sounds. Anything else goes
/// through the source's resonator, or straight out with no resonator.
bool render_resonator(int32_t* out, int32_t n, const SourceSetup& setup, const ResonatorDrive& drive) {
	ResonatorState& resonator = setup.state->resonator;
	const bool coming_in = drive.count > 0;
	if ((setup.resonator == Resonator::STRING && setup.line == nullptr) || (!coming_in && resonator.quiet)) {
		resonator.output_level = setup.level;
		return false; // nothing coming in, nothing left ringing
	}
	if (!coming_in && setup.resonator == Resonator::OFF) {
		return false;
	}
	switch (setup.resonator) {
	case Resonator::OFF:
		write_excitation(out, n, drive.feeders[0].samples, drive.feeders[0].scale); // it takes in only one
		return true;
	case Resonator::STRING:
		render_string_source(out, n, setup, drive);
		return true;
	case Resonator::BAR:
	case Resonator::BELL:
	case Resonator::DRUM:
		render_modal_source(out, n, setup, drive);
		return true;
	}
	return false;
}

/// Render a source's block, its exciter into its own resonator (Routing::PAIRS), added into @p out.
///
/// A string with no delay line stays silent, its exciter left where it is. Otherwise the exciter runs first, into the
/// scratch's first block, then the resonator (render_resonator()).
void render_source(int32_t* out, int32_t n, const SourceSetup& setup, Scratch& scratch) {
	if (setup.resonator == Resonator::STRING && setup.line == nullptr) {
		setup.state->resonator.output_level = setup.level;
		return;
	}
	float* block = scratch.blocks[0].data();
	ResonatorDrive drive = undriven(setup, block);
	if (exciter_runs(setup)) {
		drive.take(render_exciter_block(setup, exciter_settings(setup, setup), setup.resonator, n, block), true, 1.f);
	}
	render_resonator(out, n, setup, drive);
}

/// Whether a source's resonator can sound what's fed to it: anything but a string with no delay line
[[gnu::always_inline]] inline bool sounds(const SourceSetup* setup) {
	return setup != nullptr && (setup->resonator != Resonator::STRING || setup->line != nullptr);
}

/// Render a part's block with its exciters feeding both resonators (Routing::PARALLEL, Routing::CHAIN), added into
/// @p out.
///
/// Each exciter is rendered once, into the scratch block of its number, for one of the resonators it feeds: a string if
/// there is one, as the modes can take in its scale for them with their weights, else its own. The other takes it at
/// its scale there (cross_scale()). It runs only while a resonator it feeds can sound it (sounds()), else, as in Pairs,
/// it waits. One that's silent or over is left out altogether, so once a strike's over the other exciter is all there
/// is to work out. An OFF resonator takes in only its own exciter and passes it out as it is, as in Pairs, so with both
/// OFF each exciter is heard once.
///
/// What comes into a resonator is followed as one level, its exciters' summed (follow_input()).
///
/// In Chain with both resonators on, resonator 2 takes in no exciter: its input is resonator 1's own samples, before
/// its level, times kChainFeed (ResonatorDrive::feed), whenever resonator 1 ran this block. It's struck nowhere along
/// it, and isn't pulled sharp. With one resonator OFF, only the other is heard, fed as in Parallel.
///
/// The exciters' blocks are only read, so the resonators work in the third. Chain's feed goes in the second, once
/// resonator 1 has taken in exciter 2, and resonator 2 works there.
void render_routed(const std::array<const SourceSetup*, 2>& sources, Routing routing, int32_t* out, int32_t n,
                   Scratch& scratch) {
	std::array<const SourceSetup*, 2> setups{};
	std::array<bool, 2> on{};
	for (size_t s = 0; s < 2; s++) {
		const SourceSetup* setup = sources[s];
		if (setup == nullptr || setup->state == nullptr || setup->increment == 0) {
			continue;
		}
		setups[s] = setup;
		on[s] = setup->resonator != Resonator::OFF;
	}
	const bool chain = routing == Routing::CHAIN;
	const bool chained = chain && on[0] && on[1];
	// Which resonators are heard: all there are, but in Chain with only one on, that one alone
	std::array<bool, 2> heard{setups[0] != nullptr, setups[1] != nullptr};
	if (chain && on[0] != on[1]) {
		heard[on[0] ? 1 : 0] = false;
	}
	// Which resonators take in their own exciter, and which the other's too (an OFF resonator takes only its own)
	const std::array<bool, 2> takes{heard[0], heard[1] && !chained};
	const std::array<bool, 2> crosses{takes[0] && on[0], takes[1] && on[1]};

	std::array<Excitation, 2> excitations;
	for (size_t s = 0; s < 2; s++) {
		excitations[s] = {.samples = nullptr, .bandwidth = 0.f, .level = 0.f, .scales = {1.f, 1.f}, .hit = false};
		if (setups[s] == nullptr || !exciter_runs(*setups[s])) {
			continue;
		}
		const size_t other = 1 - s;
		const SourceSetup* home = takes[s] && sounds(setups[s]) ? setups[s] : nullptr;
		const SourceSetup* cross = crosses[other] && sounds(setups[other]) ? setups[other] : nullptr;
		if (home == nullptr && cross == nullptr) {
			continue;
		}
		const bool for_cross =
		    home == nullptr
		    || (cross != nullptr && cross->resonator == Resonator::STRING && home->resonator != Resonator::STRING);
		const SourceSetup& target = for_cross ? *cross : *home;
		const ExciterCoeffs coeffs = exciter_settings(*setups[s], target);
		excitations[s] = render_exciter_block(*setups[s], coeffs, target.resonator, n, scratch.blocks[s].data());
		if (home != nullptr && cross != nullptr) {
			excitations[s].scales[for_cross ? s : other] =
			    cross_scale(*setups[s], coeffs, target, for_cross ? *home : *cross);
		}
	}
	float* const feed = scratch.blocks[1].data();
	bool fed = false;  // resonator 1 ran this block, so resonator 2 has its feed
	float level = 0.f; // and what fed resonator 1 (ResonatorDrive::level)
	for (size_t m = 0; m < 2; m++) {
		if (!heard[m]) {
			continue;
		}
		const SourceSetup& setup = *setups[m];
		ResonatorDrive drive = undriven(setup, scratch.blocks[2].data());
		if (chained && m == 1) {
			drive.work = feed;
			drive.position = 0.f;
			drive.depth = 0.f;
			drive.level = level;
			if (fed) {
				drive.feeders[0] = {.samples = feed, .scale = 1.f, .bandwidth = 0.f, .home = true};
				drive.count = 1;
			}
		}
		else {
			const size_t other = 1 - m;
			drive.take(excitations[m], true, excitations[m].scales[m]);
			if (crosses[m]) {
				drive.take(excitations[other], false, excitations[other].scales[m]);
			}
			if (chained) {
				drive.feed = feed;
				level = drive.level;
			}
		}
		if (render_resonator(out, n, setup, drive) && m == 0) {
			fed = true;
		}
	}
}

} // namespace physical_part_internal

#if defined(DELUGE_PHYSICAL_TEST_INSTRUMENTATION)
void testing::reset_coefficient_cache_stats() {
	physical_part_internal::cache_stats = {};
}

testing::CoefficientCacheStats testing::coefficient_cache_stats() {
	return physical_part_internal::cache_stats;
}
#endif
#undef PHYSICAL_COUNT

void render_part(const std::array<const SourceSetup*, 2>& sources, Routing routing, Buffer out, Output output,
                 Scratch& scratch) {
	using namespace physical_part_internal;
	const auto n = static_cast<int32_t>(out.size());
	int32_t* raw = raw_view(out).data();
	// Every resonator adds to what's there, so the same loops serve both outputs
	if (output != Output::ADD) {
		std::fill_n(raw, n, 0);
	}
	if (routing == Routing::PAIRS) {
		for (const SourceSetup* setup : sources) {
			if (setup == nullptr || setup->state == nullptr || setup->increment == 0) {
				continue;
			}
			render_source(raw, n, *setup, scratch);
		}
	}
	else {
		render_routed(sources, routing, raw, n, scratch);
	}
}

} // namespace deluge::dsp::fixed::physical
