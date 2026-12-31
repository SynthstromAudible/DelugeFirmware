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

#pragma once

#include "dsp/filter/filter.h"
#include "dsp/stereo_sample.h"
#include "util/fixedpoint.h"

namespace deluge::dsp::filter {

class SVFilter : public Filter<SVFilter> {
public:
	SVFilter() = default;
	// returns a compensatory gain value
	q31_t setConfig(q31_t hpfFrequency, q31_t hpfResonance, FilterMode lpfMode, q31_t lpfMorph, q31_t filterGain);
	void doFilter(q31_t* startSample, q31_t* endSample, int32_t sampleIncrememt);
	void doFilterStereo(q31_t* startSample, q31_t* endSample);
	void resetFilter() {
		l = (SVFState){0, 0};
		r = (SVFState){0, 0};
	}

	/// How much louder what's well above the cutoff comes out as a highpass (see svf.cpp)
	[[nodiscard]] float highpassGain() const {
		return 6 * (static_cast<float>(in) * 0x1p-32f) * (static_cast<float>(c_high) * 0x1p-32f);
	}
	/// Leaves the filter about as it would be, had it been running with its cutoff at the bottom: `offset` is what the
	/// input is off centre by
	void settle(::StereoSample offset) {
		l = SVFState{.low = multiply_32x32_rshift32(in, offset.l), .band = 0};
		r = SVFState{.low = multiply_32x32_rshift32(in, offset.r), .band = 0};
		dryFade = 0;
	}

	/// What the output is mixed from. It's never all three: setConfig() fades from one to the next. With the morph at 0
	/// it's only the low in the LPF slot, and as good as only the high in the HPF slot
	enum class Output { LOW, HIGH, LOW_AND_HIGH, LOW_AND_BAND, HIGH_AND_BAND };
	[[nodiscard]] Output output() const {
		constexpr q31_t kInaudible = 1 << 11; // -120dB
		if (c_band >= kInaudible) {
			return c_high == 0 ? Output::LOW_AND_BAND : Output::HIGH_AND_BAND;
		}
		return c_high < kInaudible ? Output::LOW : c_low < kInaudible ? Output::HIGH : Output::LOW_AND_HIGH;
	}

private:
	struct SVFState {
		q31_t low;
		q31_t band; // 32 times too loud, as the tanh table gives it
	};
	struct Coeffs;
	template <Output kOutput>
	struct Channel;
	template <Output kOutput, bool kStereo>
	void render(q31_t* sample, q31_t* end, int32_t increment, const Coeffs& coeffs);
	SVFState l;
	SVFState r;

	q31_t q;
	q31_t in;
	q31_t c_low;
	q31_t c_band;
	q31_t c_notch;
	q31_t c_high;
	bool band_mode;
};
} // namespace deluge::dsp::filter
