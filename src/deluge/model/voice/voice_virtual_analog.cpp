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
/// params, so the mode can be played with the menus that already exist.
///
/// | Unit       | timbre                      | colour                  | shape                   | feedback        |
/// |------------|-----------------------------|-------------------------|-------------------------|-----------------|
/// | Osc s      | Osc s PW                    | Osc s wave index        | (none yet)              | Osc s feedback  |
/// | Warper m   | Mod m transpose + cents     | Mod m level             | Mod m feedback          | (from shape)    |
///
/// - Osc s's type picks its core: sine for SINE, saw for anything else.
/// - Warper m is FM while Mod m's level is up. Warper 1 warps osc 1; warper 2 warps osc 2, or warper 1 if "Mod2 dest"
///   is Mod1.
/// - The scales match the FM mode's: a warper's level gives the same phase swing as that modulator's, and the
///   feedbacks the same cycles of phase per unit of output.

#include "arm_neon_shim.h"
#include "definitions_cxx.hpp"
#include "dsp/core/buffer_view.h"
#include "dsp/fixed/osc/analog/part.h"
#include "dsp/stereo_pan.h"
#include "model/voice/voice.h"
#include "processing/sound/sound.h"

extern int32_t spareRenderingBuffer[][SSI_TX_BUFFER_NUM_SAMPLES];

namespace params = deluge::modulation::params;

// Named rather than anonymous, in case this file joins a unity build
namespace virtual_analog_internal {
using namespace deluge::dsp::fixed::analog;

float fromQ31(int32_t value) {
	return static_cast<float>(value) * 0x1p-31f;
}

VirtualAnalogControls readControls(const Sound& sound, const std::array<int32_t, params::LOCAL_LAST>& values) {
	VirtualAnalogControls controls;
	for (int32_t s = 0; s < kNumSources; s++) {
		controls.oscillators[s] = {
		    // PW's final value is a hybrid param's, 0 to 2^30 across the menu's 0 to 50: so 0 to 1
		    .timbre = static_cast<float>(values[params::LOCAL_OSC_A_PHASE_WIDTH + s]) * 0x1p-30f,
		    .colour = fromQ31(values[params::LOCAL_OSC_A_WAVE_INDEX + s]),
		};
		// The FM mode feeds back (output · feedback) >> 32 in 2^-24ths of a cycle, of a ±2^31 output
		controls.oscillatorFeedback[s] = static_cast<float>(values[params::LOCAL_CARRIER_0_FEEDBACK + s]) * 0x1p-25f;
	}
	for (int32_t m = 0; m < kNumModulators; m++) {
		const float semitones =
		    static_cast<float>(sound.modulatorTranspose[m]) + static_cast<float>(sound.modulatorCents[m]) * 0.01f;
		controls.warpers[m] = {
		    .timbre = semitones / (12.f * FmWarp::kRatioOctaves),
		    // The FM mode's modulator swings the phase ±level / 2^25 cycles: colour is that over FmWarp::kMaxDepth
		    .colour = static_cast<float>(values[params::LOCAL_MODULATOR_0_VOLUME + m]) * 0x1p-26f,
		    // And feeds back level / 2^25 cycles per unit of output: shape is that over FmWarp::kMaxFeedback
		    .shape = static_cast<float>(values[params::LOCAL_MODULATOR_0_FEEDBACK + m]) * 0x1p-23f,
		};
	}
	return controls;
}

BlockParams rampBetween(const VirtualAnalogControls::Unit& from, const VirtualAnalogControls::Unit& to) {
	return {
	    .timbre = {.start = from.timbre, .end = to.timbre},
	    .colour = {.start = from.colour, .end = to.colour},
	    .shape = {.start = from.shape, .end = to.shape},
	};
}

/// @p out (+)= @p in · amplitude / 2^30, the amplitude ramped from @p amplitude by @p increment each sample: a unit
/// at full scale (±2^30) comes out at the amplitude, as the subtractive mode's oscillators do. Rounds @p n up to 4
template <bool kAdd>
void mixAtAmplitude(int32_t* out, const int32_t* in, int32_t n, int32_t amplitude, int32_t increment) {
	int32x4_t amplitudes = {amplitude + increment, amplitude + 2 * increment, amplitude + 3 * increment,
	                        amplitude + 4 * increment};
	const int32x4_t step = vdupq_n_s32(increment * 4);
	for (int32_t i = 0; i < n; i += 4) {
		int32x4_t scaled = vshlq_n_s32(vqdmulhq_s32(vld1q_s32(in + i), amplitudes), 1);
		if constexpr (kAdd) {
			scaled = vaddq_s32(vld1q_s32(out + i), scaled);
		}
		vst1q_s32(out + i, scaled);
		amplitudes = vaddq_s32(amplitudes, step);
	}
}

/// One part's working memory, shared by every part of every voice: they render one after another
Scratch scratch;

} // namespace virtual_analog_internal

void Voice::renderVirtualAnalog(const Sound& sound, int32_t* oscBuffer, int32_t numSamples, bool stereoUnison,
                                int32_t overallPitchAdjust, const int32_t* amplitudes,
                                const int32_t* amplitudeIncrements, const bool* modulatorsActive, bool firstRender) {
	using namespace virtual_analog_internal;

	const VirtualAnalogControls now = readControls(sound, paramFinalValues);
	if (firstRender) {
		virtualAnalogLastTime = now;
	}
	const VirtualAnalogControls& last = virtualAnalogLastTime;

	// Each oscillator renders into its own spare row; oscBuffer has rows 0 and 1
	int32_t* const rows[kNumSources] = {spareRenderingBuffer[2], spareRenderingBuffer[3]};
	const std::array<deluge::dsp::fixed::Buffer, 2> out{
	    deluge::dsp::typed_view(std::span<int32_t>{rows[0], static_cast<size_t>(numSamples)}),
	    deluge::dsp::typed_view(std::span<int32_t>{rows[1], static_cast<size_t>(numSamples)}),
	};

	bool sounding[kNumSources];
	for (int32_t s = 0; s < kNumSources; s++) {
		sounding[s] = amplitudes[s] != 0 || amplitudeIncrements[s] != 0;
	}

	for (int32_t u = 0; u < sound.numUnison; u++) {
		VoiceUnisonPart& part = unisonParts[u];

		std::array<OscillatorSetup, 2> oscillators;
		for (int32_t s = 0; s < kNumSources; s++) {
			VoiceUnisonPartSource& source = part.sources[s];
			uint32_t increment = source.phaseIncrementStoredValue;
			const bool inRange = increment < 0x80000000u && adjustPitch(increment, overallPitchAdjust)
			                     && adjustPitch(increment, paramFinalValues[params::LOCAL_OSC_A_PITCH_ADJUST + s]);
			oscillators[s] = {
			    .model = sound.sources[s].oscType == OscType::SINE ? Model::SINE : Model::SAW,
			    .increment = inRange ? increment : 0,
			    .params = rampBetween(last.oscillators[s], now.oscillators[s]),
			    .feedback = {.start = last.oscillatorFeedback[s], .end = now.oscillatorFeedback[s]},
			    .state = (inRange && source.active && sounding[s]) ? &source.oscAux.analog.oscillator : nullptr,
			};
		}

		std::array<WarperSetup, 2> warpers;
		for (int32_t m = 0; m < kNumModulators; m++) {
			Target target = m == 0 ? Target::OSC1 : Target::OSC2;
			if (m == 1 && sound.modulator1ToModulator0) {
				target = Target::WARP1;
			}
			warpers[m] = {
			    .type = modulatorsActive[m] ? WarpType::FM : WarpType::OFF,
			    .target = target,
			    .params = rampBetween(last.warpers[m], now.warpers[m]),
			    .state = &part.sources[m].oscAux.analog.warper,
			};
		}

		render_part(oscillators, warpers, true, out, scratch);

		// Keep the phases the rest of the voice reads (retriggering, unison changes) in step
		for (int32_t s = 0; s < kNumSources; s++) {
			part.sources[s].oscPos = part.sources[s].oscAux.analog.oscillator.phase;
			part.modulatorPhase[s] = part.sources[s].oscAux.analog.warper.phase;
		}

		// Both oscillators at their amplitudes, into this part's mono mix in row 2
		mixAtAmplitude<false>(rows[0], rows[0], numSamples, amplitudes[0], amplitudeIncrements[0]);
		mixAtAmplitude<true>(rows[0], rows[1], numSamples, amplitudes[1], amplitudeIncrements[1]);

		if (stereoUnison) {
			deluge::dsp::addPannedMonoToStereo(oscBuffer, rows[0], numSamples, sound.unisonAmplitudeL[u],
			                                   sound.unisonAmplitudeR[u]);
		}
		else {
			for (int32_t i = 0; i < numSamples; i++) {
				oscBuffer[i] += rows[0][i];
			}
		}
	}

	virtualAnalogLastTime = now;
}
