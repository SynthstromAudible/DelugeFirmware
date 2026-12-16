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

#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/core/sample.h"
#include "dsp/core/types.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <type_traits>

/// @file
/// @brief LeakyIntegrator: the forward-Euler one-pole low-pass, y += (x − y)·c, as a processor kernel.
namespace deluge::dsp::fixed {

/// @brief A one-pole low-pass by forward Euler, y ← y + (x − y)·c with c = 2π·fc/fs: MI's bass drum tone filter.
/// Q27, for the drums' resonator path.
/// @details Not @ref OnePole, which is the trapezoidal form: the two differ toward the top of the range, and MI voiced
/// its tone with this one. c may pass 1 (MI's brightest tone is 1.52), where the step overshoots and
/// alternates around the input as MI's does; it is held below 2, where it would grow.
///
/// **Truncation.** At full precision the product rounds; truncate_bits t floors it to a 2^(t − 27) grid, MI's
/// 16-bit word for t = 12, which leaves MI's dead band of about 1/c LSBs around a steady input.
struct LeakyIntegrator {
	using value_type = Q<27>; ///< A sample, ±16.
	using step_type = Q<27>;  ///< A sample: one step per sample.

	/// @brief What the owner sets.
	struct Settings {
		f32 cutoff_hz = 1000.F;    ///< c = 2π·fc/fs, held below 2.
		f32 sample_rate = 44100.F; ///< In Hz.
		uint8_t truncate_bits = 0; ///< 0 rounds the product; t floors it to a 2^(t − 27) grid (MI's word: 12).
	};

	/// @brief What a step reads.
	struct Coefficients {
		Q<30> c{};             ///< 2π·fc/fs, in [0, 2).
		int truncate_bits = 0; ///< As set, held to 0 to 26.
	};

	/// @brief The output's memory. State{} is silence.
	struct State {
		Q<27> y{}; ///< The last output.
	};

	/// @brief The coefficients for @p s.
	[[nodiscard]] static Coefficients coefficients(const Settings& s) {
		const f32 c = std::clamp(2.F * std::numbers::pi_v<f32> * s.cutoff_hz / s.sample_rate, 0.F, 1.999F);
		const int t = s.truncate_bits < 27 ? s.truncate_bits : 26;
		if (t == 0) {
			return {.c = from_float_round<30>(c), .truncate_bits = 0};
		}
		// MI's coefficient is a word: round c to the 2^(t − 27) grid, which gives an MI coefficient back exactly.
		const f32 step = std::ldexp(1.F, t - 27);
		return {.c = from_float_round<30>(std::round(c / step) * step), .truncate_bits = t};
	}

	/// @brief One sample: y += (x − y)·c.
	[[nodiscard]] [[gnu::always_inline]] static Q<27> step(const Coefficients& c, const EmptyBlock& /*b*/, State& s,
	                                                       Q<27> x) {
		const Q<27> gap = sub_sat(x, s.y);
		Q<27> move{};
		if (c.truncate_bits == 0) {
			move = as_sat<Q<27>>(mul_doubling_r_sat(gap, c.c));
		}
		else {
			const auto floored = as_sat<Q<27>>(mul_doubling_sat(gap, c.c));
			move = scale_shl_wrap(scale_shr_floor(floored, c.truncate_bits), c.truncate_bits);
		}
		s.y = add_sat(s.y, move);
		return s.y;
	}
};

static_assert(processor_kernel<LeakyIntegrator>);
static_assert(!std::is_polymorphic_v<LeakyIntegrator>);

} // namespace deluge::dsp::fixed
