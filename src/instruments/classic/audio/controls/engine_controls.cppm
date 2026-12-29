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

export module deluge.instruments.classic.audio.controls:engine_controls;

import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.types;

// global-module attachment: backend forward-declares these types; the cycle is removed in classic's rewrites
// NOLINTBEGIN(misc-use-internal-linkage): the block exports them; the check misses an export of a linkage block
export extern "C++" {
	namespace deluge::instruments::classic::audio::controls {

	/// @brief What the voice derives each block for a dual-source engine from its params; the engine reads no param
	/// plane.
	struct DualSourceControls {
		std::array<dsp::Q<31>, instruments::classic::types::kNumSources> volume{};       ///< Each source's volume param
		std::array<dsp::Q<24>, instruments::classic::types::kNumSources> pitch_adjust{}; ///< Each source's pitch adjust
		std::array<int32_t, instruments::classic::types::kNumSources>
		    phase_width{}; ///< Each source's pulse width param (a DX7's amplitude modulation)
		std::array<int32_t, instruments::classic::types::kNumSources>
		    wave_index{}; ///< Each source's wavetable index param
		/// Per source: a source that can change during the note modulates a sample's pitch, so it is not cached.
		std::array<bool, instruments::classic::types::kNumSources> pitch_mod_disallows_cache{};
		dsp::Q<31> noise_volume{}; ///< The noise volume param
		int32_t env0_attack{}; ///< The amplitude envelope's attack param (an instant attack takes the levels at once)
		dsp::Q<28> filter_gain{};          ///< The gain the filters' configuration asks of what goes in (2^28 is unity)
		dsp::Q<24> overall_pitch_adjust{}; ///< The voice's pitch adjust, bend and portamento
		uint32_t porta_envelope_pos{};     ///< The voice's portamento position; kNoPorta when not gliding
		int32_t priority_rating{};         ///< The voice's cull rating
		int32_t note_code{};               ///< The note after arpeggiation
		bool first_render{};               ///< The voice's first block since its note started
		bool stereo_unison{};              ///< The unison parts are spread across the stereo field
	};

	/// @brief What the voice derives each block for the DX7 engine from its params; the engine reads no param plane.
	struct Dx7Controls {
		dsp::Q<31> volume{};       ///< The DX7's level param
		dsp::Q<24> pitch_adjust{}; ///< The DX7's pitch adjust
		int32_t amp_mod{};         ///< The DX7's amplitude-modulation param
		int32_t env0_attack{};    ///< The amplitude envelope's attack param (an instant attack takes the level at once)
		dsp::Q<28> filter_gain{}; ///< The gain the filters' configuration asks of what goes in (2^28 is unity)
		dsp::Q<24> overall_pitch_adjust{}; ///< The voice's pitch adjust, bend and portamento
		int32_t note_code{};               ///< The note after arpeggiation
		bool first_render{};               ///< The voice's first block since its note started
		bool stereo_unison{};              ///< The unison parts are spread across the stereo field
		bool in_stereo{};                  ///< The DX7 renders into a stereo buffer (the voice spreads its unison)
	};

	/// @brief What the voice derives each block for FM from its params; the engine reads no param plane.
	struct FmControls {
		std::array<dsp::Q<31>, instruments::classic::types::kNumSources>
		    carrier_volume{}; ///< Each carrier's (source's) volume param
		std::array<dsp::Q<24>, instruments::classic::types::kNumSources>
		    carrier_pitch_adjust{}; ///< Each carrier's pitch adjust
		std::array<dsp::Q<31>, instruments::classic::types::kNumSources>
		    carrier_feedback{}; ///< Each carrier's feedback param
		std::array<int32_t, instruments::classic::types::kNumSources>
		    wave_index{}; ///< Each source's wavetable index (kept for the levels)
		std::array<dsp::Q<31>, instruments::classic::types::kNumModulators>
		    modulator_volume{}; ///< Each modulator's volume param
		std::array<dsp::Q<24>, instruments::classic::types::kNumModulators>
		    modulator_pitch_adjust{}; ///< Each modulator's pitch adjust
		std::array<dsp::Q<31>, instruments::classic::types::kNumModulators>
		    modulator_feedback{}; ///< Each modulator's feedback param
		dsp::Q<31>
		    overall_osc_amplitude{}; ///< The voice's amplitude, compensated for unison, worked into the carriers'
		int32_t env0_attack{}; ///< The amplitude envelope's attack param (an instant attack takes the levels at once)
		dsp::Q<28> filter_gain{};          ///< The gain the filters' configuration asks of what goes in (2^28 is unity)
		dsp::Q<24> overall_pitch_adjust{}; ///< The voice's pitch adjust, bend and portamento
		bool first_render{};               ///< The voice's first block since its note started
		bool stereo_unison{};              ///< The unison parts are spread across the stereo field
	};

	} // namespace deluge::instruments::classic::audio::controls
}
// NOLINTEND(misc-use-internal-linkage)
