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
/// params. In this mode those params' menus take the engine's names (menu_item/analog_sound.h).
///
/// | Unit       | timbre                      | colour                  | shape                   | feedback        |
/// |------------|-----------------------------|-------------------------|-------------------------|-----------------|
/// | Osc s      | Osc s PW ("Timbre", ±)      | Osc s wave index        | Osc s feedback ("Shape")| Osc s feedback  |
/// |            |                             | ("Colour", ±)           | for the saw             | ("Shape") for   |
/// |            |                             |                         |                         | the sine        |
/// | Warper m   | Mod m ratio ("Ratio") times | Mod m level ("Colour")  | Mod m feedback ("Shape")| (from shape)    |
/// |            | its pitch                   |                         |                         |                 |
///
/// - Osc s's type picks its core: sine for SINE, square for SQUARE, saw for SAW (modelFor()).
/// - Two controls each: the saw timbre and shape (its bend), the square timbre (its width) and colour (its body), the
///   sine colour (toward sin³) and shape (its feedback). The menus of the controls a core doesn't use aren't offered.
/// - Warper m does what Mod m's type says (Sound::analogWarpTypes): off, FM or ring mod (while its level is up), or
///   sync. Warper 1 warps osc 1; warper 2 warps osc 2, or warper 1 if "Mod2 dest" is Mod1.
/// - A warper's pitch is a ratio of its target's (Sound::analogWarpRatios). Sync swaps the two: the target sounds at
///   its own pitch, and the warper's ratio sets the pitch it's synced to (analog::SyncWarp).
/// - The scales match the FM mode's: a warper's level gives the same phase swing as that modulator's, and the
///   feedbacks the same cycles of phase per unit of output.

#include "arm_neon_shim.h"
#include "definitions_cxx.hpp"
#include "dsp/core/buffer_view.h"
#include "dsp/core/fast_math.h"
#include "dsp/fixed/osc/analog/part.h"
#include "dsp/oscillators/basic_waves.h"
#include "dsp/stereo_pan.h"
#include "model/voice/voice.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"

extern int32_t spareRenderingBuffer[][SSI_TX_BUFFER_NUM_SAMPLES];

namespace params = deluge::modulation::params;

// Named rather than anonymous, in case this file joins a unity build
namespace virtual_analog_internal {
using namespace deluge::dsp::fixed::analog;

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

/// The oscillator shape menu's value (carrier feedback, a linear param) at its top: twice the neutral value
constexpr float kFullShape = 2.f * 5931642.f;

/// Oscillator @p s's controls into @p controls, for its core @p model
[[gnu::always_inline]] inline void readOscillatorControls(VirtualAnalogControls& controls, int32_t s, Model model,
                                                          const std::array<int32_t, params::LOCAL_LAST>& values) {
	const int32_t shape = values[params::LOCAL_CARRIER_0_FEEDBACK + s];
	// The saw takes its shape menu as its shape, the sine as its feedback; the square doesn't use it (its menu isn't
	// offered), so neither, whatever it was left at
	const bool core_shape = model == Model::SAW;
	const bool feeds_back = model == Model::SINE;
	controls.oscillators[s] = {
	    // PW's and wave index's final values are hybrid params', ±2^30 at their menus' ends. In this mode their menus
	    // are the bipolar timbre and colour (osc::PulseWidth, osc::source::WaveIndex), so −1 to 1 with 0 in the
	    // middle: where a pulse width or wave index of 0, the usual, lands
	    .timbre = static_cast<float>(values[params::LOCAL_OSC_A_PHASE_WIDTH + s]) * 0x1p-30f,
	    .colour = static_cast<float>(values[params::LOCAL_OSC_A_WAVE_INDEX + s]) * 0x1p-30f,
	    .shape = core_shape ? std::min(static_cast<float>(shape) / kFullShape, 1.f) : 0.f,
	};
	// The FM mode feeds back (output · feedback) >> 32 in 2^-24ths of a cycle, of a ±2^31 output
	controls.oscillatorFeedback[s] = feeds_back ? static_cast<float>(shape) * 0x1p-25f : 0.f;
}

/// The warpers' controls into @p controls, from their ratios in @p block
void readWarperControls(VirtualAnalogControls& controls, const VirtualAnalogBlock& block,
                        const std::array<int32_t, params::LOCAL_LAST>& values) {
	for (int32_t m = 0; m < kNumModulators; m++) {
		controls.warpers[m] = {
		    // The ratio, times its pitch's patching (a factor, 2^24 for none)
		    .timbre =
		        block.ratios[m] * static_cast<float>(values[params::LOCAL_MODULATOR_0_PITCH_ADJUST + m]) * 0x1p-24f,
		    // The FM mode's modulator swings the phase ±level / 2^25 cycles: colour is that over FmWarp::kMaxDepth
		    .colour = static_cast<float>(values[params::LOCAL_MODULATOR_0_VOLUME + m]) * 0x1p-26f,
		    // And feeds back level / 2^25 cycles per unit of output: shape is that over FmWarp::kMaxFeedback
		    .shape = static_cast<float>(values[params::LOCAL_MODULATOR_0_FEEDBACK + m]) * 0x1p-23f,
		};
	}
}

/// @p params ramped from @p from to @p to. Written in place, field by field: building a BlockParams and copying it
/// over costs a copy every block, for every unit
[[gnu::always_inline]] inline void rampBetween(BlockParams& params, const VirtualAnalogControls::Unit& from,
                                               const VirtualAnalogControls::Unit& to) {
	params.timbre = {.start = from.timbre, .end = to.timbre};
	params.colour = {.start = from.colour, .end = to.colour};
	params.shape = {.start = from.shape, .end = to.shape};
}

/// One part's working memory, shared by every part of every voice: they render one after another
Scratch scratch;

/// Both warpers off, for the blocks (nearly all, in many sounds) that have none
constexpr std::array<WarperSetup, 2> kNoWarpers{};

} // namespace virtual_analog_internal

VirtualAnalogBlock virtualAnalogBlock(const Sound& sound) {
	using namespace virtual_analog_internal;
	VirtualAnalogBlock block{
	    .models = {util::to_underlying(modelFor(sound.sources[0].oscType)),
	               util::to_underlying(modelFor(sound.sources[1].oscType))},
	    .ratios = {},
	    // The subtractive mode's rule for band limiting: low notes, and more of them the busier the CPU, go without.
	    // Its table number must be at least cpuDireness + 6, so the increment must be past the bound of the table below
	    .bandLimitAbove = deluge::dsp::detail::kTableNumberBounds[std::min<int32_t>(AudioEngine::cpuDireness + 5, 19)],
	};
	for (int32_t m = 0; m < kNumModulators; m++) {
		const int32_t hundredths =
		    warpRatioHundredths(sound.analogWarpRatios[m], sound.modulatorTranspose[m], sound.modulatorCents[m]);
		block.ratios[m] = static_cast<float>(hundredths) * 0.01f;
	}
	return block;
}

void Voice::renderVirtualAnalog(const Sound& sound, int32_t* oscBuffer, int32_t numSamples, bool stereoUnison,
                                int32_t overallPitchAdjust, const int32_t* amplitudes,
                                const int32_t* amplitudeIncrements, const bool* modulatorsActive, bool firstRender) {
	using namespace virtual_analog_internal;
	const VirtualAnalogBlock& block = sound.analogBlock; // set up once for all the sound's voices

	// A source at 0 all block (osc 2, in most sounds) is left out entirely: its controls aren't even read
	const std::array<bool, kNumSources> sounding{amplitudes[0] != 0 || amplitudeIncrements[0] != 0,
	                                             amplitudes[1] != 0 || amplitudeIncrements[1] != 0};
	// Each warper's type this block: FM and ring only while its level is up, sync whenever it's chosen
	auto warpType = [&](int32_t m) {
		switch (sound.analogWarpTypes[m]) {
		case AnalogWarpType::FM:
			return modulatorsActive[m] ? WarpType::FM : WarpType::OFF;
		case AnalogWarpType::RING:
			return modulatorsActive[m] ? WarpType::RING : WarpType::OFF;
		case AnalogWarpType::SYNC:
			return WarpType::SYNC;
		case AnalogWarpType::OFF:
			break;
		}
		return WarpType::OFF;
	};
	const std::array<WarpType, kNumModulators> warpTypes{warpType(0), warpType(1)};
	const bool warped = warpTypes[0] != WarpType::OFF || warpTypes[1] != WarpType::OFF;
	// Which oscillators a warper is on: warper 1 warps osc 1, and warper 2 osc 2 unless it's set to warp warper 1
	const std::array<bool, kNumSources> warpedTarget{warpTypes[0] != WarpType::OFF,
	                                                 warpTypes[1] != WarpType::OFF && !sound.modulator1ToModulator0};

	// This block's controls. Only what's used is read. Something that wasn't in use last block starts from this block's
	// controls, not from whatever it had when it was last in use
	VirtualAnalogControls& last = virtualAnalogLastTime;
	VirtualAnalogControls now; // read below, for what's used
	for (int32_t s = 0; s < kNumSources; s++) {
		if (sounding[s] || firstRender) {
			readOscillatorControls(now, s, static_cast<Model>(block.models[s]), paramFinalValues);
			if (firstRender || !last.oscillatorsRead[s]) {
				last.oscillators[s] = now.oscillators[s];
				last.oscillatorFeedback[s] = now.oscillatorFeedback[s];
			}
		}
	}
	if (warped || firstRender) {
		readWarperControls(now, block, paramFinalValues);
		if (firstRender || !last.warpersRead) {
			last.warpers = now.warpers;
		}
	}

	// What's the same for every unison part. Filled in only for the sources that sound, field by field (as
	// rampBetween()); the pitch, band limiting and state come per part, below
	std::array<OscillatorSetup, 2> setups;
	for (int32_t s = 0; s < kNumSources; s++) {
		if (!sounding[s]) {
			continue;
		}
		OscillatorSetup& setup = setups[s];
		setup.model = static_cast<Model>(block.models[s]);
		rampBetween(setup.params, last.oscillators[s], now.oscillators[s]);
		setup.feedback = {.start = last.oscillatorFeedback[s], .end = now.oscillatorFeedback[s]};
		// Its amplitude as the gain the engine mixes it at: a wave at full scale (±1) comes out at half the amplitude,
		// the level the subtractive mode's saw has
		setup.gain = {.start = static_cast<float>(amplitudes[s]) * 0.5f,
		              .end = static_cast<float>(amplitudes[s] + (amplitudeIncrements[s] * numSamples)) * 0.5f};
	}

	// The warpers, the same for every part but their state
	std::array<WarperSetup, 2> warpers;
	if (warped) [[unlikely]] {
		for (int32_t m = 0; m < kNumModulators; m++) {
			WarperSetup& setup = warpers[m];
			setup.type = warpTypes[m];
			setup.target = m == 0 ? Target::OSC1 : (sound.modulator1ToModulator0 ? Target::WARP1 : Target::OSC2);
			rampBetween(setup.params, last.warpers[m], now.warpers[m]);
			setup.feedback_path = FeedbackPath::LAGGED; // TESTING: EXACT is the serial, one-sample-at-a-time loop
		}
	}

	// Mono, each part adds straight into oscBuffer. With stereo unison each part goes to a spare row (oscBuffer has
	// rows 0 and 1), then is panned in
	int32_t* const partRow = stereoUnison ? spareRenderingBuffer[2] : oscBuffer;
	const deluge::dsp::fixed::Buffer out =
	    deluge::dsp::typed_view(std::span<int32_t>{partRow, static_cast<size_t>(numSamples)});
	using deluge::dsp::fixed::analog::Output;
	const Output output = stereoUnison ? Output::REPLACE : Output::ADD;

	for (int32_t u = 0; u < sound.numUnison; u++) {
		VoiceUnisonPart& part = unisonParts[u];

		// Each part's own pitch and state
		std::array<const OscillatorSetup*, 2> oscillators{nullptr, nullptr};
		for (int32_t s = 0; s < kNumSources; s++) {
			if (!sounding[s]) {
				continue;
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
			setup.band_limit = warpedTarget[s] || increment > block.bandLimitAbove;
			setup.state = (inRange && source.active) ? &source.oscAux.analog.oscillator : nullptr;
			oscillators[s] = &setup;
		}

		if (warped) [[unlikely]] {
			warpers[0].state = &part.sources[0].oscAux.analog.warper;
			warpers[1].state = &part.sources[1].oscAux.analog.warper;
			render_part(oscillators, warpers, true, out, output, scratch);
		}
		else {
			render_part(oscillators, kNoWarpers, true, out, output, scratch);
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

	for (int32_t s = 0; s < kNumSources; s++) {
		if (sounding[s]) {
			last.oscillators[s] = now.oscillators[s];
			last.oscillatorFeedback[s] = now.oscillatorFeedback[s];
		}
		last.oscillatorsRead[s] = sounding[s];
	}
	if (warped) {
		last.warpers = now.warpers;
	}
	last.warpersRead = warped;
}
