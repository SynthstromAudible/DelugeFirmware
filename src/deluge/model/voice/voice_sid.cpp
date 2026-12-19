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
/// @brief SynthMode::SID's voice glue: two of the SID chip's oscillators (src/dsp/fixed/osc/sid) for each unison part.
///
/// - Osc s plays the sound's sidWaves[s] from the sidChips[s] chip's samples, at its pitch as the subtractive mode's
///   would be. Its osc type isn't read.
/// - Its pulse width param is the chip's 12-bit pulse width register: its menu's 0, the usual, is the square (2048),
///   its 50 the thinnest pulse (4095), as the subtractive mode's pulse goes. Patched below 0 the pulse widens the
///   other way, to none at all. Waves without the pulse don't read it (its menu isn't offered for them).
/// - Osc sync, as in the subtractive mode, is the chip's hard sync: osc 2 restarts as osc 1's top bit rises.
/// - sidRing[s] ring modulates osc s by the other oscillator, as the chip's voices are by their neighbours: its
///   triangles are flipped while the other's top bit is set. A silent oscillator still runs for the other's sync or
///   ring (Sound::isSourceActiveEverDisregardingMissingSample).
/// - Each oscillator is band limited above the subtractive mode's threshold, and whenever it's synced or ringed (their
///   jumps come at the other oscillator's rate, whatever its own pitch).

#include "definitions_cxx.hpp"
#include "dsp/fixed/osc/sid/oscillator.h"
#include "dsp/oscillators/basic_waves.h"
#include "dsp/stereo_pan.h"
#include "model/voice/voice.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include <algorithm>

extern int32_t spareRenderingBuffer[][SSI_TX_BUFFER_NUM_SAMPLES];

namespace params = deluge::modulation::params;

// Named rather than anonymous, in case this file joins a unity build
namespace sid_voice_internal {
using namespace deluge::dsp::fixed::sid;

/// A pulse width param's final value (a hybrid param's: 0 to 2^30 across its menu's 0 to 50) as the chip's register
constexpr uint32_t pulseWidthRegister(int32_t finalValue) {
	return static_cast<uint32_t>(std::clamp<int32_t>(2048 + (finalValue >> 19), 0, 4095));
}
static_assert(pulseWidthRegister(0) == 2048 && pulseWidthRegister(1 << 30) == 4095
              && pulseWidthRegister(-(1 << 30)) == 0);

/// One part's working memory, shared by every part of every voice: they render one after another
Scratch scratch;

} // namespace sid_voice_internal

void Voice::renderSid(const Sound& sound, int32_t* oscBuffer, int32_t numSamples, bool stereoUnison, bool overwrite,
                      int32_t overallPitchAdjust, const int32_t* amplitudes, const int32_t* amplitudesAtEnd,
                      bool sync) {
	using namespace sid_voice_internal;

	// The subtractive mode's rule for band limiting: low notes, and more of them the busier the CPU, go without
	const uint32_t bandLimitAbove =
	    deluge::dsp::detail::kTableNumberBounds[std::min<int32_t>(AudioEngine::cpuDireness + 5, 19)];

	// A source at 0 all block (osc 2, in most sounds) is left out, unless the other needs it for its sync or ring
	const std::array<bool, kNumSources> heard{(amplitudes[0] | amplitudesAtEnd[0]) != 0,
	                                          (amplitudes[1] | amplitudesAtEnd[1]) != 0};
	const std::array<bool, kNumSources> ringed{sound.sidRinged(0), sound.sidRinged(1)};
	const std::array<bool, kNumSources> needed{heard[0] || (heard[1] && (sync || ringed[1])),
	                                           heard[1] || (heard[0] && ringed[0])};

	// What's the same for every unison part. The pitch, band limiting and state come per part, below
	std::array<OscillatorSetup, kNumSources> setups;
	for (int32_t s = 0; s < kNumSources; s++) {
		// An amplitude is the gain the engine mixes at doubled, as in the virtual analog engine: a wave at full scale
		// (±1) comes out at half the amplitude, the level the subtractive mode's saw has
		setups[s] = {
		    .wave = sound.sidWaves[s],
		    .chip = sound.sidChips[s],
		    .increment = 0,
		    .pulse_width = pulseWidthRegister(paramFinalValues[params::LOCAL_OSC_A_PHASE_WIDTH + s]),
		    .ring = ringed[s],
		    .band_limit = false,
		    .gain_start = 0.f,
		    .gain_end = 0.f,
		    .state = nullptr,
		};
	}
	const std::array<float, kNumSources> gainStarts{static_cast<float>(amplitudes[0]) * 0.5f,
	                                                static_cast<float>(amplitudes[1]) * 0.5f};
	const std::array<float, kNumSources> gainEnds{static_cast<float>(amplitudesAtEnd[0]) * 0.5f,
	                                              static_cast<float>(amplitudesAtEnd[1]) * 0.5f};
	const std::array<bool, kNumSources> alwaysBandLimit{ringed[0], ringed[1] || sync};

	// Mono, each part goes straight into oscBuffer: added to it, but for the first if it's to be overwritten. With
	// stereo unison each part goes to a spare row (oscBuffer has rows 0 and 1), then is panned in. Either has room for
	// the block rounded up to 4, which render_pair() may write
	static_assert(SSI_TX_BUFFER_NUM_SAMPLES % 4 == 0);
	int32_t* const partRow = stereoUnison ? spareRenderingBuffer[2] : oscBuffer;
	const std::span<int32_t> out{partRow, static_cast<size_t>(numSamples)};
	using deluge::dsp::fixed::sid::Output;
	Output output = (stereoUnison || overwrite) ? Output::REPLACE : Output::ADD;

	for (int32_t u = 0; u < sound.numUnison; u++) {
		VoiceUnisonPart& part = unisonParts[u];

		std::array<const OscillatorSetup*, kNumSources> oscillators{};
		for (int32_t s = 0; s < kNumSources; s++) {
			VoiceUnisonPartSource& source = part.sources[s];
			if (!needed[s] || !source.active) {
				continue;
			}
			uint32_t increment = source.phaseIncrementStoredValue;
			// adjustPitch() is a call, so skipped when there's nothing to adjust (as usual)
			auto adjust = [&](int32_t adjustment) {
				return adjustment == kMaxSampleValue || adjustPitch(increment, adjustment);
			};
			const bool inRange = increment < 0x80000000u && adjust(overallPitchAdjust)
			                     && adjust(paramFinalValues[params::LOCAL_OSC_A_PITCH_ADJUST + s]);
			OscillatorSetup& setup = setups[s];
			// Pitched past half the sample rate, it holds where it is and isn't heard
			setup.increment = inRange ? increment : 0;
			setup.gain_start = inRange ? gainStarts[s] : 0.f;
			setup.gain_end = inRange ? gainEnds[s] : 0.f;
			setup.band_limit = alwaysBandLimit[s] || increment > bandLimitAbove;
			setup.state = &source.oscAux.sid;
			oscillators[s] = &setup;
		}

		render_pair(oscillators, sync, out, output, scratch);
		if (!stereoUnison) {
			output = Output::ADD; // onto the part before
		}

		// Keep the phases the rest of the voice reads (retriggering, unison changes) in step
		for (int32_t s = 0; s < kNumSources; s++) {
			if (oscillators[s] != nullptr) {
				part.sources[s].oscPos = part.sources[s].oscAux.sid.phase;
			}
		}

		if (stereoUnison) {
			deluge::dsp::addPannedMonoToStereo(oscBuffer, partRow, numSamples, sound.unisonAmplitudeL[u],
			                                   sound.unisonAmplitudeR[u]);
		}
	}
}
