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

#include "dsp/filter/allpass_crossover.h"
#include <array>

namespace deluge::dsp::filter {

/// 3-band crossover from cascaded first-order lowpasses: LR2 with 2 stages (12 dB/oct), LR4 with 4 (24 dB/oct).
///
/// low = LP^n(in), rest = in - low, mid = LP^n(rest), high = rest - mid, so the bands sum back to the input.
/// PHASE_COMPENSATED runs the low band through n allpasses at the high crossover too, lining its phase up with the
/// mid and high bands' (at the cost of n more filter stages).
template <int STAGES, bool PHASE_COMPENSATED>
class LinkwitzRileyCrossover {
	static_assert(STAGES == 2 || STAGES == 4, "STAGES must be 2 (LR2) or 4 (LR4)");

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

		int32x2_t low = input;
		for (auto& stage : lpLow_) {
			low = stage.doFilter(low, lowCoeff_);
		}
		const int32x2_t rest = vsub_s32(input, low);

		int32x2_t mid = rest;
		for (auto& stage : lpHigh_) {
			mid = stage.doFilter(mid, highCoeff_);
		}
		const int32x2_t high = vsub_s32(rest, mid);

		if constexpr (PHASE_COMPENSATED) {
			for (auto& stage : apComp_) {
				low = stage.doAPF(low, highCoeff_);
			}
		}
		storeBands(low, mid, high, outL, outR);
	}

	void reset() {
		for (auto* stages : {&lpLow_, &lpHigh_}) {
			for (auto& stage : *stages) {
				stage.reset();
			}
		}
		for (auto& stage : apComp_) {
			stage.reset();
		}
	}

private:
	std::array<StereoFilterComponent, STAGES> lpLow_{};
	std::array<StereoFilterComponent, STAGES> lpHigh_{};
	std::array<StereoFilterComponent, PHASE_COMPENSATED ? STAGES : 0> apComp_{};
	q31_t lowCoeff_ = crossoverCoefficient(200.0f);
	q31_t highCoeff_ = crossoverCoefficient(2000.0f);
	float lowCrossoverHz_ = 200.0f;
	float highCrossoverHz_ = 2000.0f;
};

using LR2CrossoverFull = LinkwitzRileyCrossover<2, true>;  ///< 12 dB/oct, phase compensated (6 filter stages)
using LR2CrossoverFast = LinkwitzRileyCrossover<2, false>; ///< 12 dB/oct (4 filter stages)
using LR4CrossoverFull = LinkwitzRileyCrossover<4, true>;  ///< 24 dB/oct, phase compensated (12 filter stages)
using LR4CrossoverFast = LinkwitzRileyCrossover<4, false>; ///< 24 dB/oct (8 filter stages)

} // namespace deluge::dsp::filter
