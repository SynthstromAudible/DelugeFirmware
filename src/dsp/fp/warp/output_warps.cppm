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
/// @brief The warps that process an oscillator's rendered samples: ring, AM, fold, drive, and the dry/wet mix.
/// @details Stateless, written once over V (f32 or Pack<f32, N>), division-free and libm-free.
export module deluge.dsp.fp.warp:output_warps;

import deluge.dsp.core;
import deluge.dsp.vector;

export namespace deluge::dsp::fp::warp {

/// @brief The largest |x · gain| @ref fold takes; beyond it the input clamps.
inline constexpr f32 kFoldLimit = 200.f;
/// @brief The |x · gain| at which @ref drive reaches ±1 with zero slope.
inline constexpr f32 kDriveLimit = 1.5f;

/// @brief @p x · @p m: ring modulation.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V ring(V x, V m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return x * m;
}

/// @brief @p x · (1 + @p m · @p depth): amplitude modulation, as `x + (x · m) · depth`.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V am(V x, V m, V depth) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return mul_add(x, x * m, depth);
}

/// @brief A triangle wavefolder of @p x · @p gain: the identity on [−1, 1], folded back at ±1 beyond, period 4.
/// @details t = 64 + (z + 1) / 4 keeps the fold's argument positive for |z| ≤ @ref kFoldLimit, so its fraction is
/// trunc_nonnegative's; f32 near 64 resolves 2^−17, so the output is good to about 3e−5.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V fold(V x, V gain) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V z = min(max(x * gain, V{-kFoldLimit}), V{kFoldLimit});
	const V t = mul_add(V{64.f}, z + V{1.f}, V{0.25f});
	const V f = t - trunc_nonnegative(t);
	return V{1.f} - (V{4.f} * abs(f - V{0.5f}));
}

/// @brief A cubic soft clip of @p x · @p gain: z − (4/27)·z³ for z clamped to ±@ref kDriveLimit, so ±1 at the limit.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V drive(V x, V gain) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V z = min(max(x * gain, V{-kDriveLimit}), V{kDriveLimit});
	return z * mul_add(V{1.f}, V{-4.f / 27.f}, z * z);
}

/// @brief @p dry + (@p wet − @p dry) · @p amount.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V mix(V dry, V wet, V amount) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return mul_add(dry, wet - dry, amount);
}

} // namespace deluge::dsp::fp::warp
