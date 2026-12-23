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

/// (15/16)^(samples/32), without a per-block pow
[[gnu::always_inline]] inline float decay_for_samples(int32_t samples) {
	return kDecayByFourSamples[static_cast<size_t>(samples) / 4] * kDecayRemainder[samples % 4];
}

/// How far a string's held level falls across one of its periods: 1 − this for each period's worth of samples, about
/// 2.6 dB a period
constexpr float kHoldDropPerPeriod = 0.3f;

/// A resonator's level moved on by @p samples whose loudest sample was @p loudest, and whether it's now quiet. A
/// string's (@p period, its loop in samples, 0 for the modes) is held across its period too: a low string's ring is a
/// pulse going by once a period, so blocks between pulses are far quieter than it is, and the plain hold would have
/// fallen some 19 dB by the next at 41 Hz
[[gnu::always_inline]] inline void measure(ResonatorState& resonator, float loudest, bool excited, int32_t samples,
                                           float period = 0.f) {
	float hold = decay_for_samples(samples);
	if (period > 0.f) {
		const float per_period = 1.f - (kHoldDropPerPeriod * static_cast<float>(samples) * reciprocal_lane(period));
		hold = std::max(hold, per_period);
	}
	resonator.level = std::max(loudest, resonator.level * hold);
	if (excited) {
		resonator.struck = std::max(resonator.struck, resonator.level);
	}
	resonator.quiet = !excited && resonator.level < std::max(resonator.struck * kQuietBelowStruck, kQuietFloor);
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

/// A periodic exciter's level before its colour make-up: its dry output mostly under half saturate()'s ceiling
constexpr float kPitchedNoiseLevel = 0.3f;
/// A pulse train's level before its colour make-up: its pulses, about 1 at their tallest, under half saturate()'s
/// ceiling
constexpr float kPulseLevel = 0.45f;

/// The least any make-up's power is taken as, so it's never 1 / √0
constexpr float kLeastPower = 1e-9f;

/// What a periodic exciter's sustain make-up (sustain_makeup()) is scaled by, so it's about as loud as noise into the
/// same resonator: one for each, as their dry levels differ. A periodic exciter's is centred on noise. A pulse train's
/// is 3.1 dB under that, about the most that keeps an undamped string at 220 Hz under clipping at half-scale gain
constexpr float kPitchedNoiseSustainMakeup = 0.441f;
constexpr float kPulseSustainMakeup = 1.85f;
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

/// How many octaves @p setup's resonator falls by over one of its periods with no damping, in every lane: 16 to the
/// damping's menu value times that damped (decay_rate()). A string's fundamental decays at decay_rate(). A modal
/// family's mode at ratio 1 does at that times its bends' decay (modal_decays(): its slope factor is 1 there, and it
/// doesn't radiate), which is a drum's kDrumDecay. @p increment is the note's, as a float
[[gnu::always_inline]] inline Argon<float> undamped_fall(const SourceSetup& setup, Argon<float> increment) {
	const Argon<float> decay = modal_internal::relative_decay(setup.resonator, setup.resonator_params.shape);
	const Argon<float> per_sample = decay * (kLongestDecayRate * 0x1p32f);
	return per_sample * neon::reciprocal<1>(increment * Argon<float>{setup.ratio});
}

/// The most octaves a resonator is taken to fall by over a period: 0, near enough
constexpr float kMostFall = 64.f;

/// What a periodic exciter (@p coeffs) is scaled by into @p setup's resonator, so a held note builds up in it about as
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
/// An exciter's for its own resonator is in its coefficients (ExciterCoeffs::sustain): periodic_coeffs() works out the
/// same thing alongside the rest
[[gnu::always_inline]] inline float sustain_makeup(const ExciterCoeffs& coeffs, const SourceSetup& setup) {
	if (!periodic(coeffs.type) || setup.resonator == Resonator::OFF) {
		return 1.f;
	}
	const SustainSigns signs = sustain_signs(coeffs.type, Argon<float>{coeffs.flip});
	const Argon<float> increment = Argon<uint32_t>{setup.increment}.ConvertTo<float>();
	const Argon<float> damped = fast_exp2(menu_of(Argon<float>{setup.resonator_params.colour}) * 4.f);
	const Argon<float> g = fast_exp2((damped * undamped_fall(setup, increment)).Min(Argon<float>{kMostFall}) * -1.f);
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
/// How far over a click or a burst of thinned noise the soft clip's ceiling is put, where that's over the ceiling
/// other exciters have: at 2 it's under 0.3 dB down
constexpr float kDustHeadroom = 2.f;
/// What a burst of thinned noise is scaled by: its samples are ±1, so through the colour lowpass and its make-up its
/// RMS is kNoiseLevel times this, half the exciter's ceiling at 4. Thinned noise needs more than this to be as loud
/// as plain noise once under kBurstShare of its samples are let through: from there down its clicks get no taller,
/// and are let through as bursts that get longer instead
constexpr float kBurstBoost = 4.f;
/// The share of bursts let through, which at kBurstBoost are as loud as plain noise: 1 / (3·kBurstBoost²), plain
/// noise's power being a third of ±1's
constexpr float kBurstShare = 1.f / (3.f * kBurstBoost * kBurstBoost);
/// About the most a long burst's peaks come to through the colour lowpass, as a multiple of its RMS
constexpr float kBurstCrest = 2.5f;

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

/// A periodic exciter's settings (PITCHED_NOISE, PULSED), with its sustain make-up for its own resonator.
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
[[gnu::always_inline]] inline ExciterCoeffs periodic_coeffs(const SourceSetup& setup) {
	constexpr bool kPulsed = kType == Exciter::PULSED;
	const Argon<float> u = unipolar_timbre(setup.exciter_params.timbre);
	const Argon<float> colour = colour_of(setup.exciter_params);
	const Argon<float> increment = Argon<uint32_t>{setup.increment}.ConvertTo<float>();
	Argon<float> flip = u * 0.5f;
	const SustainSigns signs = sustain_signs(kType, flip);
	const Argon<float> steps = kPulsed ? Argon<float>{0.f} : pitched::steps_log2(u, increment);

	// (Whatever's ready last goes in last)
	const Argon<float> damping = menu_of(Argon<float>{setup.resonator_params.colour});
	Argon<float> first = fast_exp2(Argon<float>{kColourOctaves, kColourOctaves, 0.f, 0.f}
	                                   .MultiplyAdd(colour, Argon<float>{kColourOctaves, kColourOctaves, 0.f, 0.f})
	                                   .MultiplyAdd(damping, Argon<float>{0.f, 0.f, 4.f, 0.f})
	                                   .MultiplyAdd(steps, Argon<float>{0.f, -1.f, 0.f, 1.f}));

	const Argon<float> octaves = Argon<float>{0.f, kPoleOctaves, 0.f, 0.f}
	                                 .MultiplyAdd(increment, Argon<float>{kPoleOctaves * 0x1p-32f, 0.f, 0.f, 0.f})
	                                 .MultiplyAdd(undamped_fall(setup, increment), Argon<float>{0.f, 0.f, -1.f, 0.f});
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

	const Argon<uint32_t> resonates{0u - static_cast<uint32_t>(setup.resonator != Resonator::OFF)};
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
	// The ceiling lifted to clear a lone click's height through the lowpass, or a burst's. A short burst is a click as
	// tall as its samples add up to, about √ of how many there are: a long one's peaks are kBurstCrest times its RMS
	const Argon<float> click = level * (one - pole);
	const Argon<float> burst = (click * neon::reciprocal_sqrt<1>(share * (1.f / kBurstShare)))
	                               .Min(Argon<float>{kBurstCrest * kNoiseLevel * kBurstBoost});
	Argon<float> ceiling = (bursts.Select(burst, click) * (kDustHeadroom / kExciterCeiling)).Max(one);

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
	coeffs.ceiling = ceiling.GetLane<0>();
	coeffs.bursts = static_cast<bool>(bursting.GetLane<0>() & 1u);
	return coeffs;
}

/// An exciter's settings from its source's params, note and resonator. Timbre is how hard (strike, pluck), how dense
/// below 0 and how long held above it (noise), how many steps (periodic), or how many signs are flipped (pulses);
/// colour how bright, as a lowpass at 1 to 64 times the note's frequency
ExciterCoeffs exciter_coeffs(const SourceSetup& setup) {
	switch (setup.exciter) {
	case Exciter::STRIKE:
		return strike_coeffs(setup);
	case Exciter::PLUCK:
		return pluck_coeffs(setup);
	case Exciter::PITCHED_NOISE:
		return periodic_coeffs<Exciter::PITCHED_NOISE>(setup);
	case Exciter::PULSED:
		return periodic_coeffs<Exciter::PULSED>(setup);
	default:
		return noise_coeffs(setup);
	}
}

/// A source's string coefficients (string_coeffs()), recomputed only when their inputs change.
///
/// The cache key is the period after legal_string_period(), the damping clamped to 1e-12 to 1, and the tone and
/// stiffness as passed. Those two need no clamp: the one caller keeps the tone within 0 to kUndampedStringTone, and the
/// stiffness within 0 to kStiffestString.
/// string_coeffs() runs again whenever any of these differs from the last call. If the source's cache last held modal
/// coefficients, it's reset first, so the first call always recomputes. The entry kept is also where a glide starts
/// from (plan_glide()).
[[gnu::noinline]] StringCoeffs cached_string_coeffs(SourceState& source, float period, float damping, float tone,
                                                    float stiffness) {
	CoefficientCache& cache = source.coefficients;
	const float effective_period = legal_string_period(period);
	const float effective_damping = clamp_lane(damping, 1e-12f, 1.f);
	if (cache.kind != CoefficientCache::Kind::STRING) {
		cache.payload.string = {};
		cache.kind = CoefficientCache::Kind::STRING;
	}
	CoefficientCache::String& saved = cache.payload.string;
	// The keys compare by their bits, by same_bits(). The period is at least kMinStringPeriod and the damping 1e-12;
	// the tone, a product of a constant and a difference, comes out +0, never −0, and so does a stiffness of 0
	if (!same_bits(saved.period_input, effective_period) || !same_bits(saved.damping, effective_damping)
	    || !same_bits(saved.tone, tone) || !same_bits(saved.stiffness, stiffness)) {
		saved.coeffs = string_coeffs(effective_period, effective_damping, tone, stiffness);
		saved.period_input = effective_period;
		saved.damping = effective_damping;
		saved.tone = tone;
		saved.stiffness = stiffness;
		PHYSICAL_COUNT(string_recomputes);
	}
	else {
		PHYSICAL_COUNT(string_hits);
	}
	return saved.coeffs;
}

/// A source's modal coefficients (modal_coeffs()), recomputing only the parts whose inputs change.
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
/// If the source's cache last held string coefficients, it's reset first. While not excited, the b returned is 0, and
/// @p position and @p bandwidth aren't read.
[[gnu::noinline]] ModalCoeffs cached_modal_coeffs(SourceState& source, Resonator family, uint32_t increment,
                                                  float damping, float structure, float position, float bandwidth,
                                                  bool excited) {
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

	ModalCoeffs result{};
	for (size_t h = 0; h < 2; h++) {
		result.a1[h] = Argon<float>::Load(&saved.a1[4 * h]);
		result.minus_a2[h] = Argon<float>::Load(&saved.minus_a2[4 * h]);
		if (excited) {
			result.b[h] = Argon<float>::Load(&saved.b[4 * h]);
		}
	}
	return result;
}

/// The exciter's block, from @p excitation, added into @p out as it is (no resonator)
[[gnu::noinline]] void write_excitation(int32_t* out, int32_t n, const float* excitation) {
	for (int32_t i = 0; i < n; i += 4) {
		const Argon<int32_t> sample = Argon<float>::Load(excitation + i).ConvertTo<int32_t, 31>();
		Argon<int32_t>::Load(out + i).AddSaturate(sample).StoreTo(out + i);
	}
}

/// Prepare the string's comb history and cancellation for this block, then return whether the input was combed.
/// @p excitation holds the exciter's block if @p excited, and zeros if not (render_resonator()).
[[gnu::always_inline]] inline bool prepare_string_comb(float* excitation, int32_t n, const StringCoeffs& coeffs,
                                                       float bandwidth, float position, bool excited, float* line,
                                                       StringState& string) {
	const uint32_t delay = comb_delay(position, coeffs);
	const bool feeding = excited || (string.comb.primed && string.cancel_left > 0.f);
	const bool combed = delay != 0 && (feeding || string.comb.left > 0);
	if (combed) {
		const int32_t rounded = (n + 7) & ~7; // as far as render_string_wide() reads
		const float dc = cancel_dc(excitation, n, coeffs, string, excited);
		const Argon<float> dc_vector{dc};
		for (int32_t i = 0; i < rounded; i += 4) {
			(Argon<float>::Load(excitation + i) + dc_vector).StoreTo(excitation + i);
		}
		if (!string.comb.primed) {
			// Held for the run, so the copy comes back out at the scale it went in at
			string.comb.scale = comb_makeup(bandwidth, position);
		}
		comb_excitation(excitation, n, delay, string.comb.scale, line, string);
		string.comb.left = feeding ? delay : string.comb.left - std::min<uint32_t>(string.comb.left, n);
	}
	else {
		string.comb.primed = false;
		string.comb.left = 0;
	}
	string.comb.since = combed ? 0 : std::min<uint32_t>(string.comb.since + static_cast<uint32_t>(n), kStringLength);
	return combed;
}

/// How far sharp @p family starts when struck or plucked by @p exciter (modal.h's kPitchDrop): none for a sustained
/// one, which drives it evenly
[[gnu::always_inline]] inline float pitch_drop(Resonator family, Exciter exciter) {
	const auto index = std::clamp<int32_t>(static_cast<int32_t>(family) - static_cast<int32_t>(Resonator::BAR), 0, 2);
	return sustained(exciter) ? 0.f : modal_internal::kPitchDrop[index];
}

/// A resonator's @p increment, pulled sharp by its stretch: a modal head's from modal_stretch(), a string's from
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

/// A bowed resonator's twang energy after a block of @p n samples (ResonatorState::twang_energy), from its @p energy:
/// all of it if a strike or pluck feeding it came in this block (@p struck), else what it had, fallen by as much as
/// the energy fell since the last block measured it (ResonatorState::measured_energy) but at least as fast as @p rate.
///
/// @p rate is the resonator's slowest natural decay, as decay_rate() gives it: its amplitude falls 2^(−rate) a
/// sample, so its energy 2^(−2·rate). Between strikes the twang only falls, so the bow's energy adds no bend, nor can
/// a stretch fed back through the energy it measures lift it again. While the strike's energy outweighs the bow's, the
/// twang falls with it, its bright parts dying first as they do without a bow; once the bow holds the energy up, it
/// falls at the slowest natural rate. Never above the energy, as it starts at it and falls at least as fast
[[gnu::always_inline]] inline float bowed_twang(ResonatorState& resonator, float energy, bool struck, float rate,
                                                int32_t n) {
	const float fall = exp2_lane(-2.f * rate * static_cast<float>(n));
	// The energy's own fall, where there's a last energy to fall from: above 0 as is_positive_bits() decides
	const float last = resonator.measured_energy;
	const float measured_fall = is_positive_bits(last) ? energy * reciprocal_lane(last) : fall;
	const float twang = struck ? energy : resonator.twang_energy * min_lane(fall, measured_fall);
	resonator.twang_energy = twang;
	resonator.measured_energy = energy;
	return twang;
}

/// A modal resonator's head's energy after its block, which sets its stretch (modal_stretch()).
///
/// @param coeffs What this block was rendered with, at its stretched pitch.
/// @param at_rest The fundamental's increment, unstretched.
///
/// Each mode's energy is y1² − a1·y1·y2 + a2·y2², which is its amplitude² times sin² ω. So it holds steady through the
/// mode's cycle, and it's weighted by the mode's frequency², as the stretch a mode makes is. The modes' sum is divided
/// by the fundamental's ω² as it was tuned: @p at_rest times 1 + the stretch. That leaves each mode's amplitude² times
/// its ratio², so the same strike stretches it as far whatever the note.
[[gnu::always_inline]] inline float modal_energy(const ModalCoeffs& coeffs, const ResonatorState& resonator,
                                                 uint32_t at_rest) {
	Argon<float> sum{0.f};
	for (size_t h = 0; h < 2; h++) {
		const Argon<float> y1 = Argon<float>::Load(&resonator.modal.modes[4 * h]);
		const Argon<float> y2 = Argon<float>::Load(&resonator.modal.previous[4 * h]);
		Argon<float> q = y1 * y1;
		q = q.MultiplySubtract(coeffs.a1[h] * y1, y2);
		q = q.MultiplySubtract(coeffs.minus_a2[h] * y2, y2); // + a2·y2², minus_a2 being −a2
		sum = sum + q;
	}
	ArgonHalf<float> pairs = sum.GetLow().PairwiseAdd(sum.GetHigh());
	pairs = pairs.PairwiseAdd(pairs);
	// The fundamental's ω as it was tuned (sin ω near enough ω, for any fundamental that rings)
	const float omega = static_cast<float>(at_rest) * (6.28318531f / 4294967296.f) * (1.f + resonator.stretch);
	return pairs.GetLane<0>() * reciprocal_lane(omega * omega);
}

/// Set a modal resonator's stretch for its next block, from its head's @p energy after this block (modal_energy()).
///
/// @param depth How far sharp it is at kStretchEnergy.
/// @param bowed Whether a bow feeds it: then its twang energy (bowed_twang()) stretches it in place of @p energy. After
/// a strike, each block of @p n samples, the twang falls by the faster of the resonator's natural decay (its slowest
/// mode's: the least of @p saved's decay factors, at its damping) and its measured energy's fall.
/// @param struck Whether a strike or pluck feeding it came in this block.
/// @param saved The modes' cache, as cached_modal_coeffs() left it for this block.
///
/// The stretch is depth · 2E / (E + kStretchEnergy). However much more comes in, from more osc volume or a harder
/// strike, it's stretched further. At kStretchEnergy the stretch is @p depth, and it never goes past twice @p depth.
///
/// A bright hit's high modes stretch it most and die soonest. So the stretch falls fast at first, then settles slowly
/// with the low modes.
[[gnu::always_inline]] inline void modal_stretch(ResonatorState& resonator, float energy, float depth, bool bowed,
                                                 bool struck, const CoefficientCache::Modal& saved, int32_t n) {
	if (!bowed) {
		// depth · 2E / (E + kStretchEnergy): depth at kStretchEnergy, twice it at most
		resonator.stretch = 2.f * depth * energy * reciprocal_lane(energy + modal_internal::kStretchEnergy);
		// Where a bow coming in takes the twang on from
		resonator.twang_energy = energy;
		resonator.measured_energy = energy;
		return;
	}
	const Argon<float> factors = Argon<float>::Load(&saved.factors[0]).Min(Argon<float>::Load(&saved.factors[4]));
	ArgonHalf<float> least = factors.GetLow().PairwiseMin(factors.GetHigh());
	least = least.PairwiseMin(least);
	const float twang = bowed_twang(resonator, energy, struck, decay_rate(saved.damping) * least.GetLane<0>(), n);
	resonator.stretch = 2.f * depth * twang * reciprocal_lane(twang + modal_internal::kStretchEnergy);
}

/// How far sharp a string starts when struck or plucked by @p exciter (string.h's kStringPitchDrop): none for a
/// sustained one, which drives it evenly
[[gnu::always_inline]] inline float string_pitch_drop(Exciter exciter) {
	return sustained(exciter) ? 0.f : kStringPitchDrop;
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
/// Called only for the blocks in which the string's energy is followed (render_string_source()'s following).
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
/// afresh instead. Called only for the blocks in which the string's energy is followed (render_string_source()'s
/// following), so the first block it's followed again sums it afresh.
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
/// @param period The loop's length in samples. @p energy over it is the mean square E.
/// @param depth How far sharp it is at kStringStretchLevel.
/// @param bowed Whether a bow feeds it: then its twang energy (bowed_twang()) stretches it in place of the mean square.
/// After a strike, each block of @p n samples, the twang falls by the faster of the string's natural decay (its
/// fundamental's, decay_rate() of its @p damping) and its measured mean square's fall.
/// @param struck Whether a strike or pluck feeding it came in this block.
///
/// The stretch is depth · 2E / (E + kStringStretchLevel²). A louder string is pulled tighter, so it's sharper, as a
/// real string is. At kStringStretchLevel the stretch is @p depth, and it never goes past twice @p depth.
///
/// Why the energy the loop holds, not the peak or the squares over a period or a block:
/// - A stiff string's overtones go round faster than its fundamental. So the shape of its period keeps changing, and
///   with it the peak and the squares over any stretch of samples. The loop's energy doesn't. A stretch set from those
///   wandered by cents from one period to the next.
/// - A low string's ring is a pulse once a period, which a block catches or misses.
///
/// Limit: this goes by the string's displacement, not its slope, which is what a real string's stretch goes by. So a
/// bright pluck goes no sharper than a dull one as loud.
[[gnu::always_inline]] inline void string_stretch(ResonatorState& resonator, float energy, float period, float depth,
                                                  bool bowed, bool struck, float damping, int32_t n) {
	const float mean_square = energy * reciprocal_lane(period);
	constexpr float kEnergy = kStringStretchLevel * kStringStretchLevel;
	if (!bowed) {
		resonator.stretch = 2.f * depth * mean_square * reciprocal_lane(mean_square + kEnergy);
		// Where a bow coming in takes the twang on from
		resonator.twang_energy = mean_square;
		resonator.measured_energy = mean_square;
		return;
	}
	const float twang = bowed_twang(resonator, mean_square, struck, decay_rate(damping), n);
	resonator.stretch = 2.f * depth * twang * reciprocal_lane(twang + kEnergy);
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
	return string_coeffs_on(period, whole, damping, tone, period + extra, to.allpass);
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
/// Returns 0, to play the whole block on @p to, when:
/// - nothing has changed;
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
	if (p0 == p1 && before.coeffs.taps == to.taps) {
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

/// An exciter's block, as its resonator takes it
struct Excitation {
	/// The part's scratch block. A resonator is passed zeros in it when nothing feeding it wrote (render_resonator())
	float* samples;
	bool written; ///< Whether the exciter wrote into it this block
	/// How many of the note's harmonics the exciter reaches (exciter_coeffs()). An exciter's own block has it whenever
	/// the exciter ran this block, written or not, and 0 when it didn't. A resonator's input (ResonatorDrive::input)
	/// has its home exciter's, from its settings even while it's silent, whenever anything feeding it wrote. Chain's
	/// resonator 2, fed by resonator 1, has 0
	float bandwidth;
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
/// Its gain is the source's, averaged over the block, and scaled by 28·step if its own resonator takes it in by its
/// area (by_area()). It's soft-clipped and scaled by its make-up for its own resonator as it's rendered, and
/// a written excitation is zeroed past @p n to the next multiple of 8, as far as the loops read.
Excitation render_exciter_block(const SourceSetup& setup, const ExciterCoeffs& coeffs, int32_t n, float* excitation) {
	Excitation block{.samples = excitation, .written = false, .bandwidth = coeffs.bandwidth};
	constexpr float kQ31 = 1.f / 2147483648.f;
	float gain = (setup.gain.start + setup.gain.end) * (0.5f * kQ31);
	if (by_area(coeffs, setup.resonator)) {
		gain *= 28.f * coeffs.step;
	}
	block.written = render_exciter(coeffs, gain, n, setup.state->exciter, excitation);
	if (block.written) {
		pad_block(excitation, n);
	}
	return block;
}

/// What an exciter rendered for its own resonator, @p home, is scaled by into @p target: strike(e, t) / strike(e, e),
/// strike being 28·step where a resonator takes it in by its area (by_area()) and 1 otherwise
[[gnu::always_inline]] inline float cross_strike(const ExciterCoeffs& coeffs, Resonator home, Resonator target) {
	const bool into_area = by_area(coeffs, target);
	if (into_area == by_area(coeffs, home)) {
		return 1.f;
	}
	const float area = 28.f * coeffs.step;
	return into_area ? area : reciprocal_lane(area);
}

/// What an exciter (@p coeffs), rendered at its sustain make-up for its own resonator (ExciterCoeffs::sustain), is
/// scaled by into @p target's resonator: its make-up there over its own. 1 for an exciter that isn't periodic
[[gnu::always_inline]] inline float cross_sustain(const ExciterCoeffs& coeffs, const SourceSetup& target) {
	if (!periodic(coeffs.type)) {
		return 1.f;
	}
	return sustain_makeup(coeffs, target) * reciprocal_lane(coeffs.sustain);
}

/// An exciter feeding a resonator other than its own (Routing::PARALLEL)
struct CrossFeed {
	const float* samples; ///< Its block, or null if it wrote nothing this block
	/// Its strike scaling into the resonator over its own resonator's (cross_strike()), times its sustain make-up for
	/// the resonator over its own's (cross_sustain())
	float strike;
	float bandwidth; ///< Its bandwidth (exciter_coeffs()), for its make-up at the resonator's position
};

/// What drives a resonator for a block: whatever exciters feed it, and the settings that come from them
struct ResonatorDrive {
	/// The resonator's input. Its samples are the block the resonator reads, and may write into; it's written if any
	/// exciter feeding it wrote this block; its bandwidth is the home exciter's (exciter m for resonator m), whose
	/// make-up at the resonator's position is folded into the resonator's own (the comb's scale, the modes' weights).
	/// Chain's resonator 2 reads resonator 1's feed instead (feed), written whenever resonator 1 ran this block, with
	/// bandwidth 0
	Excitation input;
	/// The home exciter's block if it wrote this block, else null. The input's samples, or a block it's summed from.
	/// Chain's resonator 2's is the feed, if resonator 1 ran this block
	const float* home;
	CrossFeed cross; ///< The other exciter, if it feeds the resonator: its samples null if not
	/// Where the resonator is struck (strike_position()), from the home exciter's shape whichever exciters feed it
	float position;
	/// How far sharp it's pulled at its stretch level: the deepest any exciter feeding it pulls it (drop_into()), 0
	/// if only sustained exciters feed it, or nothing (Chain's resonator 2)
	float depth;
	/// A sustained exciter, a bow, feeds it: its twang energy stretches it (ResonatorState::twang_energy), not its
	/// energy
	bool bowed;
	bool struck; ///< A strike or pluck feeding it wrote this block
	/// A sustained exciter feeding it wrote this block. Chain's resonator 2 takes this and struck from resonator 1's,
	/// which it hears them through
	bool bowing;

	/// Where the resonator's own samples, before its level, go on to another, times kChainFeed, or null. Zeroed past
	/// the block to the next multiple of 8, as far as the loops read
	float* feed;
};

/// How far sharp @p exciter pulls @p family at its stretch level (string_pitch_drop(), pitch_drop()): none for a
/// sustained one
[[gnu::always_inline]] inline float drop_into(Resonator family, Exciter exciter) {
	return family == Resonator::STRING ? string_pitch_drop(exciter) : pitch_drop(family, exciter);
}

/// An exciter feeding a resonator, and whether it wrote this block
struct Feeder {
	const SourceSetup* setup; ///< Null if it doesn't feed it
	bool wrote;
};

/// Set @p drive's depth, bowed, struck and bowing from the exciters feeding its resonator, @p family: @p home and @p
/// other. An exciter feeds it while it's part of the note (SourceSetup::exciter_on), its strike or pluck over or not
/// and its gain 0 or not, so a twang's depth holds for the note. The depth is the deepest either pulls it
/// (drop_into()), by NEON's max, which keeps a lone exciter's bit for bit; bowed if either is sustained; struck if a
/// strike or pluck wrote, and bowing if a sustained one did
[[gnu::always_inline]] inline void set_feeders(ResonatorDrive& drive, Resonator family, Feeder home, Feeder other) {
	Argon<float> depth{0.f};
	bool bowed = false;
	bool struck = false;
	bool bowing = false;
	for (const Feeder& feeder : {home, other}) {
		if (feeder.setup == nullptr || !feeder.setup->exciter_on) {
			continue;
		}
		const bool sustain = sustained(feeder.setup->exciter);
		depth = depth.Max(Argon<float>{drop_into(family, feeder.setup->exciter)});
		bowed = bowed || sustain;
		struck = struck || (!sustain && feeder.wrote);
		bowing = bowing || (sustain && feeder.wrote);
	}
	drive.depth = depth.GetLane<0>();
	drive.bowed = bowed;
	drive.struck = struck;
	drive.bowing = bowing;
}

/// A source's resonator driven by its own exciter alone, @p excitation (Routing::PAIRS)
[[gnu::always_inline]] inline ResonatorDrive home_drive(const SourceSetup& setup, const Excitation& excitation) {
	ResonatorDrive drive{.input = excitation,
	                     .home = excitation.written ? excitation.samples : nullptr,
	                     .cross = {.samples = nullptr, .strike = 1.f, .bandwidth = 0.f},
	                     .position = strike_position(setup.exciter_params.shape),
	                     .depth = 0.f,
	                     .bowed = false,
	                     .struck = false,
	                     .bowing = false,
	                     .feed = nullptr};
	set_feeders(drive, setup.resonator, {.setup = &setup, .wrote = excitation.written},
	            {.setup = nullptr, .wrote = false});
	return drive;
}

/// Sum a resonator's input (ResonatorDrive::input) from the exciters feeding it, as far as the loops read: the home
/// exciter's block, and the other's times @p cross_scale(), which is called only if the other wrote. Nothing to do
/// when the home exciter's block is the input as it stands
template <class CrossScale>
[[gnu::always_inline]] inline void sum_feeders(const ResonatorDrive& drive, int32_t n, CrossScale&& cross_scale) {
	float* input = drive.input.samples;
	const int32_t rounded = (n + 7) & ~7;
	if (drive.cross.samples == nullptr) {
		if (drive.home != nullptr && drive.home != input) {
			std::copy_n(drive.home, rounded, input);
		}
		return;
	}
	const Argon<float> scale{cross_scale()};
	if (drive.home != nullptr) {
		for (int32_t i = 0; i < rounded; i += 4) {
			const Argon<float> sum =
			    Argon<float>::Load(drive.home + i) + (Argon<float>::Load(drive.cross.samples + i) * scale);
			sum.StoreTo(input + i);
		}
	}
	else {
		for (int32_t i = 0; i < rounded; i += 4) {
			(Argon<float>::Load(drive.cross.samples + i) * scale).StoreTo(input + i);
		}
	}
}

/// What the other exciter (ResonatorDrive::cross) is scaled by into a string: its strike scaling, and its comb make-up
/// at the string's position over the scale the comb takes this block, so it comes out of the comb at its own. That's
/// the comb's scale held for its run, or the home exciter's make-up it's about to be set to. 1 with no comb
[[gnu::always_inline]] inline float string_cross_scale(const ResonatorDrive& drive, const StringCoeffs& coeffs,
                                                       const StringState& string) {
	if (comb_delay(drive.position, coeffs) == 0) {
		return drive.cross.strike;
	}
	const float comb = string.comb.primed ? string.comb.scale : comb_makeup(drive.input.bandwidth, drive.position);
	return drive.cross.strike * comb_makeup(drive.cross.bandwidth, drive.position) * reciprocal_lane(comb);
}

/// What the other exciter (ResonatorDrive::cross) is scaled by into the modes of @p family: its strike scaling, and its
/// make-up at their position over the home exciter's, which the modes' input weights have folded in (@p saved, as
/// cached_modal_coeffs() left it)
[[gnu::always_inline]] inline float modal_cross_scale(const ResonatorDrive& drive, Resonator family,
                                                      const CoefficientCache::Modal& saved) {
	if (!is_positive_bits(drive.position)) {
		return drive.cross.strike;
	}
	const std::array<Argon<float>, 2> ratios{Argon<float>::Load(&saved.ratios[0]),
	                                         Argon<float>::Load(&saved.ratios[4])};
	const float own =
	    modal_internal::position_makeup(family, ratios, saved.structure, drive.position, drive.cross.bandwidth);
	const float home =
	    modal_internal::position_makeup(family, ratios, saved.structure, drive.position, drive.input.bandwidth);
	return drive.cross.strike * own * reciprocal_lane(home);
}

/// How stiff a string is for a block of @p n samples: its shape's @p asked (string_stiffness()), but none once a bow
/// has loosened it.
///
/// A bow that repeats at the note's pitch has only exact harmonics, and a stiff string's overtones run sharp of them.
/// They will get lower and lower power until one overtone lines up with the wrong harmonic and whistles
/// Fix this by having a sustained exciter drive the shape down to 0
///
/// @param last How stiff it was last block, or null if this is its first, which starts where it's going. From there it
/// moves no faster than kStiffnessStep, and loosens at kLooseningStep. A strike on a loosened string is given the time
/// it takes to stiffen before a bow loosens it again.
[[gnu::always_inline]] inline float bowed_stiffness(StringState& string, float asked, const float* last,
                                                    const ResonatorDrive& drive, int32_t n) {
	if (drive.struck) {
		string.loosened = false;
		string.stiffening = last != nullptr ? std::abs(asked - *last) * (1.f / kStiffnessStep) : 0.f;
	}
	else if (drive.bowing && !is_positive_bits(string.stiffening)) {
		string.loosened = true;
	}
	string.stiffening = Argon<float>{string.stiffening - static_cast<float>(n)}.Max(Argon<float>{0.f}).GetLane<0>();
	const float target = string.loosened ? 0.f : asked;
	if (last == nullptr) {
		return target;
	}
	const float most = (string.loosened ? asked * kLooseningStep : kStiffnessStep) * static_cast<float>(n);
	return clamp_lane(target, *last - most, *last + most);
}

/// Render a string resonator's block, driven by @p drive, added into @p out.
///
/// The string is pulled sharp by how loud it is, and its taps glide from the last block's to this block's. What goes in
/// is combed for where it's struck along the string. The block's level says when the string has gone quiet. While its
/// energy is followed, that energy sets its stretch for the next block. Its output steps from the last block's output
/// level to this one's (common.h's OutputLevel).
///
/// @param drive What drives it. Its input's bandwidth sets the comb's make-up. The other exciter, if it feeds it, is
/// summed in once the comb's known (string_cross_scale()). The comb writes into the input's samples. Its feed, if
/// any, is copied from the line once the block's played.
[[gnu::noinline]] void render_string_source(int32_t* out, int32_t n, const SourceSetup& setup,
                                            const ResonatorDrive& drive) {
	SourceState& state = *setup.state;
	ResonatorState& resonator = state.resonator;
	StringState& string = resonator.string;
	const SourceParams& params = setup.resonator_params;
	const Excitation& excitation = drive.input;
	// Pulled sharp by how loud it is (string_stretch())
	const float depth = drive.depth;
	const uint32_t increment =
	    stretched_increment(analog::ratio_increment(setup.increment, setup.ratio), depth, resonator);
	// Its taps kept off what the comb's kept, till it's written over it (state.h's kCombClearPeriod)
	const auto clear = static_cast<float>(kCombClearPeriod - 1 + string.comb.since);
	const float period = min_lane(period_of(increment), clear);
	// Gliding from the last block's taps to this one's, if they've changed (plan_glide())
	const bool cached = state.coefficients.kind == CoefficientCache::Kind::STRING;
	CoefficientCache::String before{};
	if (cached) {
		before = state.coefficients.payload.string;
	}
	// Darker as it's damped: its tone falls from kUndampedStringTone to 0 in a straight line across the damping's
	// menu (a square law, undone by menu_of())
	const float tone = kUndampedStringTone * (1.f - menu_of(params.colour));
	// Its shape stiffens it, and a bow loosens it
	const float stiffness =
	    bowed_stiffness(string, string_stiffness(params.shape), cached ? &before.stiffness : nullptr, drive, n);
	const StringCoeffs coeffs = cached_string_coeffs(state, period, params.colour, tone, stiffness);
	std::array<StringRun, kMaxGlideWholes + 1> runs;
	const CoefficientCache::String& now = state.coefficients.payload.string;
	const uint32_t glides = cached ? plan_glide(before, coeffs, now.damping, now.tone, n, clear, runs) : 0;
	// What it plays through if it doesn't glide
	StringCoeffs held = coeffs;
	if (cached
	    && (!same_bits(before.coeffs.period_samples, coeffs.period_samples) || !is_zero_bits(before.move.rate)
	        || before.move.leapt > 0)) {
		// Its period's moving, or has only just stopped, and neither its line nor its allpass is to gain energy by it
		carry_allpass(string, before.coeffs.allpass, coeffs.allpass);
		const StringMove move = string_move(coeffs.period_samples - before.coeffs.period_samples, before.move, n);
		state.coefficients.payload.string.move = move;
		const float gain = string_moving_gain(move.rate, before.move.rate);
		scale_taps(held, gain);
		for (uint32_t r = 0; r < glides; r++) {
			scale_taps(runs[r].from, gain);
			scale_taps(runs[r].to, gain);
		}
	}
	// Struck or plucked along its length: what goes in combed, the excitation and the DC its area's taken back out
	// with (string.h's cancel_dc()) both, so the comb takes the same harmonics out of each. That goes on while
	// either's still coming in, and for the comb's delay after, so its copy goes in whole: a strike can be over
	// long before it's due
	const float position = drive.position;
	sum_feeders(drive, n, [&] { return string_cross_scale(drive, coeffs, string); });
	const bool combed = prepare_string_comb(excitation.samples, n, coeffs, excitation.bandwidth, position,
	                                        excitation.written, setup.line, string);
	const bool input = excitation.written || combed;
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
	const bool following = depth > 0.f && (input || resonator.stretch >= kStretchFloor);
	if (following) {
		string_energy_before(string, setup.line, start, n, coeffs.period);
	}
	// Its peak says when it's quiet
	float loudest = 0.f;
	const OutputLevel level = ramp_level(resonator.output_level, setup.level, n);
	// One run of the block, its taps stepping from from's to to's. Its output level takes up the block's where the run
	// starts, on a multiple of 8
	const auto play = [&](int32_t offset, int32_t length, const StringCoeffs& to, const StringCoeffs& from) {
		const OutputLevel run_level{.start = level.start + (level.step * static_cast<float>(offset / 4)),
		                            .step = level.step};
		return to.period >= kMinWideStringPeriod
		           ? render_string_wide(out + offset, length, run_level, excitation.samples + offset, to, from,
		                                setup.line, string, excitation.written, !combed)
		           : render_string_narrow(out + offset, length, run_level, excitation.samples + offset, to, from,
		                                  setup.line, string, excitation.written, !combed);
	};
	if (glides == 0) {
		// No glide: its taps at both ends, so they step by exactly 0
		loudest = play(0, n, held, held);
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
	measure(resonator, loudest, input, n, coeffs.loop_samples);
	if (following) {
		const float energy = string_energy_after(string, setup.line, start, n, coeffs.period,
		                                         coeffs.period_samples - static_cast<float>(coeffs.period), coeffs);
		string_stretch(resonator, energy, coeffs.loop_samples, depth, drive.bowed, drive.struck, params.colour, n);
	}
	else {
		// At its pitch, and its window summed afresh when it's next followed
		resonator.stretch = 0.f;
		string.window = 0;
	}
}

/// Render a modal resonator's block, a bar, bell or drum, added into @p out.
///
/// A drum's modes are pulled sharp by how loud they ring. A bar's and a bell's never are, nor any driven by sustained
/// exciters alone (pitch_drop()). The modes' coefficients come from the source's cache. The block's level says when
/// the modes have gone quiet. Its output steps from the last block's output level to this one's (common.h's
/// OutputLevel).
///
/// @param drive What drives it. Its input's bandwidth sets the modes' input weights. The other exciter, if it feeds it,
/// is summed in once they're known (modal_cross_scale()). Its feed, if any, is stored as the modes play.
[[gnu::noinline]] void render_modal_source(int32_t* out, int32_t n, const SourceSetup& setup,
                                           const ResonatorDrive& drive) {
	SourceState& state = *setup.state;
	ResonatorState& resonator = state.resonator;
	const SourceParams& params = setup.resonator_params;
	const Excitation& excitation = drive.input;
	const float depth = drive.depth;
	const uint32_t at_rest = analog::ratio_increment(setup.increment, setup.ratio);
	const uint32_t increment = stretched_increment(at_rest, depth, resonator);
	const OutputLevel level = ramp_level(resonator.output_level, setup.level, n);
	const ModalCoeffs coeffs = cached_modal_coeffs(state, setup.resonator, increment, params.colour, params.shape,
	                                               drive.position, excitation.bandwidth, excitation.written);
	if (excitation.written) {
		sum_feeders(drive, n,
		            [&] { return modal_cross_scale(drive, setup.resonator, state.coefficients.payload.modal); });
	}
	const float loudest =
	    render_modal(out, n, level, excitation.samples, coeffs, resonator.modal, drive.feed, kChainFeed);
	if (drive.feed != nullptr) {
		pad_block(drive.feed, n);
	}
	if (depth > 0.f) {
		modal_stretch(resonator, modal_energy(coeffs, resonator, at_rest), depth, drive.bowed, drive.struck,
		              state.coefficients.payload.modal, n);
	}
	resonator.output_level = setup.level;
	measure(resonator, loudest, excitation.written, n);
}

/// Render a source's resonator for a block from @p drive, added into @p out, and return whether it ran.
///
/// A string with no delay line stays silent, and a resonator with nothing coming in that has died away is skipped:
/// either way it takes its output level as set, so it's heard from there when it next sounds. Anything else goes
/// through the source's resonator, or straight out with no resonator. A resonator's loop always takes a block in, so
/// one with nothing coming in is passed zeros.
bool render_resonator(int32_t* out, int32_t n, const SourceSetup& setup, const ResonatorDrive& drive) {
	ResonatorState& resonator = setup.state->resonator;
	if ((setup.resonator == Resonator::STRING && setup.line == nullptr) || (!drive.input.written && resonator.quiet)) {
		resonator.output_level = setup.level;
		return false; // nothing coming in, nothing left ringing
	}
	if (!drive.input.written) {
		if (setup.resonator == Resonator::OFF) {
			return false;
		}
		std::fill_n(drive.input.samples, (n + 7) & ~7, 0.f); // as far as the loops read
	}
	switch (setup.resonator) {
	case Resonator::OFF:
		write_excitation(out, n, drive.input.samples);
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
	Excitation excitation{.samples = block, .written = false, .bandwidth = 0.f};
	if (exciter_runs(setup)) {
		excitation = render_exciter_block(setup, exciter_coeffs(setup), n, block);
	}
	render_resonator(out, n, setup, home_drive(setup, excitation));
}

/// Whether a source's resonator can sound what's fed to it: anything but a string with no delay line
[[gnu::always_inline]] inline bool sounds(const SourceSetup* setup) {
	return setup != nullptr && (setup->resonator != Resonator::STRING || setup->line != nullptr);
}

/// Render a part's block with its exciters feeding both resonators (Routing::PARALLEL, Routing::CHAIN), added into
/// @p out.
///
/// Each exciter is rendered once, for its own resonator, into the scratch block of its number. It runs only while a
/// resonator it feeds can sound it (sounds()), else, as in Pairs, it waits. Resonator m's input is exciter m's samples
/// plus the other's, scaled by the other's strike scaling and make-up for it (CrossFeed). The home exciter's
/// bandwidth, from its settings even while it's silent, sets the resonator's own make-up whenever anything comes in,
/// so it holds as either exciter ends. An OFF resonator takes in only its own exciter and passes it out as it is, as
/// in Pairs, so with both OFF each exciter is heard once.
///
/// A resonator's twang or pitch drop comes from every exciter feeding it, and with a bow among them it only falls
/// between strikes (set_feeders(), bowed_twang()).
///
/// In Chain with both resonators on, resonator 2 takes in no exciter: its input is resonator 1's own samples, before
/// its level, times kChainFeed (ResonatorDrive::feed), whenever resonator 1 ran this block. It's struck nowhere along
/// it, and isn't pulled sharp. With one resonator OFF, only the other is heard, fed as in Parallel.
///
/// Resonator 1's input goes in the third block when resonator 2 reads exciter 1's block after it, and resonator 1's
/// is summed or is a string, which writes into its input; else it's summed in place. Resonator 2's is summed in place.
/// Chain's feed goes in the second block: exciter 2's samples are summed into resonator 1's input before it's written.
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

	std::array<ExciterCoeffs, 2> coeffs{};
	std::array<Excitation, 2> excitations{};
	for (size_t s = 0; s < 2; s++) {
		if (setups[s] == nullptr) {
			continue;
		}
		const SourceSetup& setup = *setups[s];
		const size_t other = 1 - s;
		coeffs[s] = exciter_coeffs(setup);
		float* block = scratch.blocks[s].data();
		const bool heard_somewhere = (takes[s] && sounds(setups[s])) || (crosses[other] && sounds(setups[other]));
		excitations[s] = heard_somewhere && exciter_runs(setup)
		                     ? render_exciter_block(setup, coeffs[s], n, block)
		                     : Excitation{.samples = block, .written = false, .bandwidth = 0.f};
	}
	float* feed = scratch.blocks[1].data();
	bool fed = false;    // resonator 1 ran this block, so resonator 2 has its feed
	bool struck = false; // and what fed resonator 1 (ResonatorDrive::struck and bowing)
	bool bowing = false;
	for (size_t m = 0; m < 2; m++) {
		if (!heard[m]) {
			continue;
		}
		const SourceSetup& setup = *setups[m];
		const size_t other = 1 - m;
		ResonatorDrive drive{};
		if (chained && m == 1) {
			drive = {.input = {.samples = feed, .written = fed, .bandwidth = 0.f},
			         .home = fed ? feed : nullptr,
			         .cross = {.samples = nullptr, .strike = 1.f, .bandwidth = 0.f},
			         .position = 0.f,
			         .depth = 0.f,
			         .bowed = false,
			         .struck = struck,
			         .bowing = bowing,
			         .feed = nullptr};
		}
		else {
			const bool crossing = crosses[m] && excitations[other].written;
			drive = home_drive(setup, excitations[m]);
			set_feeders(drive, setup.resonator, {.setup = takes[m] ? &setup : nullptr, .wrote = excitations[m].written},
			            {.setup = crosses[m] ? setups[other] : nullptr, .wrote = crossing});
			if (crossing) {
				drive.cross = {.samples = excitations[other].samples,
				               .strike = cross_strike(coeffs[other], setups[other]->resonator, setup.resonator)
				                         * cross_sustain(coeffs[other], setup),
				               .bandwidth = coeffs[other].bandwidth};
			}
			drive.input.written = excitations[m].written || crossing;
			drive.input.bandwidth = drive.input.written ? coeffs[m].bandwidth : 0.f;
			const bool read_after = m == 0 && crosses[1] && excitations[0].written;
			if (read_after && (crossing || setup.resonator == Resonator::STRING)) {
				drive.input.samples = scratch.blocks[2].data();
			}
			if (chained) {
				drive.feed = feed;
				struck = drive.struck;
				bowing = drive.bowing;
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
