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
#include "util/fixedpoint.h"
#include <array>
#include <cstddef>

namespace deluge::dsp::filter {

class LpLadderFilter : public Filter<LpLadderFilter> {
public:
	LpLadderFilter() = default;
	// returns a compensatory gain value
	q31_t setConfig(q31_t hpfFrequency, q31_t hpfResonance, FilterMode lpfMode, q31_t lpfMorph, q31_t filterGain);
	void doFilter(q31_t* outputSample, q31_t* endSample, int32_t sampleIncrememt);
	void doFilterStereo(q31_t* startSample, q31_t* endSample);
	void resetFilter() {
		l.reset();
		r.reset();
		wobble_ = 0.f;
	}

	/// For the cold ladders (12dB and 24dB) without saturation: how much louder what's well below its cutoff comes out,
	/// at most 2. setConfig()'s filterGain makes up for it
	[[nodiscard]] float passbandGain() const;
	/// Stands in for the ladder while it's wide open: applies just that gain, and leaves the ladder settled at the last
	/// sample, so that doFilter() can take over with no fade
	void passOpen(q31_t* startSample, q31_t* endSample, bool stereo, float gain);
	/// The same for a caller that applies the gain itself later on: leaves the ladder settled, and the samples alone
	void leaveOpen(const q31_t* endSample, bool stereo, float gain);

private:
	struct LpLadderState {
		std::array<q31_t, 4> stages;
		void reset() { stages.fill(0); }
		void settle(q31_t value) { stages.fill(value); }
	};
	/// How far the cutoff moves a stage in each of the next samples, noise and all, and the noise with it
	[[nodiscard]] float nextMoveability(size_t numSamples);

	template <bool kStereo>
	void render(q31_t* sample, size_t numFrames);
	template <size_t kStages, bool kStereo>
	void renderLinear(q31_t* sample, size_t numFrames, float m);
	template <size_t kStages>
	void renderSaturatedStereo(q31_t* sample, size_t numFrames, float m);
	template <bool kSaturate, bool kOversample>
	void renderDriveStereo(q31_t* sample, size_t numFrames, float m);
	static void saturateOutput(q31_t* sample, const q31_t* end);
	/// Whether there's any resonance. With the knob at the bottom setConfig() leaves nothing of it
	[[nodiscard]] bool feedsBack() const {
		return processedResonance != 0 || divideByTotalMoveabilityAndProcessedResonance != (1 << 30);
	}
	template <size_t kStages, size_t kIncrement>
	static void renderPlain(q31_t* sample, size_t numSamples, LpLadderState& state, q31_t moves);
	template <size_t kStages>
	q31_t runLinear(q31_t input, LpLadderState& state, q31_t moves) const;
	template <size_t kStages, size_t kIncrement>
	void renderSaturated(q31_t* sample, size_t numSamples, LpLadderState& state, float m) const;
	template <bool kSaturate, bool kOversample, size_t kIncrement>
	void renderDrive(q31_t* sample, size_t numSamples, LpLadderState& state, float m) const;

	/// The coefficients below as plain factors. What goes into the first stage is
	/// inputGain() * (input - resonanceGain() * the sum of each stage's state times its feedback)
	[[nodiscard]] float inputGain() const {
		return static_cast<float>(divideByTotalMoveabilityAndProcessedResonance) * 0x1p-30f;
	}
	[[nodiscard]] float resonanceGain() const { return static_cast<float>(processedResonance) * 0x1p-29f; }
	template <size_t kStages>
	[[nodiscard]] std::array<float, kStages> feedbacks(float gain) const {
		gain *= 0x1p-30f;
		if constexpr (kStages == 4) {
			return {static_cast<float>(lpf1Feedback) * gain, static_cast<float>(lpf2Feedback) * gain,
			        static_cast<float>(lpf3Feedback) * gain, static_cast<float>(divideBy1PlusTannedFrequency) * gain};
		}
		else {
			return {static_cast<float>(lpf1Feedback) * gain, static_cast<float>(lpf2Feedback) * gain,
			        static_cast<float>(divideBy1PlusTannedFrequency) * gain};
		}
	}

	// all ladders are in this class to share the basic components
	// this differentiates between them
	FilterMode lpfMode;

	// state
	LpLadderState l;
	LpLadderState r;
	/// The noise on the cutoff, as a share of it. Both sides have the same. A reset has to clear it, as another filter
	/// may have been using this memory, and what that leaves needn't be a number
	float wobble_;

	// configuration
	q31_t processedResonance;
	q31_t divideByTotalMoveabilityAndProcessedResonance;

	// moveability is tan(f)/(1+tan(f))
	q31_t moveability;

	q31_t morph;

	// All feedbacks have 1 represented as 1073741824
	q31_t lpf1Feedback;
	q31_t lpf2Feedback;
	q31_t lpf3Feedback;

	bool doOversampling;
};
} // namespace deluge::dsp::filter
