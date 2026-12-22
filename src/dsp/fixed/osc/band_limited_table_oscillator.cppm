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

export module deluge.dsp.fixed.osc:band_limited_table_oscillator;

import std;
import deluge.dsp.core;
import deluge.dsp.fixed.bandlimited;
import deluge.dsp.vector;
import :table_oscillator;

export namespace deluge::dsp::fixed {

/// @brief A band-limited wavetable oscillator, as a generator kernel: its coefficients pick the band of a
/// @ref BandlimitedTable for the pitch, and it renders that band as a @ref TableOscillator.
///
/// The band depends only on the pitch, which is fixed for the block, so it is selected once per configure; the rest
/// is exactly a TableOscillator over it, State and step included, so it composes with @ref SyncedOscillator for hard
/// sync. Configuring at a new pitch re-selects the band and keeps the phase, bit-identical to a fresh oscillator at
/// that pitch and phase.
///
/// Band selection and render rate are usually the same increment, but pulse-width waves render at a rewritten
/// (faster) increment while their band-limiting must still target the perceived pitch, so the settings carry the two
/// apart (see @ref Settings::selection_increment). The band ladder picks a band from an increment's word (its
/// magnitude), so it takes the increment raw.
struct BandLimitedTableOscillator {
	using value_type = Q<31>;                           ///< A sample.
	using step_type = QVec<31>;                         ///< Four samples per step.
	using Coefficients = TableOscillator::Coefficients; ///< The band selected, and the pitch.
	using State = TableOscillator::State;               ///< Where the oscillator stands.

	/// @brief The band set and the pitch.
	struct Settings {
		const BandlimitedTable* bands{}; ///< The wave's band set.
		UQ<32> increment{};              ///< The per-sample phase step.
		/// The pitch that picks the band: set it to the increment, unless the wave renders faster than the note it
		/// band-limits for (pulse-width waves: the band tracks the note, the phase advances at the pulse rate). Left at
		/// 0 it picks the lowest pitch's band, the fullest: a wave above that pitch then aliases.
		///
		/// TODO(behavior-changing, deferred): for non-square pulse-width waves this preserves a legacy
		/// quirk — the band is chosen from the pre-PW note (`selection_increment`) while the wave renders
		/// at the faster post-PW `increment`, so it is mildly *under*-band-limited and can alias a touch.
		/// This matches the original `get_table_number(phaseIncrementForCalculations)` behavior (which
		/// carried the same TODO) and is bit-exact; selecting on `increment` instead is arguably more
		/// correct but audibly changes every PW patch, so it must wait for a deliberate re-baseline.
		UQ<32> selection_increment{};
	};

	/// @brief The band for @p s's selection pitch, read at its increment.
	[[nodiscard]] static constexpr Coefficients coefficients(const Settings& s) {
		return TableOscillator::coefficients(
		    {.table = s.bands->select(s.selection_increment.raw()), .increment = s.increment});
	}

	/// @brief Jump the phase to @p phase. See @ref TableOscillator::seek.
	static constexpr void seek(State& s, UQ<32> phase) { TableOscillator::seek(s, phase); }

	/// @brief The next four samples of the selected band.
	[[nodiscard, gnu::always_inline]] static constexpr QVec<31> step(const Coefficients& c, const EmptyBlock& b,
	                                                                 State& s) {
		return TableOscillator::step(c, b, s);
	}
};
static_assert(generator_kernel<BandLimitedTableOscillator>, "a band-limited oscillator generates a block");
static_assert(!std::is_polymorphic_v<BandLimitedTableOscillator>,
              "a band-limited oscillator generates a block without a vptr");

} // namespace deluge::dsp::fixed
