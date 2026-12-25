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
/// @brief The float kernels' saturators: the soft clip and its slope, the cubic clip, and the finite-or-zero guard a
/// feedback loop takes.
export module deluge.dsp.fp.math:saturators;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.vector;

export namespace deluge::dsp::fp {

/// The soft clip's knee: inputs at or beyond ±kSoftClipLimit give ±1.
inline constexpr f32 kSoftClipLimit = 1.875F;

/// @brief The odd quintic saturator p(x) = x − 2x³/(3L²) + x⁵/(5L⁴) on x clamped to ±L, L = 15/8; ±1 beyond.
/// @details Its slope is (1 − x²/L²)²: 1 at 0, so small signals pass unchanged; never negative, so it is monotone; and
/// at ±L the value is ±1 with zero first and second derivatives, so it enters the clamp with no corner in slope or
/// curvature. A polynomial, so it needs no divide (ARMv7 NEON has none). Written once over V (f32 or Pack<f32, N>).
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V soft_clip(V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	constexpr double kL2 = static_cast<double>(kSoftClipLimit) * static_cast<double>(kSoftClipLimit);
	constexpr auto kCubic = static_cast<f32>(-2.0 / (3.0 * kL2));
	constexpr auto kQuintic = static_cast<f32>(1.0 / (5.0 * kL2 * kL2));
	const V c = min(max(x, V{-kSoftClipLimit}), V{kSoftClipLimit});
	const V c2 = c * c;
	const V p = c * mul_add(V{1.F}, c2, mul_add(V{kCubic}, c2, V{kQuintic}));
	// The ends land on ±1 exactly, and rounding near them never leaves [−1, 1].
	const V bounded = min(max(p, V{-1.F}), V{1.F});
	return select(abs(x) >= V{kSoftClipLimit}, select(x > V{0.F}, V{1.F}, V{-1.F}), bounded);
}

/// @brief @ref soft_clip's slope at @p x: (1 − x²/L²)² inside ±L, 0 beyond.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V soft_clip_slope(V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	constexpr auto kInvL2 =
	    static_cast<f32>(1.0 / (static_cast<double>(kSoftClipLimit) * static_cast<double>(kSoftClipLimit)));
	const V t = V{1.F} - (x * x) * V{kInvL2};
	return select(abs(x) < V{kSoftClipLimit}, t * t, V{0.F});
}

/// @brief @p x where it is finite, else 0: a NaN or an infinity in an input heard as silence, so a feedback loop or a
/// filter's state never latches it. (|x| <= the largest float is false for NaN and for ±infinity.)
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V finite_or_zero(V x) {
	return select(abs(x) <= V{3.40282347e+38F}, x, V{0.F});
}

/// @brief The layered drum's saturator: x clamped to ±1, then x − x³/8. Odd, monotone, 0.875 at ±1 and beyond.
/// @details Both resonators' loops and the output stage use it. Its curve differs from @ref soft_clip's (a cubic with a
/// corner at ±1, where soft_clip is a quintic reaching 1 smoothly at ±1.875). Written once over V.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V cubic_clip(V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V c = min(max(x, V{-1.F}), V{1.F});
	return c - (((c * c) * V{0.125F}) * c);
}

} // namespace deluge::dsp::fp
