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

#pragma once

#include "dsp/core/kernel.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/math/param_ramp.h"
#include "dsp/float/math/sine.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <tuple>

/// @file
/// @brief fp::HarmonicBank<K>: MI's additive bank of K consecutive harmonics by a Chebyshev-style recurrence, in
/// float, written once over its value type.
namespace deluge::dsp::fp {

/// @brief K consecutive harmonics of one phase, from `first_harmonic` up, each at its own ramped amplitude, summed in
/// order. Generator; one output.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License): MI's
/// HarmonicOscillator. With x = sin(2π·phase) (@ref sine_unit), each next harmonic is 2x·current − previous, seeded
/// from cos(2π(k − 1)·phase) and sin(2πk·phase) for the first harmonic k; the harmonics come out in alternating
/// phases, as MI's. Each amplitude is scaled by 1 − 2·min(f·h, 0.5), MI's fade towards Nyquist, so a harmonic
/// at or past it is silent. Frequency and amplitudes ramp per sample (@ref ramp_next). The recurrence needs
/// consecutive harmonics, so a sparse spectrum (an organ's 1, 2, 3, 4, 6, 8 …) is a run with zeros in it.
///
/// **Placements.** `Poly<HarmonicBank<24>, 4>` runs four voices, one per lane (lanes as voices). One voice's 24
/// harmonics across the four lanes is `Bank<HarmonicBankStride4<6>, 4, mix::Sum>` (lanes as harmonics), configured
/// by @ref deinterleave_harmonics.
template <std::size_t K>
requires(K > 0)
struct HarmonicBank {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// The highest first harmonic: phase·k stays well inside @ref sine_unit's range.
	static constexpr uint32_t kHighestFirstHarmonic = 65536;

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 frequency = 0.01F;           ///< f0/fs, clamped to [1e-6, 0.25]; NaN takes the lower bound.
		uint32_t first_harmonic = 1;     ///< The lowest harmonic's number, clamped to [1, 65536].
		std::array<f32, K> amplitudes{}; ///< Harmonic first_harmonic + i's amplitude, clamped to [0, 1]; NaN takes 0.
	};

	/// @brief The frequency, the first harmonic and the faded amplitudes this block ramps to, over V.
	template <class V>
	struct CoefficientsT {
		V frequency{};                 ///< f0/fs.
		V first_harmonic{};            ///< An integer held in a float.
		std::array<V, K> amplitudes{}; ///< The targets, faded towards Nyquist.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&CoefficientsT::frequency, &CoefficientsT::first_harmonic, &CoefficientsT::amplitudes};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The phase and the ramps' values, over V. StateT{} is silence at phase 0.
	template <class V>
	struct StateT {
		V phase{};                     ///< In [0, 1).
		V frequency{};                 ///< The ramped frequency.
		std::array<V, K> amplitudes{}; ///< The ramped amplitudes.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::phase, &StateT::frequency, &StateT::amplitudes};
	};
	using State = StateT<f32>;

	/// @brief The ramps' per-sample steps, over V.
	template <class V>
	struct BlockT {
		V frequency;                 ///< Its step.
		std::array<V, K> amplitudes; ///< Their steps.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped settings, each amplitude faded by 1 − 2·min(f·h, 0.5).
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		Coefficients c{};
		c.frequency = settings.frequency >= 1e-6F ? std::min(settings.frequency, 0.25F) : 1e-6F;
		const uint32_t first = std::clamp<uint32_t>(settings.first_harmonic, 1, kHighestFirstHarmonic);
		c.first_harmonic = static_cast<f32>(first);
		for (std::size_t i = 0; i < K; ++i) {
			const f32 a = settings.amplitudes[i] >= 0.F ? std::min(settings.amplitudes[i], 1.F) : 0.F;
			const f32 f = std::min(c.frequency * static_cast<f32>(first + i), 0.5F);
			c.amplitudes[i] = a * (1.F - (f * 2.F));
		}
		return c;
	}

	/// @brief The ramps' steps to this block's targets over @p n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		const f32 inv_n = ramp_inverse(n);
		BlockT<V> b;
		b.frequency = ramp_step(c.frequency, s.frequency, inv_n);
		for (std::size_t i = 0; i < K; ++i) {
			b.amplitudes[i] = ramp_step(c.amplitudes[i], s.amplitudes[i], inv_n);
		}
		return b;
	}

	/// @brief One sample over V.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V one{1.F};
		const V phase = s.phase + ramp_next(s.frequency, b.frequency);
		s.phase = select(phase >= one, phase - one, phase);
		const V two_x = V{2.F} * sine_unit_nowrap(s.phase);
		V previous = sine_unit((s.phase * (c.first_harmonic - one)) + V{0.25F});
		V current = sine_unit(s.phase * c.first_harmonic);
		V sum{0.F};
		for (std::size_t i = 0; i < K; ++i) {
			sum = sum + (ramp_next(s.amplitudes[i], b.amplitudes[i]) * current);
			const V next = (two_x * current) - previous;
			previous = current;
			current = next;
		}
		return sum;
	}
};

static_assert(generator_kernel<HarmonicBank<24>>);

/// @brief P harmonics of one phase, every fourth one, from `first_harmonic` up: one lane's share of a HarmonicBank<4P>
/// whose harmonics are dealt across four lanes. Generator; one output.
/// @details The serial bank's harmonic k + j (k its first) is sin((k + j)·θ − j·π/2), θ = 2π·phase. Lane l carries
/// j = l, l + 4, l + 8, …, all at the one phase offset l·π/2, so it steps by cos((m + 4)θ − ψ) …: each next harmonic is
/// 2·cos(4θ)·current − previous, seeded from sin(m·θ − ψ) and sin((m − 4)·θ − ψ) by @ref sine_unit, with m the lane's
/// first harmonic and ψ = `quarter`·π/2. The frequency, phase and amplitude ramps are the serial bank's arithmetic, so
/// the four lanes' sum differs from the serial bank only in the recurrence's rounding and the order of the sum (within
/// 2e-5 over 10 s; each placement has its own digest record). `Bank<HarmonicBankStride4<6>, 4, mix::Sum>` is one
/// voice's 24 harmonics as 6 pack steps per sample.
template <std::size_t P>
requires(P > 0)
struct HarmonicBankStride4 {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// @brief What the owner sets for one lane, once per block: see @ref deinterleave_harmonics.
	struct Settings {
		f32 frequency = 0.01F;           ///< f0/fs, clamped to [1e-6, 0.25]; NaN takes the lower bound.
		uint32_t first_harmonic = 1;     ///< This lane's lowest harmonic, clamped to [1, 65536].
		uint32_t quarter = 0;            ///< The phase offset, in quarter cycles behind: the lane's index, 0 … 3.
		std::array<f32, P> amplitudes{}; ///< Harmonic first_harmonic + 4j's amplitude, clamped to [0, 1]; NaN takes 0.
	};

	/// @brief The frequency, the first harmonic, the offset and the faded amplitudes, over V.
	template <class V>
	struct CoefficientsT {
		V frequency{};                 ///< f0/fs.
		V first_harmonic{};            ///< An integer held in a float.
		V offset{};                    ///< quarter/4, in cycles.
		std::array<V, P> amplitudes{}; ///< The targets, faded towards Nyquist.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::frequency, &CoefficientsT::first_harmonic,
		                                          &CoefficientsT::offset, &CoefficientsT::amplitudes};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The phase and the ramps' values, over V, as HarmonicBank's.
	template <class V>
	struct StateT {
		V phase{};                     ///< In [0, 1).
		V frequency{};                 ///< The ramped frequency.
		std::array<V, P> amplitudes{}; ///< The ramped amplitudes.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::phase, &StateT::frequency, &StateT::amplitudes};
	};
	using State = StateT<f32>;

	/// @brief The ramps' per-sample steps, over V.
	template <class V>
	struct BlockT {
		V frequency;                 ///< Its step.
		std::array<V, P> amplitudes; ///< Their steps.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped settings, each amplitude faded by 1 − 2·min(f·h, 0.5) for its harmonic h.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		Coefficients c{};
		c.frequency = settings.frequency >= 1e-6F ? std::min(settings.frequency, 0.25F) : 1e-6F;
		const uint32_t first = std::clamp<uint32_t>(settings.first_harmonic, 1, HarmonicBank<1>::kHighestFirstHarmonic);
		c.first_harmonic = static_cast<f32>(first);
		c.offset = static_cast<f32>(settings.quarter % 4) * 0.25F;
		for (std::size_t j = 0; j < P; ++j) {
			const f32 a = settings.amplitudes[j] >= 0.F ? std::min(settings.amplitudes[j], 1.F) : 0.F;
			const f32 f = std::min(c.frequency * static_cast<f32>(first + (4 * j)), 0.5F);
			c.amplitudes[j] = a * (1.F - (f * 2.F));
		}
		return c;
	}

	/// @brief The ramps' steps to this block's targets over @p n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		const f32 inv_n = ramp_inverse(n);
		BlockT<V> b;
		b.frequency = ramp_step(c.frequency, s.frequency, inv_n);
		for (std::size_t j = 0; j < P; ++j) {
			b.amplitudes[j] = ramp_step(c.amplitudes[j], s.amplitudes[j], inv_n);
		}
		return b;
	}

	/// @brief One sample over V.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V one{1.F};
		const V phase = s.phase + ramp_next(s.frequency, b.frequency);
		s.phase = select(phase >= one, phase - one, phase);
		const V two_c4 = V{2.F} * sine_unit((s.phase * V{4.F}) + V{0.25F});
		V previous = sine_unit((s.phase * (c.first_harmonic - V{4.F})) - c.offset);
		V current = sine_unit((s.phase * c.first_harmonic) - c.offset);
		V sum{0.F};
		for (std::size_t j = 0; j < P; ++j) {
			sum = sum + (ramp_next(s.amplitudes[j], b.amplitudes[j]) * current);
			const V next = (two_c4 * current) - previous;
			previous = current;
			current = next;
		}
		return sum;
	}
};

static_assert(generator_kernel<HarmonicBankStride4<6>>);

/// @brief Deals a HarmonicBank<4P>'s settings across four HarmonicBankStride4<P> lanes: lane l takes the harmonics
/// first + l + 4j, at offset l. P is named at the call (`deinterleave_harmonics<6>(serial, lanes)`).
template <std::size_t P>
void deinterleave_harmonics(const typename HarmonicBank<4 * P>::Settings& serial,
                            std::array<typename HarmonicBankStride4<P>::Settings, 4>& lanes) {
	for (std::size_t l = 0; l < 4; ++l) {
		lanes[l].frequency = serial.frequency;
		lanes[l].first_harmonic = std::max<uint32_t>(serial.first_harmonic, 1) + static_cast<uint32_t>(l);
		lanes[l].quarter = static_cast<uint32_t>(l);
		for (std::size_t j = 0; j < P; ++j) {
			lanes[l].amplitudes[j] = serial.amplitudes[l + (4 * j)];
		}
	}
}

} // namespace deluge::dsp::fp
