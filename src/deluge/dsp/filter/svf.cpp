/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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
#include "dsp/filter/svf.h"
#include "dsp/filter/ladder_components.h"

namespace deluge::dsp::filter {
// How the filter runs
//
// A sample is two of these steps, with u the scaled input, k the cutoff and q the damping:
//   low += k * band,  high = u - low - q * band,  band = tanh(band + k * high)
// Straight down, each step's tanh waits for the band to get through low and high first. When the output has no high in
// it, that's put into the band's sum, which then only waits for one multiply:
//   band = tanh((1 - k * k - k * q) * band + k * (u - low)), with the low from before
// With the high in the output that would take more multiplies than it saves waiting, so that goes straight down.
struct SVFilter::Coeffs {
	// The band's kept as the tanh table gives it, 32 times too loud, and the sum that goes into the tanh at a 32nd
	static constexpr float kBand = 0x1p32f / 32;
	static constexpr float kSum = 0x1p32f / 32;
	// The output's added up at an eighth. It's 1.5 times the average of two steps, to match the ladders
	static constexpr float kOut = 0x1p32f / 8 * 1.5f;

	q31_t input;
	q31_t lowFromBand;
	q31_t highFromBand;
	q31_t sumFromHigh; // Or from what high is without the band
	q31_t sumFromBand; // Including by way of low and high
	q31_t outFromLow;
	q31_t outFromBand;
	q31_t outFromHigh;

	explicit Coeffs(const SVFilter& f) {
		const float k = static_cast<float>(f.fc) * 0x1p-31f;
		const float damping = static_cast<float>(f.q) * 0x1p-31f;
		input = f.in;
		lowFromBand = toFixed(k, kBand);
		highFromBand = toFixed(-damping, kBand);
		sumFromHigh = toFixed(k, kSum);
		sumFromBand = toFixed(1.f - k * (k + damping), kBand / 32);
		outFromLow = toFixed(static_cast<float>(f.c_low) * 0x1p-31f, kOut);
		outFromBand = toFixed(static_cast<float>(f.c_band) * 0x1p-31f, kOut);
		outFromHigh = toFixed(static_cast<float>(f.c_high) * 0x1p-31f, kOut);
	}
};

/// One channel
template <SVFilter::Output kOutput>
struct SVFilter::Channel {
	static constexpr bool kHasHigh = kOutput != Output::LOW && kOutput != Output::LOW_AND_BAND;
	q31_t low;
	q31_t band;
	q31_t u = 0;
	q31_t high = 0;
	q31_t sum = 0;
	TanhFromLines<> saturated{};
	q31_t firstLow = 0;
	q31_t firstBand = 0;
	q31_t firstHigh = 0;

	/// The five parts of a step, the first of which can go before the last of the one before. In stereo, each part's
	/// done on both channels before the next one
	template <int kPart>
	[[gnu::always_inline]] void step(const Coeffs& c, const int32_t* lines) {
		if constexpr (kPart == 3) {
			// Less the 1 that the lines add: the band goes round and round through here, so with the cutoff near 0 that
			// would build up to an offset
			saturated = {lines, sum - 1};
		}
		else if constexpr (kPart == 4) {
			band = saturated;
		}
		else if constexpr (kHasHigh) {
			if constexpr (kPart == 0) {
				low = multiply_accumulate_32x32_rshift32_rounded(low, band, c.lowFromBand);
			}
			else if constexpr (kPart == 1) {
				high = multiply_accumulate_32x32_rshift32_rounded(u - low, band, c.highFromBand);
			}
			else {
				sum = multiply_accumulate_32x32_rshift32_rounded(band >> 10, high, c.sumFromHigh);
			}
		}
		else {
			if constexpr (kPart == 0) {
				sum = multiply_32x32_rshift32_rounded(u - low, c.sumFromHigh);
			}
			else if constexpr (kPart == 1) {
				sum = multiply_accumulate_32x32_rshift32_rounded(sum, band, c.sumFromBand);
			}
			else {
				low = multiply_accumulate_32x32_rshift32_rounded(low, band, c.lowFromBand);
			}
		}
	}
	[[gnu::always_inline]] void start(q31_t input, const Coeffs& c) { u = multiply_32x32_rshift32(input, c.input); }
	[[gnu::always_inline]] void between() {
		firstLow = low;
		firstHigh = high;
		firstBand = band;
	}
	[[gnu::always_inline]] q31_t output(const Coeffs& c) const {
		q31_t out;
		if constexpr (kHasHigh) {
			out = multiply_32x32_rshift32_rounded(firstHigh + high, c.outFromHigh);
		}
		else {
			out = multiply_32x32_rshift32_rounded(firstLow + low, c.outFromLow);
		}
		if constexpr (kOutput == Output::LOW_AND_HIGH) {
			out = multiply_accumulate_32x32_rshift32_rounded(out, firstLow + low, c.outFromLow);
		}
		if constexpr (kOutput == Output::LOW_AND_BAND || kOutput == Output::HIGH_AND_BAND) {
			// The second band goes out as it was before its tanh
			out = multiply_accumulate_32x32_rshift32_rounded(out, (firstBand >> 5) + (sum << 5), c.outFromBand);
		}
		return out << 3;
	}
};

[[gnu::hot]] void SVFilter::doFilter(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement) {
	const Coeffs c{*this};
	switch (output()) {
	case Output::LOW:
		return render<Output::LOW, false>(startSample, endSample, sampleIncrement, c);
	case Output::HIGH:
		return render<Output::HIGH, false>(startSample, endSample, sampleIncrement, c);
	case Output::LOW_AND_HIGH:
		return render<Output::LOW_AND_HIGH, false>(startSample, endSample, sampleIncrement, c);
	case Output::LOW_AND_BAND:
		return render<Output::LOW_AND_BAND, false>(startSample, endSample, sampleIncrement, c);
	case Output::HIGH_AND_BAND:
		return render<Output::HIGH_AND_BAND, false>(startSample, endSample, sampleIncrement, c);
	}
}
[[gnu::hot]] void SVFilter::doFilterStereo(q31_t* startSample, q31_t* endSample) {
	const Coeffs c{*this};
	switch (output()) {
	case Output::LOW:
		return render<Output::LOW, true>(startSample, endSample, 2, c);
	case Output::HIGH:
		return render<Output::HIGH, true>(startSample, endSample, 2, c);
	case Output::LOW_AND_HIGH:
		return render<Output::LOW_AND_HIGH, true>(startSample, endSample, 2, c);
	case Output::LOW_AND_BAND:
		return render<Output::LOW_AND_BAND, true>(startSample, endSample, 2, c);
	case Output::HIGH_AND_BAND:
		return render<Output::HIGH_AND_BAND, true>(startSample, endSample, 2, c);
	}
}

template <SVFilter::Output kOutput, bool kStereo>
[[gnu::noinline, FILTER_NO_REORDER]] void SVFilter::render(q31_t* sample, q31_t* end, int32_t increment,
                                                           const Coeffs& coeffs) {
	const Coeffs c = coeffs; // A copy, as storing a sample could otherwise be changing it
	const int32_t* const lines = tanhLines();
	Channel<kOutput> left{l.low, l.band};
	Channel<kOutput> right{r.low, r.band};
	auto both = [&](auto part) __attribute__((always_inline)) {
		part(left);
		if constexpr (kStereo) {
			part(right);
		}
	};
	auto run = [&]<int... kParts>() __attribute__((always_inline)) {
		(both([&](auto& channel) __attribute__((always_inline)) { channel.template step<kParts>(c, lines); }), ...);
	};
	auto start = [&](const q31_t* from) __attribute__((always_inline)) {
		left.start(from[0], c);
		if constexpr (kStereo) {
			right.start(from[1], c);
		}
	};
	/// Both steps of a sample, the first part of the first having been done, and the first part of the next one's
	auto runSample = [&]<bool kLast>() __attribute__((always_inline)) {
		constexpr bool kHasHigh = Channel<kOutput>::kHasHigh;
		run.template operator()<1, 2, 3>();
		if constexpr (kHasHigh) {
			run.template operator()<4>();
			both([](auto& channel) __attribute__((always_inline)) { channel.between(); });
			run.template operator()<0, 1, 2, 3>();
		}
		else {
			// The second step's first part doesn't need the first one's band
			both([](auto& channel) __attribute__((always_inline)) { channel.firstLow = channel.low; });
			run.template operator()<0, 4>();
			both([](auto& channel) __attribute__((always_inline)) { channel.firstBand = channel.band; });
			run.template operator()<1, 2, 3>();
		}
		if constexpr (!kLast) {
			start(sample + increment);
		}
		run.template operator()<4>();
		const q31_t onLeft = left.output(c);
		const q31_t onRight = kStereo ? right.output(c) : 0;
		if constexpr (!kLast) {
			run.template operator()<0>();
		}
		sample[0] = onLeft;
		if constexpr (kStereo) {
			sample[1] = onRight;
		}
	};
	if (sample >= end) {
		return;
	}
	start(sample);
	run.template operator()<0>();
	for (; sample + increment < end; sample += increment) {
		runSample.template operator()<false>();
	}
	runSample.template operator()<true>();
	if constexpr (kStereo) {
		r = {right.low, right.band};
	}
	l = {left.low, left.band};
}

q31_t SVFilter::setConfig(q31_t freq, q31_t res, FilterMode lpfMode, q31_t lpfMorph, q31_t filterGain) {
	curveFrequency(freq);
	// multiply by 1.25 to loosely correct for equivalency to ladders
	// Caused by the actual svf cutoff being sin inverse of this fc
	constexpr q31_t POINT_25 = ONE_Q31 * 0.25;
	fc = fc + multiply_32x32_rshift32(fc, POINT_25);

	band_mode = (lpfMode == FilterMode::SVF_BAND);
	// raw resonance is 0 - 536870896 (2^28ish, don't know where it comes from)
	// Multiply by 4 to bring it to the q31 0-1 range
	q = (ONE_Q31 - 4 * (res));
	in = (q >> 1) + (ONE_Q31 >> 1);
	// squared q is a better match for the ladders
	// also the input scale needs to be sqrt(q) for the level compensation to work so it's a win win
	q = multiply_32x32_rshift32_rounded(q, q) << 1;

	// note - the if statements are to avoid overflow issues
	// do not remove
	constexpr q31_t ONE_HALF = ONE_Q31 >> 1;
	if (band_mode) {
		if (lpfMorph > (ONE_HALF)) {
			lpfMorph = 2 * (lpfMorph - (ONE_HALF));
			c_low = 0;
			c_band = ONE_Q31 - lpfMorph;
			c_high = lpfMorph;
		}
		else {
			lpfMorph = 2 * lpfMorph;
			c_low = ONE_Q31 - lpfMorph;
			c_band = lpfMorph;
			c_high = 0;
		}
	}
	else {
		c_low = ONE_Q31 - lpfMorph;
		c_high = lpfMorph;
		c_band = 0;
	}
	return filterGain;
}

} // namespace deluge::dsp::filter
