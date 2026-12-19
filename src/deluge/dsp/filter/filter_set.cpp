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

namespace deluge::dsp::filter {

q31_t tempRenderBuffer[SSI_TX_BUFFER_NUM_SAMPLES * 2]; // * 2 to accomodate stereo samples

[[gnu::hot]] void FilterSet::renderHPFLong(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement) {
	if (HPFOn) {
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
		if (hpfMode_ == FilterMode::HPLADDER) {
			hpfilter.ladder.filterStereo(startSample, endSample);
		}
		else if ((hpfMode_ == FilterMode::SVF_BAND) || (hpfMode_ == FilterMode::SVF_NOTCH)) {
			hpfilter.svf.filterStereo(startSample, endSample);
		}
	}
}

[[gnu::hot]] void FilterSet::renderLPFLong(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement) {
	if (LPFOn) {
		if ((lpfMode_ == FilterMode::SVF_BAND) || (lpfMode_ == FilterMode::SVF_NOTCH)) {
			lpfilter.svf.filterMono(startSample, endSample, sampleIncrement);
		}
		else if ((lpfMode_ == FilterMode::SID_6581) || (lpfMode_ == FilterMode::SID_8580)) {
			lpfilter.sid.filterMono(startSample, endSample, sampleIncrement);
		}
		else {
			lpfilter.ladder.filterMono(startSample, endSample, sampleIncrement);
		}
	}
}

[[gnu::hot]] void FilterSet::renderLPFLongStereo(q31_t* startSample, q31_t* endSample) {
	if (LPFOn) {
		if ((lpfMode_ == FilterMode::SVF_BAND) || (lpfMode_ == FilterMode::SVF_NOTCH)) {

			lpfilter.svf.filterStereo(startSample, endSample);
		}
		else if ((lpfMode_ == FilterMode::SID_6581) || (lpfMode_ == FilterMode::SID_8580)) {
			lpfilter.sid.filterStereo(startSample, endSample);
		}
		else {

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

int32_t FilterSet::setConfig(q31_t lpfFrequency, q31_t lpfResonance, FilterMode lpfmode, q31_t lpfMorph,
                             q31_t hpfFrequency, q31_t hpfResonance, FilterMode hpfmode, q31_t hpfMorph,
                             q31_t filterGain, FilterRoute routing, bool adjustVolumeForHPFResonance,
                             q31_t* overallOscAmplitude) {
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
	                lpfmode == FilterMode::TRANSISTOR_24DB_DRIVE && AudioEngine::cpuDireness < 14};
	if (configValid_ && args == lastConfig_) {
		return lastFilterGain_;
	}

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
		else if ((lpfMode_ == FilterMode::SID_6581) || (lpfMode_ == FilterMode::SID_8580)) {
			if (SpecificFilter(lastLPFMode_).getFamily() != FilterFamily::SID) {
				lpfilter.sid.reset(lastLPFMode_ == FilterMode::OFF);
			}
			filterGain = lpfilter.sid.configure(lpfFrequency, lpfResonance, lpfMode_, lpfMorph, filterGain);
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
		}
		// otherwise it's an SVF ((lpfmode == FilterMode::SVF_BAND) || (lpfmode == FilterMode::SVF_NOTCH))
		else {
			// invert the morph for the HPF so it goes high-band/notch-low
			filterGain =
			    hpfilter.svf.configure(hpfFrequency, hpfResonance, hpfmode, ((1 << 29) - 1) - hpfMorph, filterGain);
			if (lastHPFMode_ != hpfMode_) {
				hpfilter.svf.reset(lastHPFMode_ == FilterMode::OFF);
			}
		}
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
