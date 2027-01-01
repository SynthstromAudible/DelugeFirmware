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

module;

#include "plugin/types/interpolation_mode.h"
#include "plugin/types/voice_priority.h"

/// @file
/// @brief A sound's settings as its voices play them.
export module deluge.instruments.classic.audio.voicing:sound_config;

import std.compat;
import deluge.dsp.fixed.pitch;
import deluge.instruments.classic.state;
import deluge.instruments.classic.types;
import :unison;

export namespace deluge::instruments::classic::audio::voicing {

/// @brief How a sound's voices are allocated and tuned.
struct Voicing {
	plugin::VoicePriority priority{plugin::VoicePriority::Medium}; ///< ranks the sound's voices for stealing
	instruments::classic::types::PolyphonyMode polyphony{instruments::classic::types::PolyphonyMode::Poly};
	uint8_t max_voices{8};
	int16_t transpose{0};      ///< the master transpose, semitones
	int8_t cents{0};           ///< the master fine tune, −50..50
	dsp::fixed::FineTune tune; ///< of @ref cents
	int8_t unison_detune{8};   ///< cents across the unison parts
	uint8_t unison_spread{0};  ///< how far the parts spread across the field
	UnisonLayout unison;
	bool operator==(const Voicing&) const = default;
};

/// @brief One FM modulator's tuning and retrigger phase.
struct ModulatorSettings {
	int16_t transpose{0};        ///< semitones
	int8_t cents{0};             ///< −50..50
	dsp::fixed::FineTune tune;   ///< of @ref cents
	uint32_t retrigger_phase{0}; ///< the phase a note starts at, a fraction of 2^32; kFreeRunningPhase = free-running
	bool operator==(const ModulatorSettings&) const = default;
};

/// @brief What the engines read: the mode, oscillator sync, each oscillator's retrigger phase, and FM's modulators.
struct EngineSettings {
	instruments::classic::types::SynthMode mode{instruments::classic::types::SynthMode::Subtractive};
	bool osc_sync{false};
	/// Each oscillator's retrigger phase, a fraction of 2^32; kFreeRunningPhase = free-running
	std::array<uint32_t, instruments::classic::types::kNumSources> osc_retrigger_phase{
	    instruments::classic::state::kFreeRunningPhase, instruments::classic::state::kFreeRunningPhase};
	std::array<ModulatorSettings, instruments::classic::types::kNumModulators> modulators{
	    ModulatorSettings{}, ModulatorSettings{.transpose = -12, .cents = 0, .tune = {}, .retrigger_phase = 0}};
	bool modulator1_to_modulator0{false}; ///< FM: modulator 1 modulates modulator 0 rather than the carriers
	bool operator==(const EngineSettings&) const = default;
};

/// @brief One oscillator's playback settings, as its voices play them.
struct SourceConfig {
	instruments::classic::types::OscType osc_type{
	    instruments::classic::types::OscType::Square}; ///< what the oscillator plays
	int32_t transpose{0};                              ///< semitones; a sample oscillator's ranges carry their own
	int32_t cents{0};                                  ///< a sample oscillator's ranges carry their own
	dsp::fixed::FineTune tune;                         ///< the cents as a phase-increment multiplier
	instruments::classic::types::SampleRepeatMode repeat_mode{instruments::classic::types::SampleRepeatMode::Cut};
	int32_t time_stretch_amount{0}; ///< a stretched sample's speed offset
	plugin::InterpolationMode interpolation_mode{plugin::InterpolationMode::Linear};
	bool pitch_and_speed_independent{false};
	bool reversed{false};
	bool operator==(const SourceConfig&) const = default;
};

/// @brief The DX7 engine's pitch as its voices play it.
struct Dx7Config {
	int32_t transpose{0};      ///< semitones
	dsp::fixed::FineTune tune; ///< its cents as a phase-increment multiplier
	bool operator==(const Dx7Config&) const = default;
};

} // namespace deluge::instruments::classic::audio::voicing

// global-module attachment: backend forward-declares this type; the cycle is removed in classic's rewrites
// NOLINTBEGIN(misc-use-internal-linkage): the block exports them; the check misses an export of a linkage block
export extern "C++" {
	namespace deluge::instruments::classic::audio::voicing {

	/// @brief A sound's settings as its voices play them, derived from its state in one place (DelugeSynth::derive).
	struct SoundConfig {
		Voicing voicing;
		EngineSettings engine;
		std::array<instruments::classic::state::LfoState, instruments::classic::types::kLfoSlots>
		    lfos{}; ///< each LFO's wave and sync; LFO1 and LFO3 run per sound, 2 and 4 per voice
		std::array<SourceConfig, instruments::classic::types::kNumSources>
		    sources{}; ///< each oscillator's playback settings
		Dx7Config dx7; ///< the DX7 engine's pitch (DX7 mode)
		std::array<instruments::classic::state::EnvelopeState, instruments::classic::types::kNumEnvelopes>
		    envelopes{}; ///< each envelope's mode, curve and follow input
		bool operator==(const SoundConfig&) const = default;
	};

	} // namespace deluge::instruments::classic::audio::voicing
}
// NOLINTEND(misc-use-internal-linkage)
