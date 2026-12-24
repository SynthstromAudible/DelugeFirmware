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

/// @file
/// @brief sine_unit and sine_unit_nowrap: sin(2π·phase) over V (f32 or Pack<f32, N>), an odd polynomial on a quarter
/// period, no table and no library call, so every lane equals the scalar bit for bit.
export module deluge.dsp.fp.math:sine;

import deluge.dsp.core;
import deluge.dsp.vector;

namespace deluge::dsp::fp::detail {

/// @brief sin(2πu)/u as a polynomial in u², for |u| ≤ 0.25 (a little past it either side is fine).
/// @details c0 + c1·u² + … + c4·u⁸, a minimax fit of sin(2πu) on [0, 0.25] in absolute error (Lawson's iteratively
/// reweighted least squares on 4000 Chebyshev nodes): 5e-8 in exact arithmetic, so u·P(u²), odd and of degree 9, is
/// within 2e-6 of the sine once rounded in float (measured in tests/unit/dsp/fp_math_spec.cpp).
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V sine_over_u(V u2) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	constexpr f32 kC0 = 6.28318516009049F;
	constexpr f32 kC1 = -41.34165503159126F;
	constexpr f32 kC2 = 81.60100408214308F;
	constexpr f32 kC3 = -76.5497824679843F;
	constexpr f32 kC4 = 39.53670723412894F;
	return mul_add(V{kC0}, u2, mul_add(V{kC1}, u2, mul_add(V{kC2}, u2, mul_add(V{kC3}, u2, V{kC4}))));
}

} // namespace deluge::dsp::fp::detail

export namespace deluge::dsp::fp {

/// The offset @ref sine_unit adds before truncating: phases down to −kSineUnitOffset wrap.
inline constexpr f32 kSineUnitOffset = 1024.F;

/// @brief sin(2π·@p phase) for @p phase in [0, 1), or a little either side of it (by up to 2^−12).
/// @details The half period above 0.5 is the negated half below; each half folds about its middle onto a quarter
/// period u in [−ε, 0.25], where u·P(u²) (@ref detail::sine_over_u) takes it. Within 2e-6 of the sine.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V sine_unit_nowrap(V phase) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const auto upper = phase >= V{0.5F};
	const V half = select(upper, phase - V{0.5F}, phase);
	const V u = V{0.25F} - abs(half - V{0.25F});
	const V s = u * detail::sine_over_u(u * u);
	return select(upper, V{0.F} - s, s);
}

/// @brief sin(2π·@p phase) for any phase in [−1024, 2^23 − 1024): the integer part is taken off first (truncating
/// phase + 1024, then taking the 1024 back off, both exact), then @ref sine_unit_nowrap. Within 2e-6 of the sine.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V sine_unit(V phase) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V whole = trunc_nonnegative(phase + V{kSineUnitOffset}) - V{kSineUnitOffset};
	return sine_unit_nowrap(phase - whole);
}

} // namespace deluge::dsp::fp
