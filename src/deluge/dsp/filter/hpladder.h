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
#include "dsp/filter/ladder_components.h"
#include "dsp/stereo_sample.h"
#include "util/fixedpoint.h"

namespace deluge::dsp::filter {

class HpLadderFilter : public Filter<HpLadderFilter> {
public:
	HpLadderFilter() = default;
	// returns a compensatory gain value
	q31_t setConfig(q31_t hpfFrequency, q31_t hpfResonance, FilterMode lpfMode, q31_t lpfMorph, q31_t filterGain);
	void doFilter(q31_t* startSample, q31_t* endSample, int32_t sampleIncrememt);
	void doFilterStereo(q31_t* startSample, q31_t* endSample);
	void resetFilter() {
		l.reset();
		r.reset();
	}

	/// Whether there's little enough resonance that nothing saturates
	[[nodiscard]] bool isLinear() const { return hpfProcessedResonance <= kSaturatesAbove; }
	/// How much louder what's well above the cutoff comes out, without saturation
	[[nodiscard]] float passbandGain() const {
		return static_cast<float>(divideByTotalMoveability) * static_cast<float>(hpfDivideByProcessedResonance)
		       * 0x1p-52f;
	}
	/// Leaves the ladder about as it would be, had it been running with its cutoff at the bottom: `offset` is what the
	/// input is off centre by, `output` the last sample that came out
	void settle(::StereoSample offset, ::StereoSample output);

private:
	static constexpr q31_t kSaturatesAbove = 750000000;
	struct HPLadderState {
		BasicFilterComponent hpfHPF1;
		BasicFilterComponent hpfLPF1;
		BasicFilterComponent hpfHPF3;
		BasicFilterComponent dcBlocker; // only run with FM (morph)
		uint32_t hpfLastWorkingValue;
		void reset() {
			hpfHPF1.reset();
			hpfLPF1.reset();
			hpfHPF3.reset();
			dcBlocker.reset();
		}
	};
	// Per-buffer copy of the coefficients. The loops work on locals so stores to the q31_t sample buffer can't force
	// the compiler to reload the q31_t members and store the state back every sample.
	struct Coeffs {
		q31_t fc;
		q31_t morph;
		q31_t hpfHPF3Feedback;
		q31_t hpfLPF1Feedback;
		q31_t divideByTotalMoveability;
		q31_t hpfDivideByProcessedResonance;
	};
	[[gnu::always_inline]] Coeffs getCoeffs() const {
		return Coeffs{
		    fc, morph_, hpfHPF3Feedback, hpfLPF1Feedback, divideByTotalMoveability, hpfDivideByProcessedResonance};
	}
	// kSaturation: 0 none, 1 tanh, 2 antialiased tanh, going by hpfProcessedResonance
	template <int kSaturation>
	[[gnu::always_inline]] static inline q31_t doFMSample(q31_t input, HPLadderState& state, const Coeffs& c);
	template <bool kStereo>
	void render(q31_t* sample, size_t numFrames);
	template <bool kStereo>
	void renderLinear(q31_t* sample, size_t numFrames);
	template <int kSaturation>
	struct Saturated;
	template <int kSaturation, bool kStereo>
	void renderSaturated(q31_t* sample, size_t numFrames);
	template <int kSaturation, bool kStereo>
	void renderFM(q31_t* sample, size_t numFrames);
	void rememberOutput(HPLadderState& state, q31_t output) const;

	/// The coefficients below as plain factors: on what goes into the saturation, and on the two states fed back
	[[nodiscard]] float driveGain() const { return static_cast<float>(divideByTotalMoveability) * 0x1p-27f; }
	[[nodiscard]] float hpf3Gain() const { return static_cast<float>(hpfHPF3Feedback) * 0x1p-30f; }
	[[nodiscard]] float lpf1Gain() const { return static_cast<float>(hpfLPF1Feedback) * 0x1p-30f; }

	bool hpfDoingAntialiasingNow;
	int32_t hpfDivideByTotalMoveabilityLastTime;
	int32_t hpfDivideByProcessedResonanceLastTime;

	// All feedbacks have 1 represented as 1073741824
	q31_t hpfLPF1Feedback;
	q31_t hpfHPF3Feedback;

	q31_t hpfProcessedResonance; // 1 represented as 1073741824
	bool hpfDoAntialiasing;
	q31_t hpfDivideByProcessedResonance;

	q31_t divideByTotalMoveability; // 1 represented as 268435456

	q31_t alteredHpfMomentumMultiplier;
	q31_t thisHpfResonance;
	q31_t morph_;
	HPLadderState l;
	HPLadderState r;
};
} // namespace deluge::dsp::filter
