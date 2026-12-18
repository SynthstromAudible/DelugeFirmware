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

/// @file
/// @brief SynthMode::PHYSICAL's voice glue: the physical engine (src/dsp/fixed/osc/physical) driven from the same
/// params as the complex mode's (voice_virtual_analog.cpp), converted by paired_source_setup, so its
/// menus take the same names: each source is an exciter, on the oscillator type pad, driving a resonator, on the
/// modulator's warp type.
///
/// | Unit          | timbre                        | colour                         | shape                       |
/// |---------------|-------------------------------|--------------------------------|-----------------------------|
/// | Exciter s     | Osc s PW: how hard (strike,   | Osc s wave index: how bright   | Osc s feedback (Position):  |
/// |               | pluck) or how dense (noise)   | (pluck, noise), ±              | where it strikes, 0 off     |
/// | Resonator m   | Mod m ratio: its pitch as a   | Mod m level: its damping: it   | Mod m feedback: a string's  |
/// |               | ratio of the note's           | rings 20 s at 0, 40 ms at 50   | tone, the modes' structure  |
///
/// - Osc s's type picks its exciter (exciterFor()): pluck for SAW, strike for SINE, noise for SQUARE.
/// - Mod s's warp type picks its resonator: off (the exciter heard as it is), string, bar, bell or drum. Resonator 1
///   is on exciter 1 and resonator 2 on exciter 2, always.
/// - Mod m's level damps its resonator, so a new sound's (level 0) rings: the envelope and lowpass gate end it.
/// - Osc s's volume is how hard its exciter drives its resonator: a resonator rings on after it's gone to 0, so an
///   envelope on it bows or blows.

#include "definitions_cxx.hpp"
#include "dsp/core/buffer_view.h"
#include "dsp/fixed/osc/physical/part.h"
#include "dsp/stereo_pan.h"
#include "model/voice/paired_source_setup.h"
#include "model/voice/physical_exciter_mapping.h"
#include "model/voice/voice.h"
#include "processing/sound/sound.h"
#include <cstring>

extern int32_t spareRenderingBuffer[][SSI_TX_BUFFER_NUM_SAMPLES];

namespace params = deluge::modulation::params;

// Named rather than anonymous, in case this file joins a unity build
namespace physical_internal {
using namespace deluge::dsp::fixed::physical;
using namespace paired_source_setup;

/// The exciter an osc type plays as (the osc type menu only offers these three in this mode)
constexpr Exciter exciterFor(OscType type) {
	static_assert(static_cast<uint8_t>(deluge::model::voice::PhysicalExciterKind::PLUCK)
	              == static_cast<uint8_t>(Exciter::PLUCK));
	static_assert(static_cast<uint8_t>(deluge::model::voice::PhysicalExciterKind::STRIKE)
	              == static_cast<uint8_t>(Exciter::STRIKE));
	static_assert(static_cast<uint8_t>(deluge::model::voice::PhysicalExciterKind::NOISE)
	              == static_cast<uint8_t>(Exciter::NOISE));
	return static_cast<Exciter>(deluge::model::voice::physicalExciterFor(type));
}

/// The resonator a warp type plays as: the complex mode's are off here
Resonator resonatorFor(AnalogWarpType type) {
	switch (type) {
	case AnalogWarpType::STRING:
		return Resonator::STRING;
	case AnalogWarpType::BAR:
		return Resonator::BAR;
	case AnalogWarpType::BELL:
		return Resonator::BELL;
	case AnalogWarpType::DRUM:
		return Resonator::DRUM;
	case AnalogWarpType::OFF:
	case AnalogWarpType::FM:
	case AnalogWarpType::SYNC:
	case AnalogWarpType::RING:
		break;
	}
	return Resonator::OFF;
}

/// One part's working memory, shared by every part of every voice: they render one after another
Scratch scratch;

} // namespace physical_internal

PairedSourceBlock physicalBlock(const Sound& sound) {
	using namespace physical_internal;
	PairedSourceBlock block{
	    .models = {util::to_underlying(exciterFor(sound.sources[0].oscType)),
	               util::to_underlying(exciterFor(sound.sources[1].oscType))},
	    .warpTypes = {},
	    .bandLimitAbove = 0,
	    // Each resonator's shape (tone or structure) and each exciter's (its position), 0 to 1
	    .shapeScales = {kShapeScale, kShapeScale, kShapeScale, kShapeScale},
	    .warperScales = {},
	};
	for (int32_t m = 0; m < kNumModulators; m++) {
		const uint8_t resonator = util::to_underlying(resonatorFor(sound.analogWarpTypes[m]));
		block.warpTypes[0][m] = resonator;
		block.warpTypes[1][m] = resonator;
		// A resonator's colour, its damping, 0 to 1 across its menu as a ring warper's depth is (a square law, which
		// decay_rate() undoes)
		block.warperScales[kNumModulators + m] = 1.f / kFullLevel;
		const int32_t hundredths =
		    warpRatioHundredths(sound.analogWarpRatios[m], sound.modulatorTranspose[m], sound.modulatorCents[m]);
		block.warperScales[m] = static_cast<float>(hundredths) * 0.01f * 0x1p-24f;
	}
	return block;
}

void Voice::renderPhysical(const Sound& sound, int32_t* oscBuffer, int32_t numSamples, bool stereoUnison,
                           bool overwrite, int32_t overallPitchAdjust, const int32_t* amplitudes,
                           const int32_t* amplitudesAtEnd) {
	using namespace physical_internal;
	const PairedSourceBlock& block = sound.pairedSourceBlock; // set up once for all voices (physicalBlock())

	const ParamRows rows{.oscillators = &paramFinalValues[params::LOCAL_OSC_A_PHASE_WIDTH],
	                     .shapes = &paramFinalValues[params::LOCAL_MODULATOR_0_FEEDBACK],
	                     .warperPitches = &paramFinalValues[params::LOCAL_MODULATOR_0_PITCH_ADJUST],
	                     .warperLevels = &paramFinalValues[params::LOCAL_MODULATOR_0_VOLUME]};
	const PairedSourceEndpoints endpoints = sourceEndpoints(rows, block);
	const auto gains = sourceGainRamps(amplitudes, amplitudesAtEnd);
	std::array<SourceSetup, kNumSources> setups;
	for (int32_t s = 0; s < kNumSources; s++) {
		const PairedSourceParams& exciter = endpoints.oscillators[s];
		const PairedSourceParams& resonator = endpoints.warpers[s];
		setups[s] = {
		    .exciter = static_cast<Exciter>(block.models[s]),
		    .resonator = static_cast<Resonator>(block.warpTypes[0][s]),
		    .increment = 0,
		    .exciter_params = {exciter.timbre, exciter.colour, exciter.shape},
		    .resonator_params = {resonator.timbre, resonator.colour, resonator.shape},
		    .gain = gains[s],
		    .state = nullptr,
		    .line = nullptr,
		};
	}

	// Mono, each part goes straight into oscBuffer: added to it, but for the first if it's to be overwritten. With
	// stereo unison each part goes to a spare row (oscBuffer has rows 0 and 1), then is panned in
	int32_t* const partRow = stereoUnison ? spareRenderingBuffer[2] : oscBuffer;
	const deluge::dsp::fixed::Buffer out =
	    deluge::dsp::typed_view(std::span<int32_t>{partRow, static_cast<size_t>(numSamples)});
	using deluge::dsp::fixed::physical::Output;
	Output output = (stereoUnison || overwrite) ? Output::REPLACE : Output::ADD;

	// Parts there wasn't the memory for at note-on are left out
	const int32_t numParts = std::min<int32_t>(physical_.partCount(), sound.numUnison);
	if (numParts == 0 && overwrite && !stereoUnison) [[unlikely]] {
		std::memset(oscBuffer, 0, numSamples * sizeof(int32_t));
	}

	for (int32_t u = 0; u < numParts; u++) {
		VoiceUnisonPart& part = unisonParts[u];
		for (int32_t s = 0; s < kNumSources; s++) {
			VoiceUnisonPartSource& source = part.sources[s];
			SourceSetup& setup = setups[s];
			if (!source.active) {
				setup.increment = 0;
				setup.state = nullptr;
				setup.line = nullptr;
				continue;
			}
			physical_.selectString(u, s, setup.resonator == Resonator::STRING);
			uint32_t increment = source.phaseIncrementStoredValue;
			// adjustPitch() is a call, so skipped when there's nothing to adjust (as usual)
			auto adjust = [&](int32_t adjustment) {
				return adjustment == kMaxSampleValue || adjustPitch(increment, adjustment);
			};
			const bool inRange = increment < 0x80000000u && adjust(overallPitchAdjust)
			                     && adjust(paramFinalValues[params::LOCAL_OSC_A_PITCH_ADJUST + s]);
			if (!inRange) {
				setup.increment = 0;
				setup.state = nullptr;
				setup.line = nullptr;
				continue;
			}
			setup.increment = increment;
			setup.state = &physical_.source(u, s);
			setup.line = setup.resonator == Resonator::STRING ? physical_.line(u, s) : nullptr;
		}

		if (deluge::dsp::fixed::physical::kLimitParts && output == Output::REPLACE) {
			// Turned up and held under its ceiling (part.h's kMakeup, kCeiling)
			render_part({&setups[0], &setups[1]}, out, scratch, physical_.limiter(u));
		}
		else {
			render_part({&setups[0], &setups[1]}, out, output, scratch); // onto the part before: as it is
		}
		if (!stereoUnison) {
			output = Output::ADD; // onto the part before
		}
		else {
			deluge::dsp::addPannedMonoToStereo(oscBuffer, partRow, numSamples, sound.unisonAmplitudeL[u],
			                                   sound.unisonAmplitudeR[u]);
		}
	}
}
