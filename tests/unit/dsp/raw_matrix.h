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

// The matrix's per-cable helpers on raw words, for the models that work in the legacy patcher's raw words: a source
// value is Q31, a depth Q30, a combination and a range Q29, a neutral read at Q31. Each is the legacy patcher's own
// arithmetic, written on the words, so the models check the module's typed arithmetic rather than share it.

#include "modulation/params/param.h"
#include "param_curve_reference.h"
#include "raw_words.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

import deluge.instruments.classic.patch;

namespace deluge::synth::test::raw_matrix {

using namespace deluge::instruments::classic::patch;

/// A source value as a cable of @p polarity from @p from reads it: aftertouch is stored unipolar, every other source
/// bipolar; Y is never converted.
[[nodiscard]] inline int32_t to_polarity(PatchSource from, CablePolarity polarity, int32_t value) {
	constexpr int32_t kHalf = std::numeric_limits<int32_t>::max() >> 1;
	if (from == PatchSource::Aftertouch) {
		if (polarity == CablePolarity::Unipolar) {
			return value;
		}
		return static_cast<int32_t>((static_cast<uint32_t>(value) - static_cast<uint32_t>(kHalf)) << 1);
	}
	if (from == PatchSource::Y || polarity == CablePolarity::Bipolar) {
		return value;
	}
	return (value / 2) + kHalf;
}

/// @p value (Q29) scaled by a depth cable's range value @p range (Q29), held to [−1, 1).
[[nodiscard]] inline int32_t apply_range(int32_t value, int32_t range) {
	const int32_t product = multiply_32x32_rshift32(value, range); // Q26
	const int32_t clamped = std::clamp(product, -(1 << 26), (1 << 26) - 1);
	return clamped << 3;
}

/// The depth a cable from @p from to param @p p applies: squared for the pitch adjusts and the delay rate, and for
/// the master pitch scaled so velocity's steps are semitones (other sources get three octaves).
[[nodiscard]] inline int32_t modified_depth(int32_t depth, PatchSource from, int32_t p) {
	namespace params = modulation::params;
	switch (p) {
	case params::LOCAL_PITCH_ADJUST:
	case params::LOCAL_OSC_A_PITCH_ADJUST:
	case params::LOCAL_OSC_B_PITCH_ADJUST:
	case params::LOCAL_DX7_PITCH_ADJUST:
	case params::LOCAL_MODULATOR_0_PITCH_ADJUST:
	case params::LOCAL_MODULATOR_1_PITCH_ADJUST:
	case params::GLOBAL_DELAY_RATE: {
		int32_t output = (depth >> 15) * (depth >> 16);
		if (depth < 0) {
			output = -output;
		}
		if (p == params::LOCAL_PITCH_ADJUST) {
			// 2/3 and 1/√2 at Q31, rounded to nearest
			const int32_t scale = from == PatchSource::Velocity ? 1431655765 : 1518500250;
			output = static_cast<int32_t>(static_cast<uint32_t>(multiply_32x32_rshift32_rounded(output, scale)) << 1);
		}
		return output;
	}
	default:
		return depth;
	}
}

/// An exponential param's final value from its combination: the release-rate table for the decays and releases, the
/// exponential of the negated combination for the attacks, the exponential otherwise.
[[nodiscard]] inline int32_t final_value_exp(int32_t neutral, int32_t combination, int32_t p) {
	namespace params = modulation::params;
	if (params::LOCAL_ENV_0_DECAY <= p && p <= params::LOCAL_ENV_3_RELEASE) {
		return multiply_32x32_rshift32(neutral, param_curve_reference::lookupReleaseRate(combination));
	}
	if (params::LOCAL_ENV_0_ATTACK <= p && p <= params::LOCAL_ENV_3_ATTACK) {
		combination =
		    combination == std::numeric_limits<int32_t>::min() ? std::numeric_limits<int32_t>::max() : -combination;
	}
	return param_curve_reference::getFinalParameterValueExp(neutral, combination);
}

/// The raw words as format @p T: a case's presets (Q31) or depths (Q30) for a matrix Block.
template <class T, std::size_t N>
[[nodiscard]] std::array<T, N> typed_words(const std::array<int32_t, N>& words) {
	std::array<T, N> out{};
	for (std::size_t i = 0; i < N; ++i) {
		out[i] = T::from_raw(words[i]);
	}
	return out;
}

/// Each param's neutral and preset reach as words, by the legacy numbering: a literal copy of the table the matrix's
/// rules replace, so the reference patcher reads no table under test.
struct ParamWords {
	int32_t neutral;
	int32_t reach;
};
inline constexpr std::array<ParamWords, modulation::params::kNumParams> kParamWords = [] {
	using namespace modulation::params;
	struct Row {
		int32_t param;
		int32_t neutral;
		int32_t reach;
	};
	constexpr Row kRows[] = {
	    {LOCAL_OSC_A_VOLUME, 134217728, 1073741824},
	    {LOCAL_OSC_B_VOLUME, 134217728, 1073741824},
	    {LOCAL_VOLUME, 134217728, 1073741824},
	    {LOCAL_NOISE_VOLUME, 134217728, 1073741824},
	    {LOCAL_MODULATOR_0_VOLUME, 33554432, 1073741824},
	    {LOCAL_MODULATOR_1_VOLUME, 33554432, 1073741824},
	    {LOCAL_FOLD, 268435450, 1073741824},
	    {LOCAL_MODULATOR_0_FEEDBACK, 5931642, 1073741824},
	    {LOCAL_MODULATOR_1_FEEDBACK, 5931642, 1073741824},
	    {LOCAL_CARRIER_0_FEEDBACK, 5931642, 1073741824},
	    {LOCAL_CARRIER_1_FEEDBACK, 5931642, 1073741824},
	    {LOCAL_LPF_RESONANCE, 268435450, 1073741824},
	    {LOCAL_HPF_RESONANCE, 268435450, 1073741824},
	    {LOCAL_ENV_0_SUSTAIN, 1073741824, 1073741824},
	    {LOCAL_ENV_1_SUSTAIN, 1073741824, 1073741824},
	    {LOCAL_ENV_2_SUSTAIN, 1073741824, 1073741824},
	    {LOCAL_ENV_3_SUSTAIN, 1073741824, 1073741824},
	    {LOCAL_LPF_MORPH, 268435450, 1073741824},
	    {LOCAL_HPF_MORPH, 268435450, 1073741824},
	    {LOCAL_OSC_A_PHASE_WIDTH, 0, 1073741824},
	    {LOCAL_OSC_B_PHASE_WIDTH, 0, 1073741824},
	    {LOCAL_OSC_A_WAVE_INDEX, 0, 1073741824},
	    {LOCAL_OSC_B_WAVE_INDEX, 0, 1073741824},
	    {LOCAL_PAN, 0, 1073741824},
	    {LOCAL_LPF_FREQ, 2000000, 751619276},
	    {LOCAL_PITCH_ADJUST, 16777216, 536870912},
	    {LOCAL_OSC_A_PITCH_ADJUST, 16777216, 536870912},
	    {LOCAL_OSC_B_PITCH_ADJUST, 16777216, 536870912},
	    {LOCAL_MODULATOR_0_PITCH_ADJUST, 16777216, 536870912},
	    {LOCAL_MODULATOR_1_PITCH_ADJUST, 16777216, 536870912},
	    {LOCAL_HPF_FREQ, 2672947, 1073741824},
	    {LOCAL_LFO_LOCAL_FREQ_1, 121739, 1073741824},
	    {LOCAL_LFO_LOCAL_FREQ_2, 121739, 1073741824},
	    {LOCAL_ENV_0_ATTACK, 4096, 805306368},
	    {LOCAL_ENV_1_ATTACK, 4096, 805306368},
	    {LOCAL_ENV_2_ATTACK, 4096, 805306368},
	    {LOCAL_ENV_3_ATTACK, 4096, 805306368},
	    {LOCAL_ENV_0_DECAY, 35840, 1073741824},
	    {LOCAL_ENV_1_DECAY, 35840, 1073741824},
	    {LOCAL_ENV_2_DECAY, 35840, 1073741824},
	    {LOCAL_ENV_3_DECAY, 35840, 1073741824},
	    {LOCAL_ENV_0_RELEASE, 71680, 1073741824},
	    {LOCAL_ENV_1_RELEASE, 71680, 1073741824},
	    {LOCAL_ENV_2_RELEASE, 71680, 1073741824},
	    {LOCAL_ENV_3_RELEASE, 71680, 1073741824},
	    {LOCAL_DX7_LEVEL, 134217728, 1073741824},
	    {LOCAL_DX7_AMP_MOD, 0, 1073741824},
	    {LOCAL_DX7_PITCH_ADJUST, 16777216, 536870912},
	    {GLOBAL_VOLUME_POST_FX, 134217728, 1073741824},
	    {GLOBAL_VOLUME_POST_REVERB_SEND, 134217728, 1073741824},
	    {GLOBAL_REVERB_AMOUNT, 134217728, 1073741824},
	    {GLOBAL_MOD_FX_DEPTH, 526133494, 1073741824},
	    {GLOBAL_DELAY_FEEDBACK, 1073741824, 1073741824},
	    {GLOBAL_DELAY_RATE, 16777216, 536870912},
	    {GLOBAL_MOD_FX_RATE, 121739, 1073741824},
	    {GLOBAL_LFO_FREQ_1, 121739, 1073741824},
	    {GLOBAL_LFO_FREQ_2, 121739, 1073741824},
	    {GLOBAL_ARP_RATE, 16777216, 1073741824},
	};
	std::array<ParamWords, kNumParams> out{};
	for (const Row& row : kRows) {
		out[row.param] = {.neutral = row.neutral, .reach = row.reach};
	}
	return out;
}();

} // namespace deluge::synth::test::raw_matrix
