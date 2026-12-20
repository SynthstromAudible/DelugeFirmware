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

/// An exciter's settings from its params. Timbre is how hard (strike, pluck) or how dense (noise); colour how bright,
/// as a lowpass at 1 to 64 times the note's frequency
ExciterCoeffs exciter_coeffs(Exciter type, const SourceParams& params, uint32_t increment) {
	const float timbre = clamp_lane(params.timbre, -1.f, 1.f);
	const float hard = (timbre + 1.f) * 0.5f; // 0 to 1
	ExciterCoeffs coeffs{.type = type, .length = 0, .step = 0.f, .threshold = kNoGate, .pole = 0.f, .level = 1.f};
	if (type == Exciter::STRIKE) {
		const float period = period_of(increment);
		// 400 samples (9 ms, a felt mallet) down to 2 (a click), never longer than the note's period
		const float octaves = 7.64385619f * (1.f - hard);
		const float length =
		    Argon<float>{exp2_lane(octaves + 1.f)}.Min(Argon<float>{period}).Max(Argon<float>{2.f}).GetLane<0>();
		coeffs.length = static_cast<uint32_t>(length);
		coeffs.step = reciprocal_lane(length);
		coeffs.bandwidth = 2.f * period * coeffs.step;
		// Taller the shorter it is, as √(28 / length) (at most 2), so it's about as loud at either end.
		coeffs.level =
		    (neon::reciprocal_sqrt<1>(Argon<float>{length}) * 5.29150262f).Min(Argon<float>{2.f}).GetLane<0>();
		return coeffs;
	}

	// The lowpass's pole for a cutoff of 2^(3 + 3·colour) harmonics of the note: e^(−2π·fc/fs)
	const float colour = clamp_lane(params.colour, -1.f, 1.f);
	const float harmonics = exp2_lane(3.f + (3.f * colour));
	const float cutoff = harmonics * static_cast<float>(increment) * (1.f / 4294967296.f); // over the sample rate
	coeffs.pole = exp2_lane(min_lane(cutoff, 1.f) * (-6.28318531f * 1.44269504f));
	// White noise comes out of the lowpass at √((1 − pole) / (1 + pole)) of its RMS: made up (to at most 16 times),
	// so colour changes how bright noise is and not how loud
	const Argon<float> pole{coeffs.pole};
	const Argon<float> power = (Argon<float>{1.f} - pole) * neon::reciprocal<1>(Argon<float>{1.f} + pole);
	Argon<float> makeup = neon::reciprocal_sqrt<1>(power.Max(Argon<float>{1.f / 256.f}));
	switch (type) {
	case Exciter::STRIKE:
		break;
	case Exciter::PLUCK: {
		// Two of the note's periods down to a quarter of one
		const float length = clamp_lane(exp2_lane(1.f - (3.f * hard)) * period_of(increment), 4.f, 16384.f);
		coeffs.length = static_cast<uint32_t>(length);
		coeffs.step = reciprocal_lane(length);
		coeffs.level = makeup.GetLane<0>();
		break;
	}
	case Exciter::NOISE:
		// From timbre 0 up, all of it (threshold kNoGate): below that, thinned to 1 in 2^12 at the bottom
		// by letting through only samples within 2^(12·timbre) of ±1
		// A NaN timbre comes out of the NEON clamp as the A9's default NaN, which is positive: not below 0, as < has it
		if (is_negative_bits(timbre)) {
			coeffs.threshold = static_cast<uint32_t>(2147483647.f * (1.f - exp2_lane(12.f * timbre)));
		}
		coeffs.level = 0.125f * makeup.GetLane<0>(); // it doesn't stop: a resonator builds it up
		break;
	}
	coeffs.bandwidth = harmonics; // the colour lowpass's corner
	return coeffs;
}

/// A source's string coefficients (string_coeffs()), recomputed only when their inputs change.
///
/// The cache key is the period after legal_string_period(), the damping clamped to 1e-12 to 1, the tone as passed,
/// and the stiffness. The tone needs no clamp: the one caller keeps it within 0 to kUndampedStringTone.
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
	// the tone and stiffness, products of a constant and a difference or a NEON clamp, come out +0, never −0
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
/// - The input weights b, only with kInput. Keyed on the position and bandwidth, each held to at least 0, and
///   recomputed whenever the recurrence is. A recurrence recomputed without kInput marks the weights stale.
///
/// If the source's cache last held string coefficients, it's reset first. Without kInput, the b returned is 0.
template <bool kInput>
[[gnu::noinline]] ModalCoeffs cached_modal_coeffs(SourceState& source, Resonator family, uint32_t increment,
                                                  float damping, float structure, float position, float bandwidth) {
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
		ModalCoeffs computed =
		    modal_coeffs<kInput>(family, ratios, factors, increment, effective_damping, effective_structure,
		                         kInput ? effective_position : 0.f, kInput ? effective_bandwidth : 0.f);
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
		if constexpr (kInput) {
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
		if constexpr (kInput) {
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
		if constexpr (kInput) {
			result.b[h] = Argon<float>::Load(&saved.b[4 * h]);
		}
	}
	return result;
}

/// The exciter's block, from @p excitation, into @p out as it is (no resonator)
template <bool kAdd>
[[gnu::noinline]] void write_excitation(int32_t* out, int32_t n, const float* excitation) {
	for (int32_t i = 0; i < n; i += 4) {
		Argon<int32_t> sample = Argon<float>::Load(excitation + i).ConvertTo<int32_t, 31>();
		if constexpr (kAdd) {
			sample = Argon<int32_t>::Load(out + i).AddSaturate(sample);
		}
		sample.StoreTo(out + i);
	}
}

/// Call @p f.template operator()<kInput, kAdd>() for the two flags
template <class F>
[[gnu::always_inline]] inline void with_flags(bool input, bool add, F&& f) {
	if (input) {
		add ? f.template operator()<true, true>() : f.template operator()<true, false>();
	}
	else {
		add ? f.template operator()<false, true>() : f.template operator()<false, false>();
	}
}

/// Prepare the string's comb history and cancellation for this block, then return whether the input was combed.
[[gnu::always_inline]] inline bool prepare_string_comb(float* excitation, int32_t n, const StringCoeffs& coeffs,
                                                       float bandwidth, float position, bool excited, float* line,
                                                       StringState& string) {
	const uint32_t delay = comb_delay(position, coeffs);
	const bool feeding = excited || (string.comb.primed && string.cancel_left > 0.f);
	const bool combed = delay != 0 && (feeding || string.comb.left > 0);
	if (combed) {
		const int32_t rounded = (n + 7) & ~7; // as far as render_string_wide() reads
		if (!excited) {
			std::fill_n(excitation, rounded, 0.f);
		}
		const float dc =
		    excited ? cancel_dc<true>(excitation, n, coeffs, string) : cancel_dc<false>(excitation, n, coeffs, string);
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

/// How far sharp @p family starts when struck or plucked by @p exciter (modal.h's kPitchDrop): none for noise, which
/// drives it evenly
[[gnu::always_inline]] inline float pitch_drop(Resonator family, Exciter exciter) {
	const auto index = std::clamp<int32_t>(static_cast<int32_t>(family) - static_cast<int32_t>(Resonator::BAR), 0, 2);
	return exciter == Exciter::NOISE ? 0.f : modal_internal::kPitchDrop[index];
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

/// Set a modal resonator's stretch for its next block, from its head's energy after this block.
///
/// @param coeffs What this block was rendered with, at its stretched pitch.
/// @param depth How far sharp it is at kStretchEnergy.
/// @param at_rest The fundamental's increment, unstretched.
///
/// Each mode's energy is y1² − a1·y1·y2 + a2·y2², which is its amplitude² times sin² ω. So it holds steady through the
/// mode's cycle, and it's weighted by the mode's frequency², as the stretch a mode makes is. The modes' sum is divided
/// by the fundamental's ω² as it was tuned: @p at_rest times 1 + the stretch. That leaves each mode's amplitude² times
/// its ratio², so the same strike stretches it as far whatever the note.
///
/// The stretch is depth · 2E / (E + kStretchEnergy). However much more comes in, from more osc volume or a harder
/// strike, it's stretched further. At kStretchEnergy the stretch is @p depth, and it never goes past twice @p depth.
///
/// A bright hit's high modes stretch it most and die soonest. So the stretch falls fast at first, then settles slowly
/// with the low modes.
[[gnu::always_inline]] inline void modal_stretch(const ModalCoeffs& coeffs, ResonatorState& resonator, float depth,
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
	const float energy = pairs.GetLane<0>() * reciprocal_lane(omega * omega);
	// depth · 2E / (E + kStretchEnergy): depth at kStretchEnergy, twice it at most
	resonator.stretch = 2.f * depth * energy * reciprocal_lane(energy + modal_internal::kStretchEnergy);
}

/// How far sharp a string starts when struck or plucked by @p exciter (string.h's kStringPitchDrop): none for noise,
/// which drives it evenly
[[gnu::always_inline]] inline float string_pitch_drop(Exciter exciter) {
	return exciter == Exciter::NOISE ? 0.f : kStringPitchDrop;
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
/// @param coeffs The block's coefficients, for the allpasses' a.
///
/// The energy returned is the sum of three parts:
/// - The window's squares (StringState::window_squares).
/// - The square of the sample just past the window, times @p fraction. Why: as the fraction carries a bright string's
///   pulse round, the pulse crosses the window's end. Without this part, the energy would jump by a sample's worth.
/// - Each allpass's held energy, q² / (1 − a²), with q its state and a its coefficient. Why: the line and the allpasses
///   together hold what the loop keeps, losses aside. That stays true however a stiff string's dispersion reshapes its
///   period.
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
	const float q = string.allpass;
	const float q2 = string.allpass2;
	const float a = coeffs.allpass;
	const float b = coeffs.allpass2;
	return string.window_squares + (fraction * edge * edge) + (q * q * reciprocal_lane(1.f - (a * a)))
	       + (q2 * q2 * reciprocal_lane(1.f - (b * b)));
}

/// Set a string's stretch for its next block, from the energy its loop holds.
///
/// @param energy From string_energy_after().
/// @param period The loop's length in samples. @p energy over it is the mean square E.
/// @param depth How far sharp it is at kStringStretchLevel.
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
[[gnu::always_inline]] inline void string_stretch(ResonatorState& resonator, float energy, float period, float depth) {
	const float mean_square = energy * reciprocal_lane(period);
	constexpr float kEnergy = kStringStretchLevel * kStringStretchLevel;
	resonator.stretch = 2.f * depth * mean_square * reciprocal_lane(mean_square + kEnergy);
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
/// allpasses (@p to's) delay the fundamental by @p extra (it hardly changes over a glide), on top of the taps'
/// @p period
[[gnu::noinline]] StringCoeffs glide_coeffs(float period, uint32_t whole, float damping, float tone, float extra,
                                            const StringCoeffs& to) {
	return string_coeffs_on(period, whole, damping, tone, period + extra, to.allpass, to.allpass2);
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

	// The last block's taps, through this block's allpasses
	StringCoeffs was = before.coeffs;
	was.allpass = to.allpass;
	was.allpass2 = to.allpass2;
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

/// A string's eight-wide loop (string.h's render_string_wide()) for its options. A stiff loop always glides: with no
/// glide it's passed its taps as both ends, and they step by exactly 0.
///
/// It calls each loop directly rather than through a table of pointers. Taking a loop's address stops the compiler
/// specialising it for its call. The plain ringing loop measured 43 cycles a pass through a table, against 41 called
/// directly.
[[gnu::always_inline]] inline float render_wide(bool input, bool add, Stiffness stiffness, bool glide, int32_t* out,
                                                int32_t n, const float* excitation, const StringCoeffs& to,
                                                const StringCoeffs& from, float* line, StringState& state,
                                                bool cancels_dc) {
	float level = 0.f;
	with_flags(input, add, [&]<bool kInput, bool kAdd>() {
		switch (stiffness) {
		case Stiffness::NONE:
			level = glide ? render_string_wide<kInput, kAdd, Stiffness::NONE, true>(out, n, excitation, to, from, line,
			                                                                        state, cancels_dc)
			              : render_string_wide<kInput, kAdd, Stiffness::NONE, false>(out, n, excitation, to, from, line,
			                                                                         state, cancels_dc);
			break;
		case Stiffness::ONE:
			level = render_string_wide<kInput, kAdd, Stiffness::ONE, true>(out, n, excitation, to, from, line, state,
			                                                               cancels_dc);
			break;
		case Stiffness::TWO:
			level = render_string_wide<kInput, kAdd, Stiffness::TWO, true>(out, n, excitation, to, from, line, state,
			                                                               cancels_dc);
			break;
		}
	});
	return level;
}

/// An exciter's block, as its resonator takes it
struct Excitation {
	float* samples; ///< The part's scratch block
	bool written;   ///< Whether the exciter wrote into it this block
	/// How many of the note's harmonics the exciter reaches. Set whenever the exciter ran this block, written or not,
	/// and 0 when it didn't run
	float bandwidth;
};

/// Render a source's exciter for a block of @p n samples into @p excitation, and return the block.
///
/// The exciter runs only while the source's gain isn't 0 and, for a strike or a pluck, until it's over. Its gain is the
/// source's, averaged over the block. A written excitation is saturated if kSaturateExciters, and zeroed past @p n to
/// the next multiple of 8, as far as the loops read.
Excitation render_exciter_block(const SourceSetup& setup, int32_t n, float* excitation) {
	SourceState& state = *setup.state;
	Excitation block{.samples = excitation, .written = false, .bandwidth = 0.f};
	const bool over = setup.exciter != Exciter::NOISE && state.exciter.position == ExciterState::kOver;
	if (!setup.gain.is_zero() && !over) {
		const ExciterCoeffs coeffs = exciter_coeffs(setup.exciter, setup.exciter_params, setup.increment);
		block.bandwidth = coeffs.bandwidth;
		constexpr float kQ31 = 1.f / 2147483648.f;
		float gain = (setup.gain.start + setup.gain.end) * (0.5f * kQ31);
		// The modes take in a strike's area where a string takes its height, and the area grows with the strike's
		// length: brought back to the area of the 28-sample strike (timbre 0, where its height is 1), so a harder,
		// shorter strike is louder on the modes as it is on the string
		if (setup.exciter == Exciter::STRIKE && setup.resonator != Resonator::STRING) {
			gain *= 28.f * coeffs.step;
		}
		block.written = render_exciter(coeffs, gain, n, state.exciter, excitation);
		if constexpr (kSaturateExciters) {
			if (block.written) {
				saturate(excitation, n, kExciterCeiling * gain);
			}
		}
		if (block.written && (n & 7) != 0) {
			const int32_t rounded = (n + 7) & ~7;
			std::fill(excitation + n, excitation + rounded, 0.f);
		}
	}
	return block;
}

/// Render a string resonator's block into @p out, driven by @p excitation, adding to @p out if @p add.
///
/// The string is pulled sharp by how loud it is, and its taps glide from the last block's to this block's. What goes in
/// is combed for where it's struck along the string. The block's level says when the string has gone quiet. While its
/// energy is followed, that energy sets its stretch for the next block.
///
/// @param excitation The exciter's block. Its bandwidth sets the comb's make-up. The comb writes into its samples.
[[gnu::noinline]] void render_string_source(int32_t* out, int32_t n, const SourceSetup& setup, bool add,
                                            const Excitation& excitation) {
	SourceState& state = *setup.state;
	ResonatorState& resonator = state.resonator;
	StringState& string = resonator.string;
	const SourceParams& params = setup.resonator_params;
	// Pulled sharp by how loud it is (string_stretch())
	const float depth = string_pitch_drop(setup.exciter);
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
	// menu (a square law, undone by menu_of()), and its shape's its stiffness
	const float tone = kUndampedStringTone * (1.f - menu_of(params.colour));
	const float stiffness = kMaxStringStiffness * clamp_lane(params.shape, 0.f, 1.f);
	const StringCoeffs coeffs = cached_string_coeffs(state, period, params.colour, tone, stiffness);
	std::array<StringRun, kMaxGlideWholes + 1> runs;
	const CoefficientCache::String& now = state.coefficients.payload.string;
	const uint32_t glides = cached ? plan_glide(before, coeffs, now.damping, now.tone, n, clear, runs) : 0;
	// Struck or plucked along its length: what goes in combed, the excitation and the DC its area's taken back out
	// with (string.h's cancel_dc()) both, so the comb takes the same harmonics out of each. That goes on while
	// either's still coming in, and for the comb's delay after, so its copy goes in whole: a strike can be over
	// long before it's due
	const float position = strike_position(setup.exciter_params.shape);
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
	// Through one allpass, both, or none, as its coefficients have them (stiff_loop())
	const Stiffness allpasses = string_stiffness(coeffs);
	// One run of the block, its taps stepping from from's to to's
	const auto play = [&](int32_t offset, int32_t length, const StringCoeffs& to, const StringCoeffs& from,
	                      bool glide) {
		return to.period >= kMinWideStringPeriod
		           ? render_wide(input, add, allpasses, glide, out + offset, length, excitation.samples + offset, to,
		                         from, setup.line, string, !combed)
		           : render_string_narrow(out + offset, length, input ? excitation.samples + offset : nullptr, add, to,
		                                  from, setup.line, string, !combed);
	};
	if (glides == 0) {
		// No glide: its taps at both ends, so they step by exactly 0
		loudest = play(0, n, coeffs, coeffs, false);
	}
	for (uint32_t r = 0; r < glides; r++) {
		const StringRun& run = runs[r];
		loudest = std::max(loudest, play(run.start, run.length, run.to, run.from, true));
	}
	// Its samples, all clean, and everything else n further back
	string.clean = std::min<uint32_t>(string.clean + static_cast<uint32_t>(n), kStringLength);
	measure(resonator, loudest, input, n, coeffs.loop_samples);
	if (following) {
		const float energy = string_energy_after(string, setup.line, start, n, coeffs.period,
		                                         coeffs.period_samples - static_cast<float>(coeffs.period), coeffs);
		string_stretch(resonator, energy, coeffs.loop_samples, depth);
	}
	else {
		// At its pitch, and its window summed afresh when it's next followed
		resonator.stretch = 0.f;
		string.window = 0;
	}
}

/// Render a modal resonator's block, a bar, bell or drum, into @p out, adding to @p out if @p add.
///
/// A drum's modes are pulled sharp by how loud they ring. A bar's and a bell's never are, nor any driven by noise
/// (pitch_drop()). The modes' coefficients come from the source's cache. The excitation goes in only if the exciter
/// wrote it. The block's level says when the modes have gone quiet.
///
/// @param excitation The exciter's block. Its bandwidth sets the modes' input weights.
[[gnu::noinline]] void render_modal_source(int32_t* out, int32_t n, const SourceSetup& setup, bool add,
                                           const Excitation& excitation) {
	SourceState& state = *setup.state;
	ResonatorState& resonator = state.resonator;
	const SourceParams& params = setup.resonator_params;
	const float depth = pitch_drop(setup.resonator, setup.exciter);
	const uint32_t at_rest = analog::ratio_increment(setup.increment, setup.ratio);
	const uint32_t increment = stretched_increment(at_rest, depth, resonator);
	float loudest = 0.f;
	with_flags(excitation.written, add, [&]<bool kInput, bool kAdd>() {
		const ModalCoeffs coeffs = cached_modal_coeffs<kInput>(
		    state, setup.resonator, increment, params.colour, params.shape,
		    kInput ? strike_position(setup.exciter_params.shape) : 0.f, kInput ? excitation.bandwidth : 0.f);
		loudest = render_modal<kInput, kAdd>(out, n, excitation.samples, coeffs, resonator.modal);
		if (depth > 0.f) {
			modal_stretch(coeffs, resonator, depth, at_rest);
		}
	});
	measure(resonator, loudest, excitation.written, n);
}

/// Render a source's block into @p out, adding to @p out if @p add, and return whether it wrote anything.
///
/// A string with no delay line stays silent. Otherwise the exciter runs first, into the scratch block. A resonator
/// with nothing coming in that has died away is skipped. Anything else goes through the source's resonator, or
/// straight out with no resonator.
bool render_source(int32_t* out, int32_t n, const SourceSetup& setup, bool add, Scratch& scratch) {
	if (setup.resonator == Resonator::STRING && setup.line == nullptr) {
		return false;
	}
	const Excitation excitation = render_exciter_block(setup, n, scratch.excitation.data());
	if (!excitation.written && setup.state->resonator.quiet) {
		return false; // nothing coming in, nothing left ringing
	}
	switch (setup.resonator) {
	case Resonator::OFF:
		if (!excitation.written) {
			return false;
		}
		add ? write_excitation<true>(out, n, excitation.samples) : write_excitation<false>(out, n, excitation.samples);
		return true;
	case Resonator::STRING:
		render_string_source(out, n, setup, add, excitation);
		return true;
	case Resonator::BAR:
	case Resonator::BELL:
	case Resonator::DRUM:
		render_modal_source(out, n, setup, add, excitation);
		return true;
	}
	return false;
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

void render_part(const std::array<const SourceSetup*, 2>& sources, Buffer out, Output output, Scratch& scratch) {
	using namespace physical_part_internal;
	const auto n = static_cast<int32_t>(out.size());
	int32_t* raw = raw_view(out).data();
	bool add = output == Output::ADD; // the first source to write overwrites, unless the output's to be added to
	for (const SourceSetup* setup : sources) {
		if (setup == nullptr || setup->state == nullptr || setup->increment == 0) {
			continue;
		}
		if (render_source(raw, n, *setup, add, scratch)) {
			add = true;
		}
	}
	if (!add) {
		std::fill_n(raw, n, 0); // nothing sounding, and the output's to be overwritten
	}
}

} // namespace deluge::dsp::fixed::physical
