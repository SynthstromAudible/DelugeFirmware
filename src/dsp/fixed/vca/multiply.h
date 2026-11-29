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
#include "dsp/core/types.h"

#include <cstdint>
#include <type_traits>

/// @file
/// @brief Multiply: one signal times another, a VCA or a ring modulator, as a mixer kernel.
namespace deluge::dsp::fixed {

/// @brief a × g in Q<N>: a signal times a control signal (MI's hat VCA, the FM drum's AM). Stateless.
/// @details The product rounds half up at Q(2N − 31), the doubled high word (`vqrdmulh`), then widens to Q<N>,
/// saturating: exact at N = 31, and to 2^-23 at N = 27, where a product past ±16 saturates.
/// @tparam N The format's fractional bits.
template <int N>
struct Multiply {
	using value_type = Q<N>; ///< A sample.
	using step_type = Q<N>;  ///< A sample: one step per sample.

	/// @brief Nothing to set.
	struct Settings {};
	/// @brief Nothing to read.
	struct Coefficients {};
	/// @brief No state.
	struct State {};

	/// @brief No coefficients.
	[[nodiscard]] static constexpr Coefficients coefficients(const Settings& /*s*/) { return {}; }

	/// @brief @p a × @p g, rounded.
	[[nodiscard]] [[gnu::always_inline]] static Q<N> step(const Coefficients& /*c*/, const EmptyBlock& /*b*/,
	                                                      State& /*s*/, Q<N> a, Q<N> g) {
		if constexpr (N == 31) {
			return mul_doubling_r_sat(a, g);
		}
		else {
			return as_sat<Q<N>>(mul_doubling_r_sat(a, g));
		}
	}
};

static_assert(mixer_kernel<Multiply<27>>);
static_assert(!std::is_polymorphic_v<Multiply<27>>);

} // namespace deluge::dsp::fixed
