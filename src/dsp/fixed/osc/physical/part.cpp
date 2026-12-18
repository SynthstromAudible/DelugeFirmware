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
#include <limits>

namespace deluge::dsp::fixed::physical {
// Named rather than anonymous: the DSP library is a unity build
namespace physical_part_internal {

/// A resonator with nothing coming in has died away once its level (ResonatorState::level) is 90 dB below how loud it
/// was struck, or below −110 dBFS
constexpr float kQuietBelowStruck = 3.16e-5f;
constexpr float kQuietFloor = 3.16e-6f;
#if defined(DELUGE_PHYSICAL_TEST_INSTRUMENTATION)
static testing::CoefficientCacheStats cache_stats{};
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

/// A resonator's level moved on by @p samples whose loudest sample was @p loudest, and whether it's now quiet
[[gnu::always_inline]] inline void measure(ResonatorState& resonator, float loudest, bool excited, int32_t samples) {
	resonator.level = std::max(loudest, resonator.level * decay_for_samples(samples));
	if (excited) {
		resonator.struck = std::max(resonator.struck, resonator.level);
	}
	resonator.quiet = !excited && resonator.level < std::max(resonator.struck * kQuietBelowStruck, kQuietFloor);
}

/// Where an exciter strikes or plucks its resonator, 0 to 0.5 of the way along it, from its shape (0 to 1). 0 is off:
/// struck at an end, as if the position weren't there
/// From 0.05 at the knob's first step, so that step isn't so near the end that hardly anything's left
[[gnu::always_inline]] inline float strike_position(float shape) {
	if (shape <= 0.f) {
		return 0.f;
	}
	return 0.05f + (0.45f * Argon<float>{shape}.Min(Argon<float>{1.f}).GetLane<0>());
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
	const float timbre = std::clamp(params.timbre, -1.f, 1.f);
	const float hard = (timbre + 1.f) * 0.5f; // 0 to 1
	ExciterCoeffs coeffs{.type = type, .length = 0, .step = 0.f, .threshold = 0xFFFFFFFFu, .pole = 0.f, .level = 1.f};
	if (type == Exciter::STRIKE) {
		const float period = period_of(increment);
		// 400 samples (9 ms, a felt mallet) down to 2 (a click), never longer than the note's period
		const float octaves = 7.64385619f * (1.f - hard);
		const float length =
		    Argon<float>{exp2_lane(octaves + 1.f)}.Min(Argon<float>{period}).Max(Argon<float>{2.f}).GetLane<0>();
		coeffs.length = static_cast<uint32_t>(length);
		coeffs.step = 1.f / length;
		coeffs.bandwidth = 2.f * period * neon::reciprocal<2>(Argon<float>{length}).GetLane<0>();
		// Taller the shorter it is, as √(28 / length) (at most 2), so it's about as loud at either end.
		coeffs.level =
		    (neon::reciprocal_sqrt<1>(Argon<float>{length}) * 5.29150262f).Min(Argon<float>{2.f}).GetLane<0>();
		return coeffs;
	}

	// The lowpass's pole for a cutoff of 2^(3 + 3·colour) harmonics of the note: e^(−2π·fc/fs)
	const float colour = std::clamp(params.colour, -1.f, 1.f);
	const float harmonics = exp2_lane(3.f + (3.f * colour));
	const float cutoff = harmonics * static_cast<float>(increment) * (1.f / 4294967296.f); // over the sample rate
	coeffs.pole = exp2_lane(std::min(cutoff, 1.f) * (-6.28318531f * 1.44269504f));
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
		const float length = std::clamp(exp2_lane(1.f - (3.f * hard)) * period_of(increment), 4.f, 16384.f);
		coeffs.length = static_cast<uint32_t>(length);
		coeffs.step = 1.f / length;
		coeffs.level = makeup.GetLane<0>();
		break;
	}
	case Exciter::NOISE:
		// From timbre 0 up, all of it (threshold 0xFFFFFFFF: no gate): below that, thinned to 1 in 2^12 at the bottom
		// by letting through only samples within 2^(12·timbre) of ±1
		if (timbre < 0.f) {
			coeffs.threshold = static_cast<uint32_t>(2147483647.f * (1.f - exp2_lane(12.f * timbre)));
		}
		coeffs.level = 0.125f * makeup.GetLane<0>(); // it doesn't stop: a resonator builds it up
		break;
	}
	coeffs.bandwidth = harmonics; // the colour lowpass's corner
	return coeffs;
}

[[gnu::always_inline]] inline StringCoeffs cached_string_coeffs(SourceState& source, float period, float damping,
                                                                float tone) {
	CoefficientCache& cache = source.coefficients;
	const float effectivePeriod = legal_string_period(period);
	const float effectiveDamping = Argon<float>{damping}.Max(Argon<float>{1e-12f}).Min(Argon<float>{1.f}).GetLane<0>();
	const float effectiveTone = Argon<float>{tone}.Max(Argon<float>{0.f}).Min(Argon<float>{1.f}).GetLane<0>();
	if (cache.kind != CoefficientCache::Kind::STRING) {
		cache.payload.string = {};
		cache.kind = CoefficientCache::Kind::STRING;
	}
	CoefficientCache::String& saved = cache.payload.string;
	if (saved.period_input != effectivePeriod || saved.damping != effectiveDamping || saved.tone != effectiveTone) {
		const StringCoeffs computed = string_coeffs(effectivePeriod, effectiveDamping, effectiveTone);
		for (size_t i = 0; i < 4; i++) {
			saved.taps[i] = computed.taps[i];
		}
		saved.period = computed.period;
		saved.period_samples = computed.period_samples;
		saved.period_input = effectivePeriod;
		saved.damping = effectiveDamping;
		saved.tone = effectiveTone;
#if defined(DELUGE_PHYSICAL_TEST_INSTRUMENTATION)
		++cache_stats.stringRecomputes;
#endif
	}
	else {
#if defined(DELUGE_PHYSICAL_TEST_INSTRUMENTATION)
		++cache_stats.stringHits;
#endif
	}
	return {
	    .taps = {saved.taps[0], saved.taps[1], saved.taps[2], saved.taps[3]},
	    .period = saved.period,
	    .period_samples = saved.period_samples,
	};
}

template <bool kInput>
[[gnu::always_inline]] inline ModalCoeffs cached_modal_coeffs(SourceState& source, Resonator family, uint32_t increment,
                                                              float damping, float structure, float position,
                                                              float bandwidth) {
	CoefficientCache& cache = source.coefficients;
	if (cache.kind != CoefficientCache::Kind::MODAL) {
		cache.payload.modal = {};
		cache.kind = CoefficientCache::Kind::MODAL;
	}
	CoefficientCache::Modal& saved = cache.payload.modal;
	const float effectiveDamping = Argon<float>{damping}.Max(Argon<float>{1e-12f}).Min(Argon<float>{1.f}).GetLane<0>();
	const float effectiveStructure = Argon<float>{structure}.Min(Argon<float>{1.f}).GetLane<0>();
	const float effectivePosition = position > 0.f ? position : 0.f;
	const float effectiveBandwidth = bandwidth > 0.f ? bandwidth : 0.f;
	const uint8_t familyKey = static_cast<uint8_t>(family);
	const bool recurrenceChanged = !saved.recurrence_valid || saved.family != familyKey || saved.increment != increment
	                               || saved.damping != effectiveDamping || saved.structure != effectiveStructure;
	if (recurrenceChanged) {
		ModalCoeffs computed =
		    modal_coeffs<kInput>(family, increment, effectiveDamping, effectiveStructure,
		                         kInput ? effectivePosition : 0.f, kInput ? effectiveBandwidth : 0.f);
		for (size_t h = 0; h < 2; h++) {
			computed.a1[h].StoreTo(&saved.a1[4 * h]);
			computed.minus_a2[h].StoreTo(&saved.minus_a2[4 * h]);
		}
		saved.family = familyKey;
		saved.increment = increment;
		saved.damping = effectiveDamping;
		saved.structure = effectiveStructure;
		saved.recurrence_valid = true;
		saved.weights_valid = false;
#if defined(DELUGE_PHYSICAL_TEST_INSTRUMENTATION)
		++cache_stats.modalRecurrenceRecomputes;
#endif
		if constexpr (kInput) {
			for (size_t h = 0; h < 2; h++) {
				computed.b[h].StoreTo(&saved.b[4 * h]);
			}
			saved.position = effectivePosition;
			saved.bandwidth = effectiveBandwidth;
			saved.weights_valid = true;
#if defined(DELUGE_PHYSICAL_TEST_INSTRUMENTATION)
			++cache_stats.modalWeightRecomputes;
#endif
		}
	}
	else {
#if defined(DELUGE_PHYSICAL_TEST_INSTRUMENTATION)
		++cache_stats.modalRecurrenceHits;
#endif
		if constexpr (kInput) {
			if (!saved.weights_valid || saved.position != effectivePosition || saved.bandwidth != effectiveBandwidth) {
				std::array<Argon<float>, 2> weights = modal_internal::modal_input_coeffs(
				    family, increment, effectiveStructure, effectivePosition, effectiveBandwidth);
				for (size_t h = 0; h < 2; h++) {
					weights[h].StoreTo(&saved.b[4 * h]);
				}
				saved.position = effectivePosition;
				saved.bandwidth = effectiveBandwidth;
				saved.weights_valid = true;
#if defined(DELUGE_PHYSICAL_TEST_INSTRUMENTATION)
				++cache_stats.modalWeightRecomputes;
#endif
			}
			else {
#if defined(DELUGE_PHYSICAL_TEST_INSTRUMENTATION)
				++cache_stats.modalWeightHits;
#endif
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
                                                       ResonatorState& resonator) {
	const uint32_t delay = comb_delay(position, coeffs);
	const bool feeding = excited || (resonator.comb_primed && resonator.cancel_left > 0.f);
	const bool combed = delay != 0 && (feeding || resonator.comb_left > 0);
	if (combed) {
		const int32_t rounded = (n + 7) & ~7; // as far as render_string() reads
		if (!excited) {
			std::fill_n(excitation, rounded, 0.f);
		}
		const float dc = excited ? cancel_dc<true>(excitation, n, coeffs, resonator)
		                         : cancel_dc<false>(excitation, n, coeffs, resonator);
		const Argon<float> dc_vector{dc};
		for (int32_t i = 0; i < rounded; i += 4) {
			(Argon<float>::Load(excitation + i) + dc_vector).StoreTo(excitation + i);
		}
		if (!resonator.comb_primed) {
			// Held for the run, so the copy comes back out at the scale it went in at
			resonator.comb_scale = comb_makeup(bandwidth, position);
		}
		comb_excitation(excitation, n, delay, resonator.comb_scale, line, resonator);
		resonator.comb_left = feeding ? delay : resonator.comb_left - std::min<uint32_t>(resonator.comb_left, n);
	}
	else {
		resonator.comb_primed = false;
		resonator.comb_left = 0;
	}
	resonator.since_comb =
	    combed ? 0 : std::min<uint32_t>(resonator.since_comb + static_cast<uint32_t>(n), kStringLength);
	return combed;
}

/// A modal resonator's @p increment, its head stretched by a strike or pluck: kPitchDrop sharp while it's excited,
/// then sagging back with its energy, (level / level struck)², as it dies away, and never back up till it's struck
/// again. Noise drives it evenly, so it's left at pitch; and so is anything under a cent sharp, so the coefficients
/// stay cached once it's settled
[[gnu::always_inline]] inline uint32_t stretched_increment(uint32_t increment, Resonator family, Exciter exciter,
                                                           ResonatorState& resonator, bool excited) {
	const auto index = std::clamp<int32_t>(static_cast<int32_t>(family) - static_cast<int32_t>(Resonator::BAR), 0, 2);
	const float depth = modal_internal::kPitchDrop[index];
	if (depth <= 0.f || exciter == Exciter::NOISE) {
		return increment;
	}
	if (excited) {
		resonator.stretch = depth;
	}
	else if (resonator.struck > 0.f) {
		const float relative =
		    Argon<float>{resonator.level * neon::reciprocal<2>(Argon<float>{resonator.struck}).GetLane<0>()}
		        .Min(Argon<float>{1.f})
		        .GetLane<0>();
		resonator.stretch = std::min(resonator.stretch, depth * relative * relative);
	}
	if (resonator.stretch < 0.000578f) { // a cent
		return increment;
	}
	const float stretched = static_cast<float>(increment) * (1.f + resonator.stretch);
	return static_cast<uint32_t>(std::min(stretched, 2147483520.f));
}

/// A source into @p out, adding to it if @p add. Returns whether it wrote anything, and its loudest sample (full scale
/// 1) into @p loudest: infinite if it didn't measure it
bool render_source(int32_t* out, int32_t n, const SourceSetup& setup, bool add, Scratch& scratch, float& loudest) {
	loudest = 0.f;
	if (setup.resonator == Resonator::STRING && setup.line == nullptr) {
		return false;
	}
	SourceState& state = *setup.state;
	float* excitation = scratch.excitation.data();
	bool excited = false;
	float bandwidth = 0.f; // the exciter's, if there is one this block
	const bool over = setup.exciter != Exciter::NOISE && state.exciter.position == ExciterState::kOver;
	if (!setup.gain.is_zero() && !over) {
		const ExciterCoeffs coeffs = exciter_coeffs(setup.exciter, setup.exciter_params, setup.increment);
		bandwidth = coeffs.bandwidth;
		constexpr float kQ31 = 1.f / 2147483648.f;
		float gain = (setup.gain.start + setup.gain.end) * (0.5f * kQ31);
		// The modes take in a ./dbt strike's area where a string takes its height, and the area grows with the strike's
		// length: brought back to the area of the 28-sample strike (timbre 0, where its height is 1), so a harder,
		// shorter strike is louder on the modes as it is on the string
		if (setup.exciter == Exciter::STRIKE && setup.resonator != Resonator::STRING) {
			gain *= 28.f * coeffs.step;
		}
		excited = render_exciter(coeffs, gain, n, state.exciter, excitation);
		if constexpr (kSaturateExciters) {
			if (excited) {
				saturate(excitation, n, kExciterCeiling * gain);
			}
		}
		if (excited && (n & 7) != 0) {
			const int32_t rounded = (n + 7) & ~7;
			std::fill(excitation + n, excitation + rounded, 0.f);
		}
	}
	ResonatorState& resonator = state.resonator;
	if (!excited && resonator.quiet) {
		return false; // nothing coming in, nothing left ringing
	}
	const SourceParams& params = setup.resonator_params;
	switch (setup.resonator) {
	case Resonator::OFF:
		if (!excited) {
			return false;
		}
		add ? write_excitation<true>(out, n, excitation) : write_excitation<false>(out, n, excitation);
		loudest = std::numeric_limits<float>::infinity();
		return true;
	case Resonator::STRING: {
		const uint32_t increment = analog::ratio_increment(setup.increment, params.timbre);
		// Its taps kept off what the comb's kept, till it's written over it (state.h's kCombClearPeriod)
		const Argon<float> clear{static_cast<float>(kCombClearPeriod - 1 + resonator.since_comb)};
		const float period = Argon<float>{period_of(increment)}.Min(clear).GetLane<0>();
		const StringCoeffs coeffs = cached_string_coeffs(state, period, params.colour, params.shape);
		// Struck or plucked along its length: what goes in combed, the excitation and the DC its area's taken back out
		// with (string.h's cancel_dc()) both, so the comb takes the same harmonics out of each. That goes on while
		// either's still coming in, and for the comb's delay after, so its copy goes in whole: a strike can be over
		// long before it's due
		const float position = strike_position(setup.exciter_params.shape);
		const bool combed =
		    prepare_string_comb(excitation, n, coeffs, bandwidth, position, excited, setup.line, resonator);
		const bool input = excited || combed;
		float swing = 0.f;
		with_flags(input, add, [&]<bool kInput, bool kAdd>() {
			swing = coeffs.period >= kMinWideStringPeriod
			            ? render_string<kInput, kAdd, true>(out, n, excitation, coeffs, setup.line, resonator, !combed,
			                                                &loudest)
			            : render_string<kInput, kAdd, false>(out, n, excitation, coeffs, setup.line, resonator, !combed,
			                                                 &loudest);
		});
		measure(resonator, swing, input, n);
		return true;
	}
	case Resonator::BAR:
	case Resonator::BELL:
	case Resonator::DRUM: {
		const uint32_t increment = stretched_increment(analog::ratio_increment(setup.increment, params.timbre),
		                                               setup.resonator, setup.exciter, resonator, excited);
		with_flags(excited, add, [&]<bool kInput, bool kAdd>() {
			const ModalCoeffs coeffs = cached_modal_coeffs<kInput>(
			    state, setup.resonator, increment, params.colour, params.shape,
			    kInput ? strike_position(setup.exciter_params.shape) : 0.f, kInput ? bandwidth : 0.f);
			loudest = render_modal<kInput, kAdd>(out, n, excitation, coeffs, resonator);
		});
		measure(resonator, loudest, excited, n);
		return true;
	}
	}
	return false;
}

/// @p sources into @p out, overwriting it unless @p add. Returns how loud the block can be at most (full scale 1): its
/// sources' loudest samples summed
float render_sources(const std::array<const SourceSetup*, 2>& sources, int32_t* out, int32_t n, bool add,
                     Scratch& scratch) {
	float most = 0.f;
	for (const SourceSetup* setup : sources) {
		if (setup == nullptr || setup->state == nullptr || setup->increment == 0) {
			continue;
		}
		float loudest = 0.f;
		if (render_source(out, n, *setup, add, scratch, loudest)) {
			add = true;
			most += loudest;
		}
	}
	if (!add) {
		std::fill_n(out, n, 0); // nothing sounding, and the output's to be overwritten
	}
	return most;
}

/// The block's loudest sample, full scale 1
[[gnu::always_inline]] inline float block_peak(const int32_t* out, int32_t n) {
	Argon<float> most{0.f};
	int32_t i = 0;
	for (; i + 4 <= n; i += 4) {
		most = most.Max(Argon<int32_t>::Load(out + i).ConvertTo<float, 31>().Absolute());
	}
	ArgonHalf<float> pairs = most.GetLow().PairwiseMax(most.GetHigh());
	pairs = pairs.PairwiseMax(pairs);
	float peak = pairs.GetLane<0>();
	for (; i < n; i++) {
		peak = std::max(peak, std::abs(static_cast<float>(out[i]) * (1.f / 2147483648.f)));
	}
	return peak;
}

/// Hold the block in @p out under the limiter's ceiling, @p loudest the most it can be (full scale 1): turned down
/// whole at once if it would go over (its first sample may be its loudest), and let back up across the block, never
/// faster than kLimiterRelease, so letting go doesn't step
void limit_block(int32_t* out, int32_t n, float loudest, LimiterState& limiter) {
	if (limiter.gain >= 1.f && loudest <= limiter.ceiling) {
		return; // it can't reach the ceiling, and there's nothing to let go of
	}
	const float peak = block_peak(out, n);
	const float released =
	    1.f - ((1.f - limiter.gain) * exp2_lane(static_cast<float>(n) * (-1.44269504f / kLimiterRelease)));
	const float wanted =
	    peak > limiter.ceiling ? limiter.ceiling * neon::reciprocal<2>(Argon<float>{peak}).GetLane<0>() : 1.f;
	float to = std::min(released, wanted);
	if (to > 0.9999f) {
		to = 1.f;
	}
	const float from = std::min(limiter.gain, to); // down at once, up across the block
	limiter.gain = to;
	if (from >= 1.f) {
		return;
	}
	const float step = (to - from) / static_cast<float>(n);
	Argon<float> gain = Argon<float>{from + step, from + (2.f * step), from + (3.f * step), from + (4.f * step)};
	const Argon<float> steps{4.f * step};
	int32_t i = 0;
	for (; i + 4 <= n; i += 4) {
		(Argon<int32_t>::Load(out + i).ConvertTo<float, 31>() * gain).ConvertTo<int32_t, 31>().StoreTo(out + i);
		gain = gain + steps;
	}
	for (; i < n; i++) {
		const float g = from + (step * static_cast<float>(i + 1));
		out[i] = static_cast<int32_t>(static_cast<float>(out[i]) * g);
	}
}

} // namespace physical_part_internal

#if defined(DELUGE_PHYSICAL_TEST_INSTRUMENTATION)
void testing::resetCoefficientCacheStats() {
	physical_part_internal::cache_stats = {};
}

testing::CoefficientCacheStats testing::coefficientCacheStats() {
	return physical_part_internal::cache_stats;
}
#endif

void render_part(const std::array<const SourceSetup*, 2>& sources, Buffer out, Output output, Scratch& scratch) {
	using namespace physical_part_internal;
	const auto n = static_cast<int32_t>(out.size());
	render_sources(sources, raw_view(out).data(), n, output == Output::ADD, scratch);
}

void render_part(const std::array<const SourceSetup*, 2>& sources, Buffer out, Scratch& scratch,
                 LimiterState& limiter) {
	using namespace physical_part_internal;
	constexpr float kQ31 = 1.f / 2147483648.f;
	// The sources turned up, and the ceiling kept up with the loudest they've been since note-on
	std::array<SourceSetup, 2> turned_up{};
	std::array<const SourceSetup*, 2> pointers{};
	float gain = 0.f;
	for (size_t s = 0; s < 2; s++) {
		if (sources[s] == nullptr || sources[s]->state == nullptr || sources[s]->increment == 0) {
			continue;
		}
		turned_up[s] = *sources[s];
		const analog::BlockParams::Ramp& g = sources[s]->gain;
		gain += (g.start + g.end) * (0.5f * kQ31);
		turned_up[s].gain = {g.start * kMakeup, g.end * kMakeup};
		pointers[s] = &turned_up[s];
	}
	limiter.ceiling = std::max(limiter.ceiling, kCeiling * gain);
	const auto n = static_cast<int32_t>(out.size());
	int32_t* raw = raw_view(out).data();
	const float loudest = render_sources(pointers, raw, n, false, scratch);
	limit_block(raw, n, loudest, limiter);
}

} // namespace deluge::dsp::fixed::physical
