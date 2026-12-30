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
/// @brief SynthMode::VIRTUAL_ANALOG's voice glue: the engine (src/dsp/fixed/osc/analog) driven from the FM mode's
/// params. In this mode those params' menus take the engine's names (menu_item/paired_sound.h).
///
/// | Unit       | timbre (or a warper's ratio) | colour                    | shape                    |
/// |------------|------------------------------|---------------------------|--------------------------|
/// | Osc s      | Osc s PW ("Timbre", ±)       | Osc s wave index          | Osc s feedback ("Shape") |
/// |            |                              | ("Colour": ± for the      |                          |
/// |            |                              | square, 0 to 50 for the   |                          |
/// |            |                              | sine)                     |                          |
/// | Warper m   | ratio: Mod m ratio ("Ratio") | Mod m level ("Colour")    | Mod m feedback ("Shape") |
/// |            | times its pitch; timbre: Mod |                           |                          |
/// |            | m PW ("Timbre", ±)           |                           |                          |
///
/// - Osc s's type picks its core: sine for SINE, square for SQUARE, saw for SAW (modelFor()).
/// - Two controls each: the saw timbre and shape (its bend), the square timbre (its width) and colour (its body), the
///   sine colour (toward its cube) and shape (its feedback, analog::SineCore). The menus of the controls a core doesn't
///   use aren't offered.
/// - The square's colour is bipolar, −1 to 1 across its menu's −25 to +25 (the wave index's whole range). The sine's
///   goes one way (analogColourIsOneWay()): 0 to 1 across its menu's 0 to 50, the wave index's upper half, so a wave
///   index of 0, the default, is the plain sine, and the core takes anything below 0 as the plain sine too.
/// - A shape knob, the feedback ones included, goes 0 to 1 across its range: for a sine (an oscillator's, or a
///   warper's), feedback β from none to 1, where the fed back sine's zero crossing reaches a saw's drop.
/// - Warper m does what Mod m's type says (Sound::analogWarpTypes): off, FM, ring mod or phase distortion (while its
///   level is up), or sync. Warper 1 warps osc 1 and warper 2 osc 2, always: the FM mode's "Mod2 dest" isn't offered
///   in this mode.
/// - A warper's pitch is a ratio of its oscillator's (Sound::analogWarpRatios), detuned by Sound::analogWarpDetunes.
///   Sync swaps the two: the oscillator's pitch is the one heard, and the warper's ratio sets the pitch the oscillator
///   itself runs at (analog::SyncWarp).
/// - Under FM a warper's level gives a fraction of the phase swing of that FM mode modulator's; under ring it's the
///   depth, and under phase distortion the amount, by the same square law, full at the top of its menu
///   (paired_source_setup::warperLevelScale()).

#include "definitions_cxx.hpp"
#include "dsp/core/buffer_view.h"
#include "dsp/core/fast_math.h"
#include "dsp/fixed/osc/analog/part.h"
#include "dsp/oscillators/basic_waves.h"
#include "dsp/stereo_pan.h"
#include "model/voice/paired_source_setup.h"
#include "model/voice/voice.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"

extern int32_t spareRenderingBuffer[][SSI_TX_BUFFER_NUM_SAMPLES];

namespace params = deluge::modulation::params;

// Named rather than anonymous, in case this file joins a unity build
namespace virtual_analog_internal {
using namespace deluge::dsp::fixed::analog;
using namespace paired_source_setup;

/// The core an osc type plays as (the osc type menu only offers these three in this mode)
Model modelFor(OscType type) {
	switch (type) {
	case OscType::SINE:
		return Model::SINE;
	case OscType::SQUARE:
	case OscType::ANALOG_SQUARE:
		return Model::SQUARE;
	default:
		return Model::SAW;
	}
}

/// A warper's type for a voice whose modulator's level is down, then up: FM and ring only while it's up, sync whenever
/// it's chosen, and so phase distortion, which keeps its bends in step while it's down
constexpr std::array<WarpType, 2> warpTypesFor(AnalogWarpType type) {
	switch (type) {
	case AnalogWarpType::FM:
		return {WarpType::OFF, WarpType::FM};
	case AnalogWarpType::RING:
		return {WarpType::OFF, WarpType::RING};
	case AnalogWarpType::SYNC:
		return {WarpType::SYNC, WarpType::SYNC};
	case AnalogWarpType::PHASE_DISTORTION:
		return {WarpType::PHASE_DISTORTION, WarpType::PHASE_DISTORTION};
	case AnalogWarpType::OFF:
	case AnalogWarpType::STRING: // the physical mode's
	case AnalogWarpType::BAR:
	case AnalogWarpType::BELL:
	case AnalogWarpType::DRUM:
		break;
	}
	return {WarpType::OFF, WarpType::OFF};
}

// rampParams() reads each of these runs of params' final values as one vector
static_assert(params::LOCAL_OSC_B_PHASE_WIDTH == params::LOCAL_OSC_A_PHASE_WIDTH + 1
              && params::LOCAL_OSC_A_WAVE_INDEX == params::LOCAL_OSC_A_PHASE_WIDTH + 2
              && params::LOCAL_OSC_B_WAVE_INDEX == params::LOCAL_OSC_A_PHASE_WIDTH + 3);
static_assert(params::LOCAL_MODULATOR_1_FEEDBACK == params::LOCAL_MODULATOR_0_FEEDBACK + 1
              && params::LOCAL_CARRIER_0_FEEDBACK == params::LOCAL_MODULATOR_0_FEEDBACK + 2
              && params::LOCAL_CARRIER_1_FEEDBACK == params::LOCAL_MODULATOR_0_FEEDBACK + 3);
static_assert(params::LOCAL_MODULATOR_1_PITCH_ADJUST == params::LOCAL_MODULATOR_0_PITCH_ADJUST + 1);
static_assert(params::LOCAL_MODULATOR_1_VOLUME == params::LOCAL_MODULATOR_0_VOLUME + 1);
static_assert(params::LOCAL_MODULATOR_1_PHASE_WIDTH == params::LOCAL_MODULATOR_0_PHASE_WIDTH + 1);
static_assert(kNumSources == 2 && kNumModulators == 2);

/// One part's working memory, shared by every part of every voice: they render one after another
Scratch scratch;

} // namespace virtual_analog_internal

PairedSourceBlock virtualAnalogBlock(const Sound& sound) {
	using namespace virtual_analog_internal;
	const std::array<Model, kNumSources> models{modelFor(sound.sources[0].oscType), modelFor(sound.sources[1].oscType)};
	PairedSourceBlock block{
	    .models = {util::to_underlying(models[0]), util::to_underlying(models[1])},
	    .warpTypes = {},
	    // The subtractive mode's rule for band limiting: low notes, and more of them the busier the CPU, go without.
	    // Its table number must be at least cpuDireness + 6, so the increment must be past the bound of the table below
	    .bandLimitAbove = deluge::dsp::detail::kTableNumberBounds[std::min<int32_t>(AudioEngine::cpuDireness + 5, 19)],
	    // The saw takes its shape menu as its bend, the sine as its feedback; the square doesn't use it (its menu isn't
	    // offered), so neither, whatever it was left at
	    .shapeScales = {kShapeScale, kShapeScale, models[0] != Model::SQUARE ? kShapeScale : 0.f,
	                    models[1] != Model::SQUARE ? kShapeScale : 0.f},
	    .warperScales = {},
	};
	for (int32_t m = 0; m < kNumModulators; m++) {
		// Per sound, not per voice: the level's scale is the warp's, so a voice has no branch on it
		block.warperScales[kNumModulators + m] = warperLevelScale(sound.analogWarpTypes[m]);
		const std::array<WarpType, 2> types = warpTypesFor(sound.analogWarpTypes[m]);
		block.warpTypes[0][m] = util::to_underlying(types[0]);
		block.warpTypes[1][m] = util::to_underlying(types[1]);
		const int32_t hundredths =
		    warpRatioHundredths(sound.analogWarpRatios[m], sound.modulatorTranspose[m], sound.modulatorCents[m]);
		// With the 2^-24 its pitch's patching (a factor, 2^24 for none) is scaled by
		block.warperScales[m] =
		    static_cast<float>(hundredths) * 0.01f * 0x1p-24f * warpDetuneFactor(sound.analogWarpDetunes[m]);
	}
	return block;
}

void Voice::renderVirtualAnalog(const Sound& sound, int32_t* oscBuffer, int32_t numSamples, bool stereoUnison,
                                bool overwrite, int32_t overallPitchAdjust, const int32_t* amplitudes,
                                const int32_t* amplitudesAtEnd, const bool* modulatorsActive, bool firstRender) {
	using namespace virtual_analog_internal;
	const PairedSourceBlock& block = sound.pairedSourceBlock; // set up once for all the sound's voices

	// What's the same for every unison part: each unit's params and gain, ramped across the block, and its type. The
	// pitch, band limiting and state come per part, below
	std::array<OscillatorSetup, 2> setups;
	std::array<WarperSetup, 2> warpers;
	rampParams({.oscillators = &paramFinalValues[params::LOCAL_OSC_A_PHASE_WIDTH],
	            .shapes = &paramFinalValues[params::LOCAL_MODULATOR_0_FEEDBACK],
	            .warperPitches = &paramFinalValues[params::LOCAL_MODULATOR_0_PITCH_ADJUST],
	            .warperLevels = &paramFinalValues[params::LOCAL_MODULATOR_0_VOLUME],
	            .warperTimbres = &paramFinalValues[params::LOCAL_MODULATOR_0_PHASE_WIDTH]},
	           block, virtualAnalogLastTime, firstRender, setups, warpers);
	rampGains(amplitudes, amplitudesAtEnd, setups);
	for (int32_t i = 0; i < 2; i++) {
		setups[i].model = static_cast<Model>(block.models[i]);
		warpers[i].type = static_cast<WarpType>(block.warpTypes[modulatorsActive[i] ? 1 : 0][i]);
	}

	// A source at 0 all block (osc 2, in most sounds) is left out
	const std::array<bool, kNumSources> sounding{(amplitudes[0] | amplitudesAtEnd[0]) != 0,
	                                             (amplitudes[1] | amplitudesAtEnd[1]) != 0};

	// Mono, each part goes straight into oscBuffer: added to it, but for the first if it's to be overwritten. With
	// stereo unison each part goes to a spare row (oscBuffer has rows 0 and 1), then is panned in
	int32_t* const partRow = stereoUnison ? spareRenderingBuffer[2] : oscBuffer;
	const deluge::dsp::fixed::Buffer out =
	    deluge::dsp::typed_view(std::span<int32_t>{partRow, static_cast<size_t>(numSamples)});
	using deluge::dsp::fixed::analog::Output;
	Output output = (stereoUnison || overwrite) ? Output::REPLACE : Output::ADD;

	for (int32_t u = 0; u < sound.numUnison; u++) {
		VoiceUnisonPart& part = unisonParts[u];

		// Each part's own pitch and state. (Called for each source rather than looped over them: as a loop it keeps
		// five counters going for its two passes)
		const auto setUp = [&](int32_t s) __attribute__((always_inline)) -> const OscillatorSetup* {
			if (!sounding[s]) {
				return nullptr;
			}
			VoiceUnisonPartSource& source = part.sources[s];
			uint32_t increment = source.phaseIncrementStoredValue;
			// adjustPitch() is a call, so skipped when there's nothing to adjust (as usual)
			auto adjust = [&](int32_t adjustment) {
				return adjustment == kMaxSampleValue || adjustPitch(increment, adjustment);
			};
			const bool overallInRange = increment < 0x80000000u && adjust(overallPitchAdjust);
			const bool inRange = overallInRange && adjust(paramFinalValues[params::LOCAL_OSC_A_PITCH_ADJUST + s]);
			OscillatorSetup& setup = setups[s];
			setup.increment = inRange ? increment : 0;
			// A warped oscillator always: sync and FM can put its edges far above its own pitch
			setup.band_limit = warpers[s].type != WarpType::OFF || increment > block.bandLimitAbove;
			setup.state = (inRange && source.active) ? &source.oscAux.analog.oscillator : nullptr;
			return &setup;
		};
		const std::array<const OscillatorSetup*, 2> oscillators{setUp(0), setUp(1)};
		warpers[0].state = &part.sources[0].oscAux.analog.warper;
		warpers[1].state = &part.sources[1].oscAux.analog.warper;

		render_part(oscillators, warpers, out, output, scratch);
		if (!stereoUnison) {
			output = Output::ADD; // onto the part before
		}

		// Keep the phases the rest of the voice reads (retriggering, unison changes) in step
		for (int32_t s = 0; s < kNumSources; s++) {
			part.sources[s].oscPos = part.sources[s].oscAux.analog.oscillator.phase;
			part.modulatorPhase[s] = part.sources[s].oscAux.analog.warper.phase;
		}

		if (stereoUnison) {
			deluge::dsp::addPannedMonoToStereo(oscBuffer, partRow, numSamples, sound.unisonAmplitudeL[u],
			                                   sound.unisonAmplitudeR[u]);
		}
	}
}
