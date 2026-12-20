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
/// params as the virtual analog mode's (voice_virtual_analog.cpp), converted by paired_source_setup, so its
/// menus take the same names: each source is an exciter, on the oscillator type pad, driving a resonator, on the
/// modulator's warp type.
///
/// | Unit          | timbre (or a resonator's ratio) | colour                         | shape                       |
/// |---------------|---------------------------------|--------------------------------|-----------------------------|
/// | Exciter s     | Osc s PW: how hard (strike,     | Osc s wave index: how bright   | Osc s feedback (Position):  |
/// |               | pluck) or how dense (noise)     | (pluck, noise), ±              | where it strikes, 0 off     |
/// | Resonator m   | ratio: Mod m ratio, its pitch   | Mod m PW: its damping: it      | Mod m feedback: a string's  |
/// |               | as a ratio of the note's        | rings 8 s at the menu's        | stiffness (0 harmonic), the |
/// |               |                                 | bottom, 0.5 s at its top       | modes' structure            |
/// |               |                                 | (decay_rate()); a string's     |                             |
/// |               |                                 | darker as it's damped          |                             |
///
/// - Osc s's type picks its exciter (exciterFor()): pluck for SAW, strike for SINE, noise for SQUARE.
/// - Mod m's warp type picks its resonator: off (the exciter heard as it is), string, bar, bell or drum.
/// - The routing (Sound::physicalRouting) picks which exciters feed which resonators: in Pairs resonator 1 is on
///   exciter 1 and resonator 2 on exciter 2; Chain and Parallel feed a resonator from the other exciter too, so it
///   sounds while its own osc doesn't (physicalResonatorNeeded()).
/// - Mod m's PW damps its resonator, from none at its bottom, where switching into the mode leaves it
///   (Sound::setupPhysicalPatching()): the envelope and lowpass gate end the note.
/// - Mod m's level is its resonator's output level: 1 at 50, where switching into the mode leaves it. A new sound's
///   (level 0) is silent.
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
	return deluge::model::voice::physicalExciterFor(type);
}

/// The resonator a warp type plays as: the virtual analog mode's are off here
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

static_assert(util::to_underlying(PhysicalRouting::PAIRS) == util::to_underlying(Routing::PAIRS)
                  && util::to_underlying(PhysicalRouting::CHAIN) == util::to_underlying(Routing::CHAIN)
                  && util::to_underlying(PhysicalRouting::PARALLEL) == util::to_underlying(Routing::PARALLEL),
              "a sound's routing is passed to the engine as it is");

} // namespace physical_internal

PairedSourceBlock physicalBlock(const Sound& sound) {
	using namespace physical_internal;
	PairedSourceBlock block{
	    .models = {util::to_underlying(exciterFor(sound.sources[0].oscType)),
	               util::to_underlying(exciterFor(sound.sources[1].oscType))},
	    .warpTypes = {},
	    .bandLimitAbove = 0,
	    // Each resonator's shape (stiffness or structure) and each exciter's (its position), 0 to 1
	    .shapeScales = {kShapeScale, kShapeScale, kShapeScale, kShapeScale},
	    .warperScales = {},
	};
	for (int32_t m = 0; m < kNumModulators; m++) {
		const uint8_t resonator = util::to_underlying(resonatorFor(sound.analogWarpTypes[m]));
		block.warpTypes[0][m] = resonator;
		block.warpTypes[1][m] = resonator;
		// A resonator's output level, 1 at its menu's 50 (a square law, as a level's is)
		block.warperScales[kNumModulators + m] = 1.f / kFullLevel;
		const int32_t hundredths =
		    warpRatioHundredths(sound.analogWarpRatios[m], sound.modulatorTranspose[m], sound.modulatorCents[m]);
		block.warperScales[m] = static_cast<float>(hundredths) * 0.01f * 0x1p-24f;
	}
	return block;
}

bool physicalResonatorNeeded(const Sound& sound, int32_t s) {
	using namespace physical_internal;
	// As render_part() has it: in Chain and Parallel every resonator that isn't OFF is heard, fed by both exciters, or,
	// Chain's second with the first on, by the first resonator. An OFF one takes in only its own exciter, and in Chain
	// with one resonator OFF only the other is heard
	return synth_mode::usesPhysicalModels(sound.synthMode) && sound.physicalRouting != PhysicalRouting::PAIRS
	       && resonatorFor(sound.analogWarpTypes[s]) != Resonator::OFF;
}

PhysicalVoiceMemory::SourceRequests physicalSourceRequests(const Sound& sound, const VoiceUnisonPart& part) {
	PhysicalVoiceMemory::SourceRequests requests{};
	for (int32_t s = 0; s < kNumSources; s++) {
		const VoiceUnisonPartSource& source = part.sources[s];
		PhysicalVoiceMemory::SourceRequest& request = requests[s];
		request.active = source.active || physicalResonatorNeeded(sound, s);
		request.baseIncrement = request.active ? source.phaseIncrementStoredValue : 0;
		request.stringSelected = sound.analogWarpTypes[s] == AnalogWarpType::STRING;
	}
	return requests;
}

void Voice::renderPhysical(const Sound& sound, int32_t* oscBuffer, int32_t numSamples, bool stereoUnison,
                           bool overwrite, int32_t overallPitchAdjust, const int32_t* amplitudes,
                           const int32_t* amplitudesAtEnd) {
	using namespace physical_internal;
	const PairedSourceBlock& block = sound.pairedSourceBlock; // set up once for all voices (physicalBlock())

	const ParamRows rows{.oscillators = &paramFinalValues[params::LOCAL_OSC_A_PHASE_WIDTH],
	                     .shapes = &paramFinalValues[params::LOCAL_MODULATOR_0_FEEDBACK],
	                     .warperPitches = &paramFinalValues[params::LOCAL_MODULATOR_0_PITCH_ADJUST],
	                     .warperLevels = &paramFinalValues[params::LOCAL_MODULATOR_0_VOLUME],
	                     .warperTimbres = &paramFinalValues[params::LOCAL_MODULATOR_0_PHASE_WIDTH]};
	const PairedSourceEndpoints endpoints = sourceEndpoints(rows, block);
	const auto gains = sourceGainRamps(amplitudes, amplitudesAtEnd);
	std::array<SourceSetup, kNumSources> setups;
	for (int32_t s = 0; s < kNumSources; s++) {
		const PairedSourceParams& exciter = endpoints.oscillators[s];
		const PairedSourceParams& resonator = endpoints.warpers[s];
		// The damping from the modulator's pulse width, −1 to 1 (a hybrid param's final value goes no further):
		// ((PW + 1) / 2)², 0 to 1 across its menu as a level's square law, 0 at its bottom
		const float fromBottom = (resonator.timbre + 1.f) * 0.5f;
		const float damping = fromBottom * fromBottom;
		// The output level from the modulator's level (the warper's colour row): 1 at its menu's 50, and never below 0
		const float level = Argon<float>{resonator.colour}.Max(Argon<float>{0.f}).GetLane<0>();
		setups[s] = {
		    .exciter = static_cast<Exciter>(block.models[s]),
		    .exciter_on = false,
		    .resonator = static_cast<Resonator>(block.warpTypes[0][s]),
		    .increment = 0,
		    .exciter_params = {exciter.timbre, exciter.colour, exciter.shape},
		    .ratio = endpoints.ratios[s],
		    .resonator_params = {resonator.timbre, damping, resonator.shape},
		    .level = level,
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

	// The resonators the routing feeds from elsewhere: each renders while its own exciter isn't part of the note
	const std::array<bool, kNumSources> needed{physicalResonatorNeeded(sound, 0), physicalResonatorNeeded(sound, 1)};
	const auto routing = static_cast<Routing>(sound.physicalRouting);

	for (int32_t u = 0; u < numParts; u++) {
		VoiceUnisonPart& part = unisonParts[u];
		for (int32_t s = 0; s < kNumSources; s++) {
			VoiceUnisonPartSource& source = part.sources[s];
			SourceSetup& setup = setups[s];
			const bool used = source.active || needed[s];
			// Every source, used or not, so a string a routing change comes to need is a transition, which takes a line
			physical_.selectString(u, s, setup.resonator == Resonator::STRING && used);
			if (!used) {
				setup.increment = 0;
				setup.state = nullptr;
				setup.line = nullptr;
				continue;
			}
			setup.exciter_on = source.active;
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

		render_part({&setups[0], &setups[1]}, routing, out, output, scratch);
		if (!stereoUnison) {
			output = Output::ADD; // onto the part before
		}
		else {
			deluge::dsp::addPannedMonoToStereo(oscBuffer, partRow, numSamples, sound.unisonAmplitudeL[u],
			                                   sound.unisonAmplitudeR[u]);
		}
	}
}
