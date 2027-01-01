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
#pragma once

#include "definitions_cxx.hpp"
#include "dsp/stereo_sample.h"
#include "modulation/lfo.h"
#include "util/containers.h"
#include <cstdint>
#include <span>

/// How long the comb mod FX ring on once their input stops. Chorus and dimension have no feedback, so it's just
/// what's in the kModFXBufferSize delay line; flanger, phaser and warble feed back
constexpr int32_t kModFXTailSamplesWithoutFeedback = 20 * 44;
constexpr int32_t kModFXTailSamplesWithFeedback = 90 * 441;

class ParamManager;

class ModFXProcessor {

	void setupChorus(const ModFXType& modFXType, int32_t modFXDepth, int32_t* postFXVolume, ParamManager* param_manager,
	                 LFOType& modFXLFOWaveType, int32_t& modFXDelayOffset, int32_t& thisModFXDelayDepth) const;

	/// flanger, phaser, warble - generally any modulated delay tap based effect with feedback
	void setupModFXWFeedback(const ModFXType& modFXType, int32_t modFXDepth, int32_t* postFXVolume,
	                         ParamManager* param_manager, LFOType& modFXLFOWaveType, int32_t& modFXDelayOffset,
	                         int32_t& thisModFXDelayDepth, int32_t& feedback) const;
	// not grain!
	template <ModFXType modFXType>
	void processModFXBuffer(std::span<StereoSample> buffer, int32_t modFXRate, int32_t modFXDepth,
	                        LFOType& modFXLFOWaveType, int32_t modFXDelayOffset, int32_t thisModFXDelayDepth,
	                        int32_t feedback, bool stereo);

	template <ModFXType modFXType>
	std::pair<int32_t, int32_t> processModLFOs(int32_t modFXRate, LFOType modFXLFOWaveType);

	template <ModFXType modFXType, bool stereo>
	StereoSample processOneModFXSample(StereoSample sample, int32_t modFXDelayOffset, int32_t thisModFXDelayDepth,
	                                   int32_t feedback, int32_t lfoOutput, int32_t lfo2Output);
	StereoSample processOnePhaserSample(StereoSample sample, int32_t modFXDepth, int32_t feedback, int32_t lfoOutput);

public:
	ModFXProcessor() {
		// Mod FX
		ModFXProcessor::modFXBuffer = nullptr;
		ModFXProcessor::modFXBufferWriteIndex = 0;
		memset(allpassMemory, 0, sizeof(allpassMemory));
	}
	~ModFXProcessor() {
		// Free the mod fx memory
		if (modFXBuffer) {
			delugeDealloc(modFXBuffer);
		}
	}
	// Phaser
	StereoSample phaserMemory{0, 0};
	StereoSample allpassMemory[kNumAllpassFiltersPhaser];
	StereoSample* modFXBuffer{nullptr};
	uint16_t modFXBufferWriteIndex{0};
	uint32_t samplesWithoutInput{0}; // Rendered since sound last came in
	LFO modFXLFO;
	LFO modFXLFOStereo;
	void processModFX(std::span<StereoSample> buffer, const ModFXType& modFXType, int32_t modFXRate, int32_t modFXDepth,
	                  int32_t* postFXVolume, ParamManager* param_manager, bool anySoundComingIn);
	/// Counts how long it is since sound last came in. The effects do it themselves: this is for while none is on
	void noteInput(bool anySoundComingIn, size_t numSamples);
	/// The phaser on one channel, which gives what processModFX() gives two equal ones. Only while the phaser's memory
	/// has nothing in it that differs between the channels
	void processPhaserInMono(std::span<q31_t> buffer, int32_t modFXRate, int32_t modFXDepth, int32_t* postFXVolume,
	                         ParamManager* param_manager, bool anySoundComingIn);
	[[nodiscard]] bool phaserMemoryIsMono() const;
	void resetMemory();
	void setupBuffer();
	void disableBuffer();
	void tickLFO(int32_t numSamples, int32_t phaseIncrement) {
		// Do Mod FX
		modFXLFO.tick(numSamples, phaseIncrement);
	}
};
// helper functions for the mod fx types
namespace modfx {
deluge::vector<std::string_view> getModNames();

const char* getParamName(ModFXType type, ModFXParam param, bool shortName = false);

const char* modFXToString(ModFXType type);

/// The name a type gives its rate param, or null for the menu's own ("Rate").
const char* getRateName(ModFXType type, bool shortName = false);

/// How much louder an old file's mod FX was than the same type is now, in dB: 0 for all but warble and dimension
/// @param feedback the UNPATCHED_MOD_FX_FEEDBACK param
float legacyLevelDB(ModFXType type, int32_t feedback);
} // namespace modfx
