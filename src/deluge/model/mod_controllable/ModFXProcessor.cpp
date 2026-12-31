/*
 * Copyright © 2024 Mark Adams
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

#include "ModFXProcessor.h"
#include "definitions_cxx.hpp"
#include "mem_functions.h"
#include "memory/general_memory_allocator.h"
#include "modulation/params/param_manager.h"
#include "processing/engines/audio_engine.h"
#include "util/comparison.h"
#include "util/fixedpoint.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace {
/// Chorus's volume, 1 / sqrt(2), as it adds the delayed sound to the dry one
constexpr int32_t kChorusVolume = 1518500250;
/// Warble's and dimension's volume, which play the delayed sound alone, at twice its level: 10^(1/20) / 2, so 1 dB up
constexpr int32_t kWetOnlyVolume = 1204758142;

/// How much of the output goes back in, from the feedback param
int32_t feedbackAmount(int32_t param) {
	int32_t a = param >> 1;
	int32_t b = 2147483647 - ((a + 1073741824) >> 2) * 3;
	int32_t c = multiply_32x32_rshift32(b, b);
	int32_t d = multiply_32x32_rshift32(b, c);

	return 2147483648 - (d << 2);
}

/// The volume which makes up for the flanger's and phaser's feedback
int32_t feedbackVolume(int32_t feedback) {
	int32_t squared = multiply_32x32_rshift32(feedback, feedback) << 1;
	int32_t squared2 = multiply_32x32_rshift32(squared, squared) << 1;
	squared2 = multiply_32x32_rshift32(squared2, squared) << 1;
	squared2 = (multiply_32x32_rshift32(squared2, squared2) >> 4)
	           * 23; // 22 // Make bigger to have more of a volume cut happen at high resonance
	return 2147483647 - squared2;
}
} // namespace

void ModFXProcessor::noteInput(bool anySoundComingIn, size_t numSamples) {
	if (anySoundComingIn) {
		samplesWithoutInput = 0;
	}
	else if (samplesWithoutInput < kModFXTailSamplesWithFeedback) {
		samplesWithoutInput += numSamples;
	}
}

/// NOT GRAIN! - this only does the comb filter based mod fx
void ModFXProcessor::processModFX(std::span<StereoSample> buffer, const ModFXType& modFXType, int32_t modFXRate,
                                  int32_t modFXDepth, int32_t* postFXVolume, ParamManager* param_manager,
                                  bool anySoundComingIn) {
	noteInput(anySoundComingIn, buffer.size());
	// The delay-based effects need modFXBuffer, which setupBuffer() leaves null if its allocation failed - then just
	// skip the effect rather than index a null buffer. (Phaser uses its own memory; grain isn't handled here.)
	if (modFXBuffer == nullptr && modFXType != ModFXType::PHASER && modFXType != ModFXType::GRAIN) [[unlikely]] {
		return;
	}
	if (modFXType != ModFXType::NONE) {

		LFOType modFXLFOWaveType{};
		int32_t modFXDelayOffset{};
		int32_t thisModFXDelayDepth{};
		int32_t feedback{};

		if (modFXType == ModFXType::FLANGER || modFXType == ModFXType::PHASER || modFXType == ModFXType::WARBLE) {

			setupModFXWFeedback(modFXType, modFXDepth, postFXVolume, param_manager, modFXLFOWaveType, modFXDelayOffset,
			                    thisModFXDelayDepth, feedback);
		}
		else if (modFXType == ModFXType::CHORUS || modFXType == ModFXType::DIMENSION) {
			setupChorus(modFXType, modFXDepth, postFXVolume, param_manager, modFXLFOWaveType, modFXDelayOffset,
			            thisModFXDelayDepth);
		}

		// Once no sound has come in for longer than the tail rings, there's nothing left to render. (Still set up
		// above, as that sets the volume of what follows, e.g. delay repeats, to match the level while sound was
		// coming in.)
		bool hasFeedback =
		    (modFXType == ModFXType::FLANGER || modFXType == ModFXType::PHASER || modFXType == ModFXType::WARBLE);
		if (!anySoundComingIn
		    && samplesWithoutInput > (hasFeedback ? kModFXTailSamplesWithFeedback : kModFXTailSamplesWithoutFeedback)) {
			return;
		}

		switch (modFXType) {

		case ModFXType::NONE:
			break;
		case ModFXType::FLANGER:
			processModFXBuffer<ModFXType::FLANGER>(buffer, modFXRate, modFXDepth, modFXLFOWaveType, modFXDelayOffset,
			                                       thisModFXDelayDepth, feedback, AudioEngine::renderInStereo);
			break;
		case ModFXType::CHORUS:
			processModFXBuffer<ModFXType::CHORUS>(buffer, modFXRate, modFXDepth, modFXLFOWaveType, modFXDelayOffset,
			                                      thisModFXDelayDepth, feedback, AudioEngine::renderInStereo);
			break;
		case ModFXType::PHASER:
			processModFXBuffer<ModFXType::PHASER>(buffer, modFXRate, modFXDepth, modFXLFOWaveType, modFXDelayOffset,
			                                      thisModFXDelayDepth, feedback, AudioEngine::renderInStereo);
			break;
		case ModFXType::WARBLE:
			processModFXBuffer<ModFXType::WARBLE>(buffer, modFXRate, modFXDepth, modFXLFOWaveType, modFXDelayOffset,
			                                      thisModFXDelayDepth, feedback, AudioEngine::renderInStereo);
			break;
		case ModFXType::GRAIN:
		case ModFXType::TRIO: // Neither is a comb: ModControllableAudio::processModFX runs them
			break;
		case ModFXType::DIMENSION:
			processModFXBuffer<ModFXType::DIMENSION>(buffer, modFXRate, modFXDepth, modFXLFOWaveType, modFXDelayOffset,
			                                         thisModFXDelayDepth, feedback, AudioEngine::renderInStereo);
			break;
		}
	}
}
void ModFXProcessor::setupChorus(const ModFXType& modFXType, int32_t modFXDepth, int32_t* postFXVolume,
                                 ParamManager* param_manager, LFOType& modFXLFOWaveType, int32_t& modFXDelayOffset,
                                 int32_t& thisModFXDelayDepth) const {
	modFXDelayOffset = multiply_32x32_rshift32(
	    kModFXMaxDelay,
	    (param_manager->getUnpatchedValueForRender(deluge::modulation::params::UNPATCHED_MOD_FX_OFFSET) >> 1)
	        + 1073741824);
	thisModFXDelayDepth = multiply_32x32_rshift32(modFXDelayOffset, modFXDepth) << 2;
	if (modFXType == ModFXType::DIMENSION) {
		modFXLFOWaveType = LFOType::TRIANGLE;
		*postFXVolume = multiply_32x32_rshift32(*postFXVolume, kWetOnlyVolume) << 1;
	}
	else {
		modFXLFOWaveType = LFOType::SINE;
		*postFXVolume = multiply_32x32_rshift32(*postFXVolume, kChorusVolume) << 1;
	}
}
void ModFXProcessor::setupModFXWFeedback(const ModFXType& modFXType, int32_t modFXDepth, int32_t* postFXVolume,
                                         ParamManager* param_manager, LFOType& modFXLFOWaveType,
                                         int32_t& modFXDelayOffset, int32_t& thisModFXDelayDepth,
                                         int32_t& feedback) const {
	feedback = feedbackAmount(
	    param_manager->getUnpatchedValueForRender(deluge::modulation::params::UNPATCHED_MOD_FX_FEEDBACK));
	if (modFXType == ModFXType::WARBLE) {
		// It feeds back too little to need a cut
		*postFXVolume = multiply_32x32_rshift32(*postFXVolume, kWetOnlyVolume) << 1;
	}
	else {
		*postFXVolume = multiply_32x32_rshift32(*postFXVolume, feedbackVolume(feedback));
	}

	if (modFXType == ModFXType::FLANGER) {
		*postFXVolume <<= 1;
		modFXDelayOffset = kFlangerOffset;
		thisModFXDelayDepth = kFlangerAmplitude;
		modFXLFOWaveType = LFOType::TRIANGLE;
	}
	else if (modFXType == ModFXType::WARBLE) {
		modFXDelayOffset = kFlangerOffset;
		modFXDelayOffset += multiply_32x32_rshift32(
		    kFlangerOffset,
		    (param_manager->getUnpatchedValueForRender(deluge::modulation::params::UNPATCHED_MOD_FX_OFFSET)));
		thisModFXDelayDepth = multiply_32x32_rshift32(modFXDelayOffset, modFXDepth) << 1;
		modFXLFOWaveType = LFOType::WARBLER;
	}

	else { // Phaser
		modFXLFOWaveType = LFOType::SINE;
	}
}
template <ModFXType modFXType>
void ModFXProcessor::processModFXBuffer(std::span<StereoSample> buffer, int32_t modFXRate, int32_t modFXDepth,
                                        LFOType& modFXLFOWaveType, int32_t modFXDelayOffset,
                                        int32_t thisModFXDelayDepth, int32_t feedback, bool stereo) {
	if constexpr (modFXType == ModFXType::PHASER) {
		for (StereoSample& sample : buffer) {
			int32_t lfo = modFXLFO.render(1, modFXLFOWaveType, modFXRate);
			sample = processOnePhaserSample(sample, modFXDepth, feedback, lfo);
		}
		return;
	}

	for (StereoSample& sample : buffer) {
		auto [lfo1, lfo2] = processModLFOs<modFXType>(modFXRate, modFXLFOWaveType);
		sample = stereo ? processOneModFXSample<modFXType, true>(sample, modFXDelayOffset, thisModFXDelayDepth,
		                                                         feedback, lfo1, lfo2)
		                : processOneModFXSample<modFXType, false>(sample, modFXDelayOffset, thisModFXDelayDepth,
		                                                          feedback, lfo1, subtract_saturate(0, lfo1));
	}
}

template <ModFXType modFXType>
std::pair<int32_t, int32_t> ModFXProcessor::processModLFOs(int32_t modFXRate, LFOType modFXLFOWaveType) {
	int32_t lfo1 = modFXLFO.render(1, modFXLFOWaveType, modFXRate);
	int32_t lfo2 = 0;
	// anymore and they get audibly out of sync, this just sounds wobblier
	constexpr q31_t width = 0.97 * ONE_Q31;
	if constexpr (modFXType == ModFXType::WARBLE) {
		// this needs a second lfo because it's a random process - we can't flip it to make a second sample but
		// these will always be different anyway

		lfo2 = modFXLFOStereo.render(1, modFXLFOWaveType, multiply_32x32_rshift32(modFXRate, width) << 1);
	}
	else {
		lfo2 = subtract_saturate(0, lfo1); // An LFO can be at the minimum, which has no opposite
	}
	return {lfo1, lfo2};
}

template <ModFXType modFXType, bool stereo>
StereoSample ModFXProcessor::processOneModFXSample(StereoSample sample, int32_t modFXDelayOffset,
                                                   int32_t thisModFXDelayDepth, int32_t feedback, int32_t lfoOutput,
                                                   int32_t lfo2Output) {
	int32_t delayTime = multiply_32x32_rshift32(lfoOutput, thisModFXDelayDepth) + modFXDelayOffset;

	int32_t strength2 = (delayTime & 65535) << 15;
	int32_t strength1 = (65535 << 15) - strength2;
	int32_t sample1Pos = modFXBufferWriteIndex - ((delayTime) >> 16);

	int32_t scaledValue1L =
	    multiply_32x32_rshift32_rounded(modFXBuffer[sample1Pos & kModFXBufferIndexMask].l, strength1);
	int32_t scaledValue2L =
	    multiply_32x32_rshift32_rounded(modFXBuffer[(sample1Pos - 1) & kModFXBufferIndexMask].l, strength2);
	int32_t modFXOutputL = scaledValue1L + scaledValue2L;

	if constexpr (stereo || modFXType == ModFXType::DIMENSION || modFXType == ModFXType::WARBLE) {
		delayTime = multiply_32x32_rshift32(lfo2Output, thisModFXDelayDepth) + modFXDelayOffset;
		strength2 = (delayTime & 65535) << 15;
		strength1 = (65535 << 15) - strength2;
		sample1Pos = modFXBufferWriteIndex - ((delayTime) >> 16);
	}

	int32_t scaledValue1R =
	    multiply_32x32_rshift32_rounded(modFXBuffer[sample1Pos & kModFXBufferIndexMask].r, strength1);
	int32_t scaledValue2R =
	    multiply_32x32_rshift32_rounded(modFXBuffer[(sample1Pos - 1) & kModFXBufferIndexMask].r, strength2);
	int32_t modFXOutputR = scaledValue1R + scaledValue2R;

	// feedback also controls the mix? Weird but ok, I guess it makes it work on one knob
	if constexpr (modFXType == ModFXType::FLANGER) {
		modFXOutputL = multiply_32x32_rshift32_rounded(modFXOutputL, feedback) << 2;
		modFXBuffer[modFXBufferWriteIndex].l = modFXOutputL + sample.l; // Feedback
		modFXOutputR = multiply_32x32_rshift32_rounded(modFXOutputR, feedback) << 2;
		modFXBuffer[modFXBufferWriteIndex].r = modFXOutputR + sample.r; // Feedback
	}
	else if constexpr (modFXType == ModFXType::WARBLE) {
		auto fback = multiply_32x32_rshift32_rounded(modFXOutputL, feedback);
		modFXBuffer[modFXBufferWriteIndex].l = fback + sample.l; // Feedback
		fback = multiply_32x32_rshift32_rounded(modFXOutputR, feedback);
		modFXBuffer[modFXBufferWriteIndex].r = fback + sample.r; // Feedback

		modFXOutputL <<= 1;
		modFXOutputR <<= 1;
	}
	else { // Chorus, Dimension
		modFXOutputL <<= 1;
		modFXBuffer[modFXBufferWriteIndex].l = sample.l; // Feedback
		modFXOutputR <<= 1;
		modFXBuffer[modFXBufferWriteIndex].r = sample.r; // Feedback
	}

	if constexpr (modFXType == ModFXType::DIMENSION || modFXType == ModFXType::WARBLE) {
		sample.l = modFXOutputL << 1;
		sample.r = modFXOutputR << 1;
	}
	else {
		sample.l += modFXOutputL;
		sample.r += modFXOutputR;
	}

	modFXBufferWriteIndex = (modFXBufferWriteIndex + 1) & kModFXBufferIndexMask;
	return sample;
}

namespace {

// "1" is sorta represented by 1073741824 here
[[gnu::always_inline]] inline int32_t phaserCoefficient(int32_t lfo, int32_t depth) {
	return 1073741824 - multiply_32x32_rshift32_rounded((((uint32_t)lfo + (uint32_t)2147483648) >> 1), depth);
}

[[gnu::always_inline]] inline q31_t phaserInput(q31_t sample, q31_t fedBack, int32_t feedback) {
	return sample + (multiply_32x32_rshift32_rounded(fedBack, feedback) << 1);
}

/// One allpass filter, on one channel
[[gnu::always_inline]] inline void phaserStage(q31_t& phased, q31_t& memory, int32_t a1) {
	const q31_t input = phased;
	phased = (multiply_32x32_rshift32_rounded(phased, -a1) << 2) + memory;
	memory = (multiply_32x32_rshift32_rounded(phased, a1) << 2) + input;
}

} // namespace

StereoSample ModFXProcessor::processOnePhaserSample(StereoSample sample, int32_t modFXDepth, int32_t feedback,
                                                    int32_t lfoOutput) {
	const int32_t a1 = phaserCoefficient(lfoOutput, modFXDepth);
	phaserMemory.l = phaserInput(sample.l, phaserMemory.l, feedback);
	phaserMemory.r = phaserInput(sample.r, phaserMemory.r, feedback);
	for (StereoSample& memory : allpassMemory) {
		phaserStage(phaserMemory.l, memory.l, a1);
		phaserStage(phaserMemory.r, memory.r, a1);
	}
	sample.l += phaserMemory.l;
	sample.r += phaserMemory.r;
	return sample;
}

bool ModFXProcessor::phaserMemoryIsMono() const {
	return phaserMemory.l == phaserMemory.r
	       && std::ranges::all_of(allpassMemory, [](const StereoSample& memory) { return memory.l == memory.r; });
}

void ModFXProcessor::processPhaserInMono(std::span<q31_t> buffer, int32_t modFXRate, int32_t modFXDepth,
                                         int32_t* postFXVolume, ParamManager* param_manager, bool anySoundComingIn) {
	noteInput(anySoundComingIn, buffer.size());

	LFOType lfoType{};
	int32_t unusedOffset{};
	int32_t unusedDepth{};
	int32_t feedback{};
	setupModFXWFeedback(ModFXType::PHASER, modFXDepth, postFXVolume, param_manager, lfoType, unusedOffset, unusedDepth,
	                    feedback);
	if (!anySoundComingIn && samplesWithoutInput > kModFXTailSamplesWithFeedback) {
		return; // Rung out, as processModFX()
	}

	// processOnePhaserSample(), for the left channel alone
	q31_t phased = phaserMemory.l;
	std::array<q31_t, kNumAllpassFiltersPhaser> memory;
	std::ranges::transform(allpassMemory, memory.begin(), &StereoSample::l);
	for (q31_t& sample : buffer) {
		const int32_t a1 = phaserCoefficient(modFXLFO.render(1, lfoType, modFXRate), modFXDepth);
		phased = phaserInput(sample, phased, feedback);
		for (q31_t& stage : memory) {
			phaserStage(phased, stage, a1);
		}
		sample += phased;
	}
	phaserMemory = StereoSample::fromMono(phased);
	std::ranges::transform(memory, std::begin(allpassMemory), StereoSample::fromMono);
}

void ModFXProcessor::resetMemory() {
	if (modFXBuffer) {
		memset(modFXBuffer, 0, kModFXBufferSize * sizeof(StereoSample));
	}

	else {
		memset(allpassMemory, 0, sizeof(allpassMemory));
		memset(&phaserMemory, 0, sizeof(phaserMemory));
	}
}

void ModFXProcessor::setupBuffer() {
	if (!modFXBuffer) {
		modFXBuffer = (StereoSample*)delugeAlloc(kModFXBufferSize * sizeof(StereoSample));
		if (modFXBuffer) {
			memset(modFXBuffer, 0, kModFXBufferSize * sizeof(StereoSample));
		}
	}
}
void ModFXProcessor::disableBuffer() {
	if (modFXBuffer) {
		delugeDealloc(modFXBuffer);
		modFXBuffer = nullptr;
	}
}

PLACE_SDRAM_TEXT float modfx::legacyLevelDB(ModFXType type, int32_t feedback) {
	int32_t old_volume = kWetOnlyVolume;
	if (type == ModFXType::WARBLE) {
		old_volume = feedbackVolume(feedbackAmount(feedback)); // The flanger's
	}
	else if (type == ModFXType::DIMENSION) {
		old_volume = kChorusVolume;
	}
	return 20.f * std::log10(static_cast<float>(old_volume) / static_cast<float>(kWetOnlyVolume));
}
