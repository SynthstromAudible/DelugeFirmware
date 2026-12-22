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

#include "base/constexpr_for.h"

export module deluge.dsp.fixed.osc:table_oscillator;

import std.compat;
import argon;
import deluge.dsp.core;
import deluge.dsp.fixed.bandlimited;
import deluge.dsp.vector;

export namespace deluge::dsp::fixed {

/// @brief A wavetable oscillator, as a generator kernel: it advances its UQ32 phase and reads a @ref Table with 4-lane
/// linear interpolation. Backs the band-limited saw / square / triangle / analog waves (only the Table differs).
///
/// The step is the exact legacy `waveRenderingFunctionGeneral` math — the same per-lane {value, value+1} read and
/// `value + (next-value)·fraction` interpolation — so it is bit-exact, raw (no amplitude/mix; that is the Amplitude
/// kernel's job). The phase pre-increments, as @ref deluge::dsp::Phasor::advance does. A block that is not a lane
/// multiple ends with a whole vector step, so the phase advances by whole vectors.
struct TableOscillator {
	using value_type = Q<31>;   ///< A sample.
	using step_type = QVec<31>; ///< Four samples per step.

	/// @brief The table and the pitch.
	struct Settings {
		Table table{};      ///< The band read.
		UQ<32> increment{}; ///< The per-sample phase step.
	};
	/// @brief The table's samples and size, and the pitch.
	struct Coefficients {
		const int16_t* samples{}; ///< The table's first entry.
		int32_t magnitude{};      ///< log2 of the table's size.
		UQ<32> increment{};       ///< The per-sample phase step.
	};
	/// @brief Where the oscillator stands.
	struct State {
		UQ<32> phase{}; ///< The phase last stepped to.
	};

	/// @brief The table and pitch for @p s. Configuring keeps the phase: a pitch or band change between blocks.
	[[nodiscard]] static constexpr Coefficients coefficients(const Settings& s) {
		return {.samples = s.table.samples.data(), .magnitude = s.table.magnitude, .increment = s.increment};
	}

	/// @brief Jump the phase to @p phase (a hard-sync reset between windows, or a voice's persisted phase).
	static constexpr void seek(State& s, UQ<32> phase) { s.phase = phase; }

	/// @brief The next four samples.
	[[nodiscard, gnu::always_inline]] static constexpr QVec<31> step(const Coefficients& c, const EmptyBlock& /*b*/,
	                                                                 State& s) {
		// Per lane: the high bits of the phase pick a table entry, the next bits are the
		// interpolation fraction. `value_pair` packs {entry, next entry} into one 32-bit word.
		Argon<uint32_t> value_pair = 0U;
		ArgonHalf<uint16_t> fraction = 0U;

		base::constexpr_for<0, 4, 1>([&]<int i> [[gnu::always_inline]] {
			s.phase = add_wrap(s.phase, c.increment);
			uint32_t phase = s.phase.raw();
			fraction[i] = phase >> (32 - 16 - c.magnitude);
			uint32_t index = phase >> (32 - c.magnitude);
			// Read the {entry, next-entry} interpolation pair as one word (the table is flat
			// int16, so `index << 1` is the byte offset of entry `index`). `index` is phase-driven, so
			// it is odd half the time and the word is then 2 (mod 4): a `uint32_t*` would promise a
			// 4-byte alignment we do not have, and on ARM the compiler may satisfy that promise with an
			// alignment-qualified NEON lane load (`vld1.32 {d0[0]}, [r0 :32]`) that faults on the
			// unaligned half regardless of SCTLR.A. Copying the bytes states the true alignment and
			// still loads in one instruction.
			uint32_t pair;
			std::memcpy(&pair, reinterpret_cast<const std::byte*>(c.samples) + (index << 1), sizeof(pair));
			value_pair[i] = pair;
		});

		// Linear interpolation: entry + (next − entry) × fraction, Q31 of the Q15 table. The phase's 16 bits below the
		// index, halved, are a non-negative Q15 weight; the slope wraps, and the doubled product saturates into the
		// entry at Q31.
		const auto weight = Q16Half<15>::from_raw((fraction >> 1).As<int16_t>());
		const auto pairs = Q16x2Vec<15>::from_raw(value_pair);
		const Q16Half<15> entry = pairs.lo();
		const Q16Half<15> slope = sub_wrap(pairs.hi(), entry);
		return mla_doubling_wide_sat(from_q16(entry), slope, weight);
	}
};
static_assert(generator_kernel<TableOscillator>, "a table oscillator generates a block");
static_assert(!std::is_polymorphic_v<TableOscillator>, "a table oscillator generates a block without a vptr");

} // namespace deluge::dsp::fixed
