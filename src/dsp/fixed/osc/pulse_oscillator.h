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

#include "dsp/core/constexpr_for.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/fixed_point_neon.h"
#include "dsp/core/kernel.h"
#include "dsp/fixed/bandlimited/table.h"
#include <argon.hpp>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>

namespace deluge::dsp::fixed {

/// @brief The perfect (mathematical) pulse / variable-width-square oscillator, as a generator kernel: it reads a
/// band-limited square @ref Table twice — once at the phase, once at a phase offset by the pulse width — and
/// ring-modulates the two, giving a square whose duty cycle is set by the offset. Backs OscType::Square when a pulse
/// width is set.
///
/// The step is the exact legacy `waveRenderingFunctionPulse` math, raw (no amplitude/mix — that is the Amplitude
/// kernel's job, applied with the same vqdmulhq arithmetic as the TableOscillator path). The seekable phase lets a
/// @ref SyncedOscillator drive the pulse under hard sync, exactly as the legacy renderOscSync did. Bit-exact.
struct PulseOscillator {
	using value_type = Q<31>;   ///< A sample.
	using step_type = QVec<31>; ///< Four samples per step.

	/// @brief The square's band, the pitch and the width.
	struct Settings {
		Table table{};         ///< The band-limited square read.
		UQ<32> increment{};    ///< The per-sample phase step.
		UQ<32> phase_offset{}; ///< The phase between the two squares; sets the duty cycle.
	};
	/// @brief The table's samples and size, the pitch and the width, as the step reads them.
	struct Coefficients {
		const int16_t* samples{}; ///< The table's first entry.
		int32_t magnitude{};      ///< log2 of the table's size.
		UQ<32> increment{};       ///< The per-sample phase step.
		uint32_t phase_offset{};  ///< The phase between the two squares, its word as the loop steps it.
	};
	/// @brief Where the oscillator stands.
	struct State {
		UQ<32> phase{}; ///< The phase last stepped to.
	};

	/// @brief The table, pitch and width for @p s. Configuring keeps the phase.
	[[nodiscard]] static constexpr Coefficients coefficients(const Settings& s) {
		return {.samples = s.table.samples.data(),
		        .magnitude = s.table.magnitude,
		        .increment = s.increment,
		        .phase_offset = s.phase_offset.raw()};
	}

	/// @brief Jump the phase to @p phase (a hard-sync reset between windows, or a voice's persisted phase).
	static void seek(State& s, UQ<32> phase) { s.phase = phase; }

	/// @brief The next four samples.
	[[nodiscard, gnu::always_inline]] static QVec<31> step(const Coefficients& c, const EmptyBlock& /*b*/, State& s) {
		const uint32_t phase = s.phase.raw();
		const uint32_t increment = c.increment.raw();

		// Interpolation fractions for the two squares: A at the phase, B at the offset phase. Each is the 16 phase bits
		// just below the table index; the strengths below take the 15 they need.
		Argon<uint32_t> phase_vector = Argon<uint32_t>{phase}.MultiplyAdd(Argon<uint32_t>{1U, 2U, 3U, 4U}, increment);
		Argon<uint32_t> offset_vector = phase_vector + c.phase_offset;
		const int32_t fraction_shift = 32 - c.magnitude - 16;
		ArgonHalf<int16_t> fraction_a = (phase_vector >> fraction_shift).Narrow().As<int16_t>();
		ArgonHalf<int16_t> fraction_b = (offset_vector >> fraction_shift).Narrow().As<int16_t>();

		// Read the {entry, next-entry} interpolation pairs for both squares as single-word lane
		// loads (the same pattern as TableOscillator; a strided gather reads the wrong samples). Each
		// word is copied rather than read through a `uint32_t*`: the index is phase-driven and so odd
		// half the time, and an alignment-qualified NEON load of it faults on ARM (see TableOscillator).
		Argon<uint32_t> pair_a{0U};
		Argon<uint32_t> pair_b{0U};
		dsp::constexpr_for<0, 4, 1>([&]<int i> [[gnu::always_inline]] {
			uint32_t here = phase + increment * (i + 1);
			uint32_t index_a = here >> (32 - c.magnitude);
			uint32_t word_a;
			std::memcpy(&word_a, reinterpret_cast<const std::byte*>(c.samples) + (index_a << 1), sizeof(word_a));
			pair_a[i] = word_a;
			uint32_t index_b = (here + c.phase_offset) >> (32 - c.magnitude);
			uint32_t word_b;
			std::memcpy(&word_b, reinterpret_cast<const std::byte*>(c.samples) + (index_b << 1), sizeof(word_b));
			pair_b[i] = word_b;
		});
		const auto pairs_a = Q16x2Vec<15>::from_raw(pair_a);
		const auto pairs_b = Q16x2Vec<15>::from_raw(pair_b);

		// Interpolate each square between its Q15 entries, Q31. The weight w is each fraction's low 15 bits; square A
		// is interpolated with weights w − 1 and −w, so it comes out negated: the polarity flip the ring-mod needs
		// anyway. fraction | kMin is w − 1 whatever the fraction's top bit: as a subtraction it would need a mask
		// first.
		const auto strength_a1 = Q16Half<15>::from_raw(fraction_a | kMin);
		const Q16Half<15> strength_a2 = sub_wrap(Q16Half<15>::splat(Q16<15>::min()), strength_a1);
		const QVec<31> square_a =
		    mla_doubling_wide_sat(mul_doubling_wide_sat(strength_a2, pairs_a.hi()), strength_a1, pairs_a.lo());

		const auto strength_b2 = Q16Half<15>::from_raw(fraction_b & kMax);
		const Q16Half<15> strength_b1 = sub_wrap(Q16Half<15>::splat(Q16<15>::max()), strength_b2);
		const QVec<31> square_b =
		    mla_doubling_wide_sat(mul_doubling_wide_sat(strength_b2, pairs_b.hi()), strength_b1, pairs_b.lo());

		// Ring-modulate the two squares: the rounded doubling product, then << 1 restores full scale (wrapping).
		const QVec<31> output = scale_shl_wrap<1>(mul_doubling_r_sat(square_a, square_b));
		s.phase = UQ<32>::from_raw(phase + increment * 4);
		return output;
	}

private:
	static constexpr int16_t kMin = std::numeric_limits<int16_t>::min();
	static constexpr int16_t kMax = std::numeric_limits<int16_t>::max();
};
static_assert(generator_kernel<PulseOscillator>, "a pulse oscillator generates a block");
static_assert(!std::is_polymorphic_v<PulseOscillator>, "a pulse oscillator generates a block without a vptr");

} // namespace deluge::dsp::fixed
