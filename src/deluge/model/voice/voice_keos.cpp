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
/// @brief SynthMode::KEOS's voice glue: the Keos engine (src/dsp/keos, the user's own spectral-hybrid code) driven
/// from the Deluge's voice. The engine owns one note's state per Voice; this file maps the voice's resolved param
/// values onto the engine's patch and renders Q31 straight into the oscBuffer (the engine's renderQ31 /
/// renderMonoQ31 convert each sample and store or accumulate over the Deluge's noise, skipping a float scratch).
///
/// The boundary with the Deluge's voice pipeline (phase 2 — the real param set replaces the stub below):
/// - Amplitude: the Deluge's envelope 0 × LOCAL_VOLUME (overallOscAmplitude, applied after the filter) gates the
///   sound; the engine's own amp and filter envelopes run neutral (a gate that never closes on its own), so there's
///   no double-enveloping and no note-off hook yet.
/// - Filter: Sound::setSynthMode() switches the Deluge's filters off entering the mode, so the sound passes only
///   through the engine's SVF; the LPF knobs stand in for its cutoff and resonance until the mode's own params land.
/// - Levels: the engine owns them (o1 level, volume, velocity); the Deluge's source amplitude ramps and pitch
///   adjust don't apply, and unison is pinned to 1 (the engine's voice is one note's state).
/// - Stereo: the voice's Width knob up and a stereo output (headphones/line-out) render the engine's side pair per
///   channel into an interleaved stereo oscBuffer, consumed like stereo unison's; width 0 or a mono output keeps
///   the mono path, bit-identical to the old render.

#include "definitions_cxx.hpp"
#include "dsp/keos/keos_engine.h"
#include "model/voice/voice.h"
#include "processing/sound/sound.h"
#include <algorithm>
#include <cstring>

namespace params = deluge::modulation::params;

namespace {

/// Build the shared tables (the MIDI->Hz table, the filter's tan table, the wavetable ladder) once at boot, before
/// any voice renders. The engine has no Deluge dependencies, so this is all it needs.
struct KeosBootInit {
	KeosBootInit() { keos::init(kSampleRate); }
};
KeosBootInit keosBootInit;

/// Map the voice's resolved param values onto the engine's patch. The unipolar params' final values span 0..2^30
/// over the whole knob (functions.cpp), scaled here to the engine's 0..127 bytes — 0..511 for shape — so no half of
/// a knob is dead (AGENTS.md §3.1). Sub octave and filter type arrive already in their engine ranges.
///
/// What stays fixed: the oscillator's start phase and pan (the voice pans at the sound level) — the Deluge's mod
/// matrix drives the params that are exposed instead. The engine's amp envelope runs as a neutral gate: the
/// Deluge's envelope 0 × LOCAL_VOLUME (overallOscAmplitude, applied after the filter) shapes the amplitude, so it
/// must not double-envelope it. The noise is the Deluge's (LOCAL_NOISE_VOLUME, rendered into oscBuffer before the
/// engine), so the engine's noise stays off.
keos::KeosParams keosParamsFromFinalValues(const std::array<int32_t, params::LOCAL_LAST>& pfv) {
	keos::KeosParams p{};
	auto to127 = [](int32_t v) { return (uint8_t)std::clamp<int32_t>(v >> 23, 0, 127); };
	auto to511 = [](int32_t v) { return (uint16_t)std::clamp<int32_t>(v >> 21, 0, 511); };

	p.o1_shape = to511(pfv[params::LOCAL_KEOS_SHAPE_A]);
	p.o1_level = to127(pfv[params::LOCAL_KEOS_LEVEL_A]);
	p.o1_octave = (int8_t)pfv[params::LOCAL_KEOS_OCTAVE]; // already -2..+2
	p.o1_pan = 64;

	p.o1_fold = to127(pfv[params::LOCAL_KEOS_FOLD_A]);
	p.o1_drive = to127(pfv[params::LOCAL_KEOS_DRIVE_A]);

	p.sub_lvl = to127(pfv[params::LOCAL_KEOS_SUB_LEVEL]);
	p.sub_oct = (int8_t)pfv[params::LOCAL_KEOS_SUB_OCTAVE];   // already -2..0
	p.sub_shape = (uint8_t)pfv[params::LOCAL_KEOS_SUB_SHAPE]; // already 0..5

	p.filt_type = (uint8_t)pfv[params::LOCAL_KEOS_FILTER_TYPE]; // already 0..3
	p.filt_cutoff = to127(pfv[params::LOCAL_KEOS_CUTOFF]);
	p.filt_reso = to127(pfv[params::LOCAL_KEOS_RESONANCE]);
	p.filt_key = to127(pfv[params::LOCAL_KEOS_KEY_FOLLOW]);
	p.filt_env = 64; // none

	p.exc_amt = to127(pfv[params::LOCAL_KEOS_AIR_AMOUNT]);
	p.exc_tone = to127(pfv[params::LOCAL_KEOS_AIR_TONE]);

	// The pseudo-unison: MIX 0 (the default) skips the engine's whole module; the copy's detune and Haas time
	// are independent knobs on top of it
	p.uni_mix = to127(pfv[params::LOCAL_KEOS_UNISON_MIX]);
	p.uni_detune = to127(pfv[params::LOCAL_KEOS_UNISON_DETUNE]);
	p.uni_haas = to127(pfv[params::LOCAL_KEOS_UNISON_HAAS]);
	p.uni_drift = to127(pfv[params::LOCAL_KEOS_UNI_DRIFT]);   // centre (knob 25) = byte 63 = 0.8 Hz
	p.uni_oct = (int8_t)pfv[params::LOCAL_KEOS_UNI_OCT];      // already -1..+1
	p.uni_shape = (int16_t)pfv[params::LOCAL_KEOS_UNI_SHAPE]; // already -256..+256
	p.analog = to127(pfv[params::LOCAL_KEOS_ANALOG]);
	p.width = to127(pfv[params::LOCAL_KEOS_WIDTH]); // 0 = mono (today's tight sound); up = the side pair

	// Neutral gates: the Deluge's envelope 0 × LOCAL_VOLUME is the amplitude
	p.aenv_a = 0;
	p.aenv_d = 0;
	p.aenv_s = 127;
	p.aenv_r = 0;
	p.fenv_a = 0;
	p.fenv_d = 0;
	p.fenv_s = 127;
	p.fenv_r = 0;
	p.volume = 127;
	return p;
}

} // namespace

void Voice::keosNoteOn(int32_t note, uint8_t velocity) {
	keos::noteOn(&keos_, keosParamsFromFinalValues(paramFinalValues), note, velocity);
}

void Voice::renderKeos(const Sound& sound, int32_t* oscBuffer, int32_t numSamples, bool stereo, bool overwrite,
                       int32_t overallPitchAdjust, const int32_t* amplitudes, const int32_t* amplitudesAtEnd) {
	// The engine owns its levels and its pitch (it renders from the note), so the voice's source amplitude ramps and
	// the pitch adjust don't apply here
	(void)sound;
	(void)overallPitchAdjust;
	(void)amplitudes;
	(void)amplitudesAtEnd;

	// Nothing sounding: the buffer is this engine's to clear, as renderPhysical() clears it for a partless voice
	if (!keos_.active) [[unlikely]] {
		if (overwrite) {
			std::memset(oscBuffer, 0, numSamples * (stereo ? 2 : 1) * sizeof(int32_t));
		}
		return;
	}

	const keos::KeosParams p = keosParamsFromFinalValues(paramFinalValues);

	if (stereo) {
		// The voice's Width knob is up and the output is stereo: the engine's side pair renders per channel (the
		// filtered core stays identical in both), converted to Q31 and interleaved straight into oscBuffer. The
		// engine stores (=) or accumulates (+=) over the Deluge's noise per @p overwrite — no float scratch, no
		// separate convert loop.
		keos::renderQ31(&keos_, p, numSamples, oscBuffer, overwrite);
	}
	else {
		// Render mono: width 0 (or a mono output), so the engine's stereo split and the side pair would be wasted
		// work — renderMono collapses it (the two pan gains averaged) in one pass, and skips the side entirely
		keos::renderMonoQ31(&keos_, p, numSamples, oscBuffer, overwrite);
	}
}