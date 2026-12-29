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

#include "dsp/filter/filter_set.h"
#include "definitions_cxx.hpp"
#include "model/global_effectable/output_stage_gain.h"
#include "processing/engines/audio_engine.h"
#include "util/fast_divide.h"
#include <argon.hpp>
#include <array>

namespace deluge::dsp::filter {

q31_t tempRenderBuffer[SSI_TX_BUFFER_NUM_SAMPLES * 2]; // * 2 to accomodate stereo samples

[[gnu::hot]] void FilterSet::renderHPFLong(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement) {
	if (HPFOn) {
		if (passHPFOpen_) {
			passHPFOpen(startSample, endSample, false);
			return;
		}
		hpfHasRun_ = true;
		if (hpfMode_ == FilterMode::HPLADDER) {
			hpfilter.ladder.filterMono(startSample, endSample, sampleIncrement);
		}
		else if ((hpfMode_ == FilterMode::SVF_BAND) || (hpfMode_ == FilterMode::SVF_NOTCH)) {
			hpfilter.svf.filterMono(startSample, endSample, sampleIncrement);
		}
	}
}
[[gnu::hot]] void FilterSet::renderHPFLongStereo(q31_t* startSample, q31_t* endSample) {
	if (HPFOn) {
		if (passHPFOpen_) {
			passHPFOpen(startSample, endSample, true);
			return;
		}
		hpfHasRun_ = true;
		if (hpfMode_ == FilterMode::HPLADDER) {
			hpfilter.ladder.filterStereo(startSample, endSample);
		}
		else if ((hpfMode_ == FilterMode::SVF_BAND) || (hpfMode_ == FilterMode::SVF_NOTCH)) {
			hpfilter.svf.filterStereo(startSample, endSample);
		}
	}
}

[[gnu::hot]] void FilterSet::passHPFOpen(q31_t* startSample, q31_t* endSample, bool stereo) {
	// The filters' cutoff with their knob at the bottom, about 3Hz, as a share per sample
	constexpr float kOffsetRate = 2 * 3.14159265f * 3 / kSampleRate;
	constexpr size_t kLanes = Argon<int32_t>::lanes;
	constexpr int32_t kSumShift = 7; // So that the sum of a render's samples fits
	const int32_t frames = (endSample - startSample) >> (stereo ? 1 : 0);
	if (frames <= 0) {
		return;
	}

	// The offset follows the mean of each render. Every other lane is the other channel, or the same one again in mono
	Argon<int32_t> sums{0};
	q31_t* sample = startSample;
	for (; sample + kLanes <= endSample; sample += kLanes) {
		sums = sums.Add(Argon<int32_t>::Load(sample).ShiftRight<kSumShift>());
	}
	std::array<int32_t, kLanes> sum;
	sums.StoreTo(sum.data());
	for (size_t lane = 0; sample < endSample; sample++, lane++) {
		sum[lane] += *sample >> kSumShift;
	}
	auto moved = [&](q31_t offset, int32_t channelSum) {
		const float mean = static_cast<float>(channelSum) * (1 << kSumShift) / static_cast<float>(frames);
		return static_cast<q31_t>((mean - static_cast<float>(offset)) * (kOffsetRate * static_cast<float>(frames)));
	};
	const int32_t left = sum[0] + sum[2];
	const int32_t right = sum[1] + sum[3];
	const ::StereoSample move =
	    stereo ? ::StereoSample{.l = moved(hpfPassedOffset_.l, left), .r = moved(hpfPassedOffset_.r, right)}
	           : ::StereoSample::fromMono(moved(hpfPassedOffset_.l, left + right));

	// It moves so little in a render that a step per vector is smooth
	const auto half = static_cast<q31_t>(hpfPassedGain_ * (1 << 30)); // As twice that needn't fit
	const int32_t steps = (endSample - startSample + kLanes - 1) / kLanes;
	std::array<int32_t, kLanes> offset{hpfPassedOffset_.l, hpfPassedOffset_.r, hpfPassedOffset_.l, hpfPassedOffset_.r};
	const int32_t stepL = divideBySmall(move.l, steps);
	const int32_t stepR = stereo ? divideBySmall(move.r, steps) : stepL;
	const std::array<int32_t, kLanes> step{stepL, stepR, stepL, stepR};
	Argon<int32_t> offsets = Argon<int32_t>::Load(offset.data());
	const Argon<int32_t> stepBy = Argon<int32_t>::Load(step.data());
	const Argon<int32_t> halves{half};
	for (sample = startSample; sample + kLanes <= endSample; sample += kLanes) {
		offsets = offsets.Add(stepBy);
		Argon<int32_t>::Load(sample).Subtract(offsets).MultiplyFixedQMax(halves).ShiftLeft<1>().StoreTo(sample);
	}
	hpfPassedOffset_.l += move.l;
	hpfPassedOffset_.r += move.r;
	for (; sample < endSample; sample++) {
		const bool isRight = stereo && ((endSample - sample) & 1) != 0;
		*sample = multiply_32x32_rshift32(*sample - (isRight ? hpfPassedOffset_.r : hpfPassedOffset_.l), half) << 2;
	}

	const ::StereoSample last{.l = endSample[stereo ? -2 : -1], .r = endSample[-1]};
	if (hpfMode_ == FilterMode::HPLADDER) {
		hpfilter.ladder.settle(hpfPassedOffset_, last);
	}
	else {
		hpfilter.svf.settle(hpfPassedOffset_);
	}
}

[[gnu::hot]] void FilterSet::renderLPFLong(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement) {
	if (LPFOn) {
		if ((lpfMode_ == FilterMode::SVF_BAND) || (lpfMode_ == FilterMode::SVF_NOTCH)) {
			lpfilter.svf.filterMono(startSample, endSample, sampleIncrement);
		}
		else if (passLPFOpen_) {
			if (lpfGainLeftOut_) {
				lpfilter.ladder.leaveOpen(endSample, false, lpfPassedGain_);
				lpfGainLeftOut_ = false;
			}
			else {
				lpfilter.ladder.passOpen(startSample, endSample, false, lpfPassedGain_);
			}
		}
		else {
			ladderHasRun_ = true;
			lpfilter.ladder.filterMono(startSample, endSample, sampleIncrement);
		}
	}
}

[[gnu::hot]] void FilterSet::renderLPFLongStereo(q31_t* startSample, q31_t* endSample) {
	if (LPFOn) {
		if ((lpfMode_ == FilterMode::SVF_BAND) || (lpfMode_ == FilterMode::SVF_NOTCH)) {

			lpfilter.svf.filterStereo(startSample, endSample);
		}
		else if (passLPFOpen_) {
			if (lpfGainLeftOut_) {
				lpfilter.ladder.leaveOpen(endSample, true, lpfPassedGain_);
				lpfGainLeftOut_ = false;
			}
			else {
				lpfilter.ladder.passOpen(startSample, endSample, true, lpfPassedGain_);
			}
		}
		else {
			ladderHasRun_ = true;
			lpfilter.ladder.filterStereo(startSample, endSample);
		}
	}
}
[[gnu::hot]] void FilterSet::renderLong(q31_t* startSample, q31_t* endSample, int32_t numSamples,
                                        int32_t sampleIncrememt) {
	// A lowpass gate comes last, after any HPF, whatever the route: it's the voice's VCA too, run by its output loop
	// (Voice::render). So the HPF alone runs here (and renderLPFLong never sees the gate)
	if (isLPGOn()) {
		renderHPFLong(startSample, endSample, sampleIncrememt);
		return;
	}
	switch (routing_) {
	case FilterRoute::HIGH_TO_LOW:

		renderHPFLong(startSample, endSample, sampleIncrememt);
		renderLPFLong(startSample, endSample, sampleIncrememt);

		break;
	case FilterRoute::LOW_TO_HIGH:

		renderLPFLong(startSample, endSample, sampleIncrememt);
		renderHPFLong(startSample, endSample, sampleIncrememt);

		break;

	case FilterRoute::PARALLEL:
		// render one filter in the temp buffer so we can add
		// them together
		int32_t length = endSample - startSample;
		memcpy(tempRenderBuffer, startSample, length * sizeof(q31_t));

		renderHPFLong(tempRenderBuffer, tempRenderBuffer + length, sampleIncrememt);
		renderLPFLong(startSample, endSample, sampleIncrememt);

		for (int i = 0; i < length; i++) {
			startSample[i] += tempRenderBuffer[i];
		}
		break;
	}
}
// expects to receive an interleaved stereo stream
[[gnu::hot]] void FilterSet::renderLongStereo(q31_t* startSample, q31_t* endSample) {
	if (isLPGOn()) { // as renderLong
		renderHPFLongStereo(startSample, endSample);
		return;
	}
	// Do HPF, if it's on
	switch (routing_) {
	case FilterRoute::HIGH_TO_LOW:

		renderHPFLongStereo(startSample, endSample);

		renderLPFLongStereo(startSample, endSample);

		break;
	case FilterRoute::LOW_TO_HIGH:

		renderLPFLongStereo(startSample, endSample);

		renderHPFLongStereo(startSample, endSample);

		break;
	case FilterRoute::PARALLEL:
		int32_t length = endSample - startSample;

		memcpy(tempRenderBuffer, startSample, length * sizeof(q31_t));

		renderHPFLongStereo(tempRenderBuffer, tempRenderBuffer + length);

		renderLPFLongStereo(startSample, endSample);

		for (int i = 0; i < length; i++) {
			startSample[i] += tempRenderBuffer[i];
		}
		break;
	}
}

float FilterSet::leaveOutOpenLPFGain(q31_t highestLevel) {
	constexpr auto kLimit = static_cast<float>(ONE_Q31 - 255); // Short of the end by more than floats round by
	// An HPF after it would hold what it has taken in without the gain, and jump once the ladder runs
	const bool isLast = routing_ == FilterRoute::HIGH_TO_LOW || (routing_ == FilterRoute::LOW_TO_HIGH && !HPFOn);
	lpfGainLeftOut_ = isLast && lpfPassedGain_ * static_cast<float>(highestLevel) <= kLimit;
	return lpfGainLeftOut_ ? lpfPassedGain_ : 1.f;
}

int32_t FilterSet::setConfig(q31_t lpfFrequency, q31_t lpfResonance, FilterMode lpfmode, q31_t lpfMorph,
                             q31_t hpfFrequency, q31_t hpfResonance, FilterMode hpfmode, q31_t hpfMorph,
                             q31_t filterGain, FilterRoute routing, bool adjustVolumeForHPFResonance,
                             q31_t* overallOscAmplitude, bool lpfWideOpen, bool hpfWideOpen) {
	// Insanely, having changes happen in the small bytes too often causes rustling
	hpfResonance = (hpfResonance >> 21) << 21;

	ConfigArgs args{lpfFrequency,
	                lpfResonance,
	                lpfMorph,
	                hpfFrequency,
	                hpfResonance,
	                hpfMorph,
	                filterGain,
	                lpfmode,
	                hpfmode,
	                routing,
	                lpfWideOpen && !ladderHasRun_,
	                hpfWideOpen && !hpfHasRun_,
	                lpfmode == FilterMode::TRANSISTOR_24DB_DRIVE && AudioEngine::cpuDireness < 14};
	if (configValid_ && args == lastConfig_) {
		return lastFilterGain_;
	}

	passLPFOpen_ = args.lpfWideOpen;
	passHPFOpen_ = args.hpfWideOpen;
	LPFOn = lpfmode != FilterMode::OFF;
	HPFOn = hpfmode != FilterMode::OFF;
	lpfMode_ = lpfmode;
	hpfMode_ = hpfmode;
	routing_ = routing;

	if (LPFOn) {
		if ((lpfMode_ == FilterMode::SVF_BAND) || (lpfMode_ == FilterMode::SVF_NOTCH)) {
			if (SpecificFilter(lastLPFMode_).getFamily() != FilterFamily::SVF) {
				lpfilter.svf.reset(lastLPFMode_ == FilterMode::OFF);
			}
			filterGain = lpfilter.svf.configure(lpfFrequency, lpfResonance, lpfMode_, lpfMorph, filterGain);
		}
		else if (lpfMode_ == FilterMode::LPG) {
			if (SpecificFilter(lastLPFMode_).getFamily() != FilterFamily::LPG) {
				lpfilter.lpg.reset(lastLPFMode_ == FilterMode::OFF);
			}
			filterGain = lpfilter.lpg.configure(lpfFrequency, lpfResonance, lpfMode_, lpfMorph, filterGain);
		}
		else {
			if (SpecificFilter(lastLPFMode_).getFamily() != FilterFamily::LP_LADDER) {
				lpfilter.ladder.reset(lastLPFMode_ == FilterMode::OFF);
			}
			filterGain = lpfilter.ladder.configure(lpfFrequency, lpfResonance, lpfMode_, lpfMorph, filterGain);
			if (passLPFOpen_) {
				lpfPassedGain_ = lpfilter.ladder.passbandGain();
			}
		}
		lastLPFMode_ = lpfMode_;
	}
	else {
		lastLPFMode_ = FilterMode::OFF;
	}
	// This changes the overall amplitude so that, with resonance on 50%, the amplitude is the same as it was pre June
	// 2017
	filterGain = multiply_32x32_rshift32(filterGain, kFilterSetGainAdjust) << 1;

	// HPF
	if (HPFOn) {
		if (hpfMode_ == FilterMode::HPLADDER) {
			filterGain = hpfilter.ladder.configure(hpfFrequency, hpfResonance, hpfmode, hpfMorph, filterGain);
			if (lastHPFMode_ != hpfMode_) {
				hpfilter.ladder.reset(lastHPFMode_ == FilterMode::OFF);
			}
			passHPFOpen_ = passHPFOpen_ && hpfilter.ladder.isLinear();
			if (passHPFOpen_) {
				hpfPassedGain_ = hpfilter.ladder.passbandGain();
			}
		}
		// otherwise it's an SVF ((lpfmode == FilterMode::SVF_BAND) || (lpfmode == FilterMode::SVF_NOTCH))
		else {
			// invert the morph for the HPF so it goes high-band/notch-low
			filterGain =
			    hpfilter.svf.configure(hpfFrequency, hpfResonance, hpfmode, ((1 << 29) - 1) - hpfMorph, filterGain);
			if (lastHPFMode_ != hpfMode_) {
				hpfilter.svf.reset(lastHPFMode_ == FilterMode::OFF);
			}
			if (passHPFOpen_) {
				hpfPassedGain_ = hpfilter.svf.highpassGain();
			}
		}
		// Switched on during a note it fades in, so it has to run
		passHPFOpen_ = passHPFOpen_ && lastHPFMode_ != FilterMode::OFF;
		lastHPFMode_ = hpfMode_;
	}
	else {
		lastHPFMode_ = FilterMode::OFF;
	}

	lastConfig_ = args;
	lastFilterGain_ = filterGain;
	configValid_ = true;
	return filterGain;
}

} // namespace deluge::dsp::filter
