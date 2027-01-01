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

export module deluge.instruments.classic.audio.controls:source_levels;

import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.state;
import deluge.instruments.classic.types;

// global-module attachment: backend forward-declares these types; the cycle is removed in classic's rewrites
// NOLINTBEGIN(misc-use-internal-linkage): the block exports them; the check misses an export of a linkage block
export extern "C++" {
	namespace deluge::instruments::classic::audio::controls {

	/// @brief The source levels' de-zipper state, which FM and the dual-source engines share. The voice owns it and
	/// lends it to whichever engine plays the block, so after a mode change under a live voice the new engine ramps
	/// from the levels the last one left.
	struct SourceLevels {
		std::array<dsp::Q<31>, instruments::classic::types::kNumSources>
		    amplitudes_last_time{}; ///< Each source's amplitude at the last block's end
		std::array<uint32_t, instruments::classic::types::kNumSources>
		    wave_indexes_last_time{};       ///< Each source's wavetable index at the last block's end
		dsp::Q<28> filter_gain_last_time{}; ///< The filter gain the source amplitudes were last folded with

		/// @brief Takes this block's filter gain as the last one.
		/// @param first_render Whether this is the voice's first block.
		/// @param env0_attack The amplitude envelope's attack rate.
		/// @param filter_gain This block's filter gain.
		/// @return Whether the block's levels jump to their targets rather than ramping: on the first block for an
		/// instant attack, later whenever the filter gain changed.
		[[nodiscard]] bool take_filter_gain(bool first_render, int32_t env0_attack, dsp::Q<28> filter_gain) {
			const bool jumps = first_render ? env0_attack > instruments::classic::state::kInstantAttack
			                                : filter_gain_last_time != filter_gain;
			filter_gain_last_time = filter_gain;
			return jumps;
		}
	};

	} // namespace deluge::instruments::classic::audio::controls
}
// NOLINTEND(misc-use-internal-linkage)

export namespace deluge::instruments::classic::audio::controls {

/// @brief A source's level as the oscillators' VCAs take it: @p volume times the filters' gain, rounded, when there
/// are filters, else a sixteenth of @p volume.
/// @details Both are Q5.27 words, read as the Q0.31 level the VCAs step.
[[nodiscard]] constexpr dsp::Q<31> filtered_level(bool has_filters, dsp::Q<31> volume, dsp::Q<28> filter_gain) {
	return dsp::reinterpret_bits<dsp::Q<31>>(has_filters ? mul_r(volume, filter_gain) : as_floor<dsp::Q<27>>(volume));
}

} // namespace deluge::instruments::classic::audio::controls
