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

export module deluge.dsp.fixed.vca:amplitude;

import std.compat;
import argon;
import deluge.dsp.core;
import deluge.dsp.vector;
import :ramp;

export namespace deluge::dsp::fixed {

/// @brief The voice VCA, as a mixer kernel: scales a raw wave block by a per-sample ramped amplitude and sums it into
/// the existing mix — `out = (raw * amp) + mix`.
///
/// The amplitude arrives as Q31 (each wave pre-shifts the voice's amplitude, see docs/dev/fixed_point.md, "Gain") and
/// is held at Q30, one fewer bit: four samples' amplitudes `amp + increment·{1,2,3,4}`, each reformatted. The doubling
/// multiply of a Q31 sample by the Q30 amplitude is Q30, summed into a mix read as Q30, as CrudeAmplitude's is. The
/// legacy `Oscillator::applyAmplitudeVectorToBuffer` computes the same bits.
///
/// As @ref SendAndVolume does with its gains, the coefficients hold the block's ramp and @ref prepare starts the loop
/// on it, so every block starts at the settings' amplitude: the voice builds its VCA for one block.
struct Amplitude {
	using value_type = Q<31>;   ///< A sample.
	using step_type = QVec<31>; ///< Four samples per step.

	/// @brief The block's ramp.
	struct Settings {
		Q<31> amplitude{}; ///< The starting amplitude (pre-shifted by the caller).
		Q<31> increment{}; ///< The per-sample amplitude step.
	};
	/// @brief The ramp, four samples at a time.
	struct Coefficients {
		/// The first four samples' amplitudes, `amp + increment·{1,2,3,4}` as integer multiples (wrapping), reformatted
		/// to Q30.
		QVec<30> start{};
		QVec<30> increment{}; ///< Four samples' rise at Q30: the Q31 increment × 4 is its bits × 2 read as Q30.
	};
	/// @brief Where the ramp stands.
	struct State {
		QVec<30> amplitude{}; ///< The next four samples' amplitudes.
	};

	/// @brief The settings for an amplitude @ref deluge::dsp::Ramp: its value and per-sample increment.
	[[nodiscard]] static constexpr Settings of(Ramp ramp) {
		return {.amplitude = ramp.value(), .increment = ramp.increment()};
	}

	/// @brief The ramp for @p s.
	[[nodiscard]] static constexpr Coefficients coefficients(const Settings& s) {
		return {.start = as_floor<QVec<30>>(QVec<31>::from_raw(
		            Argon<int32_t>{s.amplitude.raw()}.MultiplyAdd(s.increment.raw(), Argon<int32_t>::Iota(1)))),
		        .increment = QVec<30>::splat(reinterpret_bits<Q<30>>(scale_shl_wrap<1>(s.increment)))};
	}

	/// @brief Starts the block's ramp at the settings' amplitude.
	[[nodiscard, gnu::always_inline]] static constexpr EmptyBlock prepare(const Coefficients& c, State& s,
	                                                                      std::size_t /*n*/) {
		s.amplitude = c.start;
		return {};
	}

	/// @brief Four samples: @p raw (Q31) scaled by the advancing amplitude, summed with @p mix (Q30); the sum, Q30.
	[[nodiscard, gnu::always_inline]] static constexpr QVec<31> step(const Coefficients& c, const EmptyBlock& /*b*/,
	                                                                 State& s, QVec<31> raw, QVec<31> mix) {
		const QVec<30> scaled = mul_doubling_sat(s.amplitude, raw);
		s.amplitude = add_wrap(s.amplitude, c.increment);
		// The mix block holds Q30 words, the sum's format
		return reinterpret_bits<QVec<31>>(add_wrap(scaled, reinterpret_bits<QVec<30>>(mix)));
	}
};
static_assert(mixer_kernel<Amplitude>, "the VCA mixes a block");
static_assert(!std::is_polymorphic_v<Amplitude>, "the VCA mixes a block without a vptr");

} // namespace deluge::dsp::fixed
