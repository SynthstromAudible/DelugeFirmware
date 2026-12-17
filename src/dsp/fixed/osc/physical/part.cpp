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
#include "dsp/fixed/osc/physical/modal.h"
#include "dsp/fixed/osc/physical/string.h"
#include <algorithm>
#include <argon.hpp>

namespace deluge::dsp::fixed::physical {
// Named rather than anonymous: the DSP library is a unity build
namespace physical_part_internal {

/// A resonator with nothing coming in has died away once its level (ResonatorState::level) is 90 dB below how loud it
/// was struck, or below −110 dBFS
constexpr float kQuietBelowStruck = 3.16e-5f;
constexpr float kQuietFloor = 3.16e-6f;

/// A resonator's level moved on by a block whose loudest sample was @p loudest, and whether it's now quiet
[[gnu::always_inline]] inline void measure(ResonatorState& resonator, float loudest, bool excited) {
	resonator.level = std::max(loudest, resonator.level * (15.f / 16.f));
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
ExciterCoeffs exciter_coeffs(Exciter type, const BlockParams& params, uint32_t increment) {
	const float timbre = std::clamp(params.timbre.end, -1.f, 1.f);
	const float hard = (timbre + 1.f) * 0.5f; // 0 to 1
	ExciterCoeffs coeffs{.type = type, .length = 0, .step = 0.f, .threshold = 0xFFFFFFFFu, .pole = 0.f, .level = 1.f};
	// The lowpass's pole for a cutoff of 2^(3 + 3·colour) harmonics of the note: e^(−2π·fc/fs)
	const float colour = std::clamp(params.colour.end, -1.f, 1.f);
	const float harmonics = exp2_lane(3.f + (3.f * colour));
	const float cutoff = harmonics * static_cast<float>(increment) * (1.f / 4294967296.f); // over the sample rate
	coeffs.pole = exp2_lane(std::min(cutoff, 1.f) * (-6.28318531f * 1.44269504f));
	// White noise comes out of the lowpass at √((1 − pole) / (1 + pole)) of its RMS: made up (to at most 16 times),
	// so colour changes how bright noise is and not how loud
	const Argon<float> pole{coeffs.pole};
	const Argon<float> power = (Argon<float>{1.f} - pole) * neon::reciprocal<1>(Argon<float>{1.f} + pole);
	Argon<float> makeup = neon::reciprocal_sqrt<1>(power.Max(Argon<float>{1.f / 256.f}));
	switch (type) {
	case Exciter::STRIKE: {
		// 400 samples (9 ms, a felt mallet) down to 2 (a click)
		// No longer than the note's period: longer, it's mostly a push, which a string piles up past full scale
		const float octaves = 7.64385619f * (1.f - hard);
		const float length = Argon<float>{exp2_lane(octaves + 1.f)}
		                         .Min(Argon<float>{period_of(increment)})
		                         .Max(Argon<float>{2.f})
		                         .GetLane<0>();
		coeffs.length = static_cast<uint32_t>(length);
		coeffs.step = 1.f / length;
		coeffs.bandwidth = 2.f * period_of(increment) * neon::reciprocal<2>(Argon<float>{length}).GetLane<0>();
		// Taller the shorter it is, as √(28 / length) (at most 2), so it's about as loud at either end: a string
		// takes a pulse's height, the modes its area
		coeffs.level =
		    (neon::reciprocal_sqrt<1>(Argon<float>{length}) * 5.29150262f).Min(Argon<float>{2.f}).GetLane<0>();
		break;
	}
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
	if (type != Exciter::STRIKE) {
		coeffs.bandwidth = harmonics; // the colour lowpass's corner
	}
	return coeffs;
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

/// A source into @p out, adding to it if @p add. Returns whether it wrote anything
bool render_source(int32_t* out, int32_t n, const SourceSetup& setup, bool add, Scratch& scratch) {
	SourceState& state = *setup.state;
	float* excitation = scratch.excitation.data();
	bool excited = false;
	float bandwidth = 0.f; // the exciter's, if there is one this block
	const bool over = setup.exciter != Exciter::NOISE && state.exciter.position == ExciterState::kOver;
	if (!setup.gain.is_zero() && !over) {
		const ExciterCoeffs coeffs = exciter_coeffs(setup.exciter, setup.exciter_params, setup.increment);
		bandwidth = coeffs.bandwidth;
		constexpr float kQ31 = 1.f / 2147483648.f;
		excited =
		    render_exciter(coeffs, (setup.gain.start + setup.gain.end) * (0.5f * kQ31), n, state.exciter, excitation);
	}
	ResonatorState& resonator = state.resonator;
	if (!excited && resonator.quiet) {
		return false; // nothing coming in, nothing left ringing
	}
	const BlockParams& params = setup.resonator_params;
	switch (setup.resonator) {
	case Resonator::OFF:
		if (!excited) {
			return false;
		}
		add ? write_excitation<true>(out, n, excitation) : write_excitation<false>(out, n, excitation);
		return true;
	case Resonator::STRING: {
		if (setup.line == nullptr) {
			return false;
		}
		const uint32_t increment = analog::ratio_increment(setup.increment, params.timbre.end);
		// Its taps kept off what the comb's kept, till it's written over it (state.h's kCombClearPeriod)
		const Argon<float> clear{static_cast<float>(kCombClearPeriod - 1 + resonator.since_comb)};
		const float period = Argon<float>{period_of(increment)}.Min(clear).GetLane<0>();
		const StringCoeffs coeffs = string_coeffs(period, params.colour.end, params.shape.end);
		// Struck or plucked along its length: what goes in combed, the excitation and the DC its area's taken back out
		// with (string.h's cancel_dc()) both, so the comb takes the same harmonics out of each. That goes on while
		// either's still coming in, and for the comb's delay after, so its copy goes in whole: a strike can be over
		// long before it's due
		const float position = strike_position(setup.exciter_params.shape.end);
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
			comb_excitation(excitation, n, delay, resonator.comb_scale, setup.line, resonator);
			resonator.comb_left = feeding ? delay : resonator.comb_left - std::min<uint32_t>(resonator.comb_left, n);
		}
		else {
			resonator.comb_primed = false;
			resonator.comb_left = 0;
		}
		resonator.since_comb =
		    combed ? 0 : std::min<uint32_t>(resonator.since_comb + static_cast<uint32_t>(n), kStringLength);
		const bool input = excited || combed;
		float loudest = 0.f;
		with_flags(input, add, [&]<bool kInput, bool kAdd>() {
			loudest =
			    coeffs.period >= kMinWideStringPeriod
			        ? render_string<kInput, kAdd, true>(out, n, excitation, coeffs, setup.line, resonator, !combed)
			        : render_string<kInput, kAdd, false>(out, n, excitation, coeffs, setup.line, resonator, !combed);
		});
		measure(resonator, loudest, input);
		return true;
	}
	case Resonator::BAR:
	case Resonator::BELL:
	case Resonator::DRUM: {
		const uint32_t increment = analog::ratio_increment(setup.increment, params.timbre.end);
		const ModalCoeffs coeffs = modal_coeffs(setup.resonator, increment, params.colour.end, params.shape.end,
		                                        strike_position(setup.exciter_params.shape.end), bandwidth);
		float loudest = 0.f;
		with_flags(excited, add, [&]<bool kInput, bool kAdd>() {
			loudest = render_modal<kInput, kAdd>(out, n, excitation, coeffs, resonator);
		});
		measure(resonator, loudest, excited);
		return true;
	}
	}
	return false;
}

} // namespace physical_part_internal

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
