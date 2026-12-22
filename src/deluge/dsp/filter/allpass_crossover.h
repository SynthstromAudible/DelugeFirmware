/*
 * Copyright © 2024-2025 Owlet Records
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
 *
 * --- Additional terms under GNU GPL version 3 section 7 ---
 * This file requires preservation of the above copyright notice and author attribution
 * in all copies or substantial portions of this file.
 */

#pragma once

#include "definitions_cxx.hpp"
#include "dsp/fast_math.h"
#include "dsp/filter/stereo_filter_component.h"
#include "util/fixedpoint.h"
#include <algorithm>
#include <array>
#include <numbers>

namespace deluge::dsp::filter {

/// The three bands a crossover splits a sample into
struct CrossoverBands {
	q31_t low;
	q31_t mid;
	q31_t high;
};

/// The coefficient for a first-order section at freqHz: tan(pi fc / fs) / (1 + tan(pi fc / fs))
[[nodiscard]] inline q31_t crossoverCoefficient(float freqHz) {
	const float fc = std::clamp(freqHz / static_cast<float>(kSampleRate), 0.001f, 0.49f);
	const float wc = fastTan(std::numbers::pi_v<float> * fc);
	return static_cast<q31_t>(wc / (1.0f + wc) * ONE_Q31f);
}

/// Loads a stereo sample pair into the two lanes of a vector
[[gnu::always_inline]] inline int32x2_t loadPair(q31_t l, q31_t r) {
	const std::array<int32_t, 2> pair{l, r};
	return vld1_s32(pair.data());
}

/// Writes the lanes of the three bands out as a left and a right sample's
[[gnu::always_inline]] inline void storeBands(int32x2_t low, int32x2_t mid, int32x2_t high, CrossoverBands& outL,
                                              CrossoverBands& outR) {
	outL = {.low = vget_lane_s32(low, 0), .mid = vget_lane_s32(mid, 0), .high = vget_lane_s32(high, 0)};
	outR = {.low = vget_lane_s32(low, 1), .mid = vget_lane_s32(mid, 1), .high = vget_lane_s32(high, 1)};
}

/// Allpass subtraction ("complementary allpass") crossover, 3 bands.
///
/// low = (in + AP(in)) / 2, rest = (in - AP(in)) / 2, then rest splits the same way into mid and high. With ORDER 1
/// this is a 6 dB/oct crossover whose bands sum back to the input (to within rounding): low + mid + high = in.
/// Higher orders don't make a proper crossover, but DOTT keeps 2 ("Quirky") and 3 ("Weird") for their sound.
template <int ORDER>
class AllpassCrossover {
	static_assert(ORDER >= 1 && ORDER <= 3, "ORDER must be 1-3");

public:
	void setLowCrossover(float freqHz) {
		lowCrossoverHz_ = freqHz;
		lowCoeff_ = crossoverCoefficient(freqHz);
	}

	void setHighCrossover(float freqHz) {
		highCrossoverHz_ = freqHz;
		highCoeff_ = crossoverCoefficient(freqHz);
	}

	[[nodiscard]] float getLowCrossoverHz() const { return lowCrossoverHz_; }
	[[nodiscard]] float getHighCrossoverHz() const { return highCrossoverHz_; }

	[[gnu::always_inline]] void processStereo(q31_t inputL, q31_t inputR, CrossoverBands& outL, CrossoverBands& outR) {
		const int32x2_t input = loadPair(inputL, inputR);

		int32x2_t ap_low = input;
		for (int i = 0; i < ORDER; ++i) {
			ap_low = apLow_[i].doAPF(ap_low, lowCoeff_);
		}
		const int32x2_t low = vhadd_s32(input, ap_low);
		const int32x2_t rest = vhsub_s32(input, ap_low);

		int32x2_t ap_high = rest;
		for (int i = 0; i < ORDER; ++i) {
			ap_high = apHigh_[i].doAPF(ap_high, highCoeff_);
		}
		storeBands(low, vhadd_s32(rest, ap_high), vhsub_s32(rest, ap_high), outL, outR);
	}

	void reset() {
		for (int i = 0; i < ORDER; ++i) {
			apLow_[i].reset();
			apHigh_[i].reset();
		}
	}

private:
	std::array<StereoFilterComponent, ORDER> apLow_{};
	std::array<StereoFilterComponent, ORDER> apHigh_{};
	q31_t lowCoeff_ = crossoverCoefficient(200.0f);
	q31_t highCoeff_ = crossoverCoefficient(2000.0f);
	float lowCrossoverHz_ = 200.0f;
	float highCrossoverHz_ = 2000.0f;
};

using AllpassCrossoverLR1 = AllpassCrossover<1>; ///< 6 dB/oct, reconstructs exactly
using AllpassCrossoverLR2 = AllpassCrossover<2>; ///< "Quirky"
using AllpassCrossoverLR3 = AllpassCrossover<3>; ///< "Weird"

/// A 2- or 3-stage allpass crossover whose later stages' coefficients are blended towards the other crossover's.
/// With twist 0 it's AllpassCrossover<STAGES>; with twist 1 the last stage uses the other crossover's coefficient,
/// smearing phase unevenly between the bands. 2 stages is DOTT's "Twisted", 3 its "Twist3".
template <int STAGES>
class TwistedAllpassCrossover {
	static_assert(STAGES == 2 || STAGES == 3, "STAGES must be 2 or 3");

public:
	TwistedAllpassCrossover() { updateCoeffs(); }

	void setLowCrossover(float freqHz) {
		lowCrossoverHz_ = freqHz;
		updateCoeffs();
	}

	void setHighCrossover(float freqHz) {
		highCrossoverHz_ = freqHz;
		updateCoeffs();
	}

	/// 0 = untwisted, 1 = fully twisted
	void setTwist(float twist) {
		twist_ = std::clamp(twist, 0.0f, 1.0f);
		updateCoeffs();
	}

	[[nodiscard]] float getTwist() const { return twist_; }
	[[nodiscard]] float getLowCrossoverHz() const { return lowCrossoverHz_; }
	[[nodiscard]] float getHighCrossoverHz() const { return highCrossoverHz_; }

	[[gnu::always_inline]] void processStereo(q31_t inputL, q31_t inputR, CrossoverBands& outL, CrossoverBands& outR) {
		const int32x2_t input = loadPair(inputL, inputR);

		int32x2_t ap_low = input;
		for (int i = 0; i < STAGES; ++i) {
			ap_low = apLow_[i].doAPF(ap_low, lowCoeffs_[i]);
		}
		const int32x2_t low = vhadd_s32(input, ap_low);
		const int32x2_t rest = vhsub_s32(input, ap_low);

		int32x2_t ap_high = rest;
		for (int i = 0; i < STAGES; ++i) {
			ap_high = apHigh_[i].doAPF(ap_high, highCoeffs_[i]);
		}
		storeBands(low, vhadd_s32(rest, ap_high), vhsub_s32(rest, ap_high), outL, outR);
	}

	void reset() {
		for (int i = 0; i < STAGES; ++i) {
			apLow_[i].reset();
			apHigh_[i].reset();
		}
	}

private:
	/// Stage i's blend towards the other crossover: 0 for the first, the full twist for the last, and for 3 stages,
	/// half of it for the middle one
	void updateCoeffs() {
		const q31_t low = crossoverCoefficient(lowCrossoverHz_);
		const q31_t high = crossoverCoefficient(highCrossoverHz_);
		lowCoeffs_[0] = low;
		highCoeffs_[0] = high;
		const auto low_f = static_cast<float>(low);
		const auto high_f = static_cast<float>(high);
		for (int i = 1; i < STAGES; ++i) {
			const float blend = twist_ * static_cast<float>(i) / static_cast<float>(STAGES - 1);
			lowCoeffs_[i] = static_cast<q31_t>(low_f + ((high_f - low_f) * blend));
			highCoeffs_[i] = static_cast<q31_t>(high_f + ((low_f - high_f) * blend));
		}
	}

	std::array<StereoFilterComponent, STAGES> apLow_{};
	std::array<StereoFilterComponent, STAGES> apHigh_{};
	std::array<q31_t, STAGES> lowCoeffs_{};
	std::array<q31_t, STAGES> highCoeffs_{};
	float twist_ = 1.0f;
	float lowCrossoverHz_ = 200.0f;
	float highCrossoverHz_ = 2000.0f;
};

using AllpassCrossoverTwisted = TwistedAllpassCrossover<2>;
using AllpassCrossoverTwist3 = TwistedAllpassCrossover<3>;

} // namespace deluge::dsp::filter
