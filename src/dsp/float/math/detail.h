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

/// @file
/// @brief Library-free coefficient math for the float kernels: plain double arithmetic in a fixed order, so every
/// target computes the same bits (a library exp or tan may differ between libms).

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"

#include <bit>
#include <cassert>
#include <cstdint>
#include <numbers>

namespace deluge::dsp::fp::detail {

/// @brief e^(-x) for x >= 0, in double, within 1e-14 relative of the true value (measured 3.0e-16 on (0, 1] and
/// 2.2e-16 on (1, 700)); 0 from x = 700, where the true value is below 1e-304.
/// @details On [0, 1] a 20-term Taylor series in Horner form. Beyond 1 the argument is reduced as k·ln2 + r with
/// ln2 split in two so k·ln2_hi is exact, the same series gives e^(-r) on [0, ln2), and 2^-k is built from its bits.
[[nodiscard]] inline double exp_negative(double x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	assert(x >= 0.0);
	double r = x;
	int k = 0;
	if (x > 1.0) {
		if (x >= 700.0) {
			return 0.0;
		}
		constexpr double kInvLn2 = std::numbers::log2e;
		constexpr double kLn2Hi = 6.93147180369123816490e-01; // NOLINT(modernize-use-std-numbers): ln2's high bits;
		                                                      // trailing zero bits: k·kLn2Hi is exact for k < 2^11
		constexpr double kLn2Lo = 1.90821492927058770002e-10;
		k = static_cast<int>(x * kInvLn2);
		r = (x - (static_cast<double>(k) * kLn2Hi)) - (static_cast<double>(k) * kLn2Lo);
	}
	double s = 1.0;
	for (int n = 20; n >= 1; --n) {
		s = 1.0 - ((s * r) / static_cast<double>(n));
	}
	if (k == 0) {
		return s;
	}
	const auto scale = std::bit_cast<double>(static_cast<uint64_t>(1023 - k) << 52); // 2^-k, k <= 1010
	return s * scale;
}

/// @brief tan(π·@p fc) for @p fc in (0, 0.49], in double, within 1e-14 relative of std::tan(π·fc) (measured 3.5e-15,
/// almost all of it the rounding of π·fc in that reference near 0.49, where tan amplifies it 32-fold).
/// @details With x = π·fc up to 0.25 the sine and the cosine are Taylor series in Horner form, 9 terms each (sine
/// through x^17, cosine through x^16; for x <= π/4 the first omitted terms are below 1e-19 and 2e-18 of the
/// result). Above 0.25 the cotangent of y = π·(0.5 − fc) is taken, y <= π/4 and 0.5 − fc exact, so neither series
/// is ever summed near a zero and the quotient keeps its relative accuracy.
[[nodiscard]] inline double tan_pi(double fc) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	assert(fc > 0.0 && fc <= 0.4900001); // 0.49 as an f32 is just above 0.49
	constexpr double kPi = std::numbers::pi;
	const bool upper = fc > 0.25;
	const double x = kPi * (upper ? 0.5 - fc : fc);
	const double x2 = x * x;
	double sine = 1.0;
	double cosine = 1.0;
	for (int n = 8; n >= 1; --n) {
		sine = 1.0 - ((sine * x2) / static_cast<double>((2 * n) * (2 * n + 1)));
		cosine = 1.0 - ((cosine * x2) / static_cast<double>((2 * n - 1) * (2 * n)));
	}
	sine = sine * x;
	return upper ? cosine / sine : sine / cosine;
}

/// The lowest frequency @ref fast_tan_pi takes; lower ones, zero, negatives and NaN clamp to it.
inline constexpr f32 kFastTanPiLowest = 1e-6F;
/// The highest frequency @ref fast_tan_pi takes; higher ones and +inf clamp to it.
inline constexpr f32 kFastTanPiHighest = 0.49F;

/// @brief tan(x)/x as a polynomial in x² on [0, π/4]: the core of @ref fast_tan_pi.
/// @details c0 + c1·x² + c2·x⁴ + c3·x⁶ + c4·x⁸, a relative minimax fit of tan(x)/x on [0, π/4] (Lawson's iteratively
/// reweighted least squares on 4000 Chebyshev nodes), maximum relative error 3.2e-6 in exact arithmetic; so
/// x·P(x²), odd and of degree 9, approximates tan(x) to the same relative error.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V tan_over_x(V x2) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	constexpr f32 kC0 = 1.0000031657676938F;
	constexpr f32 kC1 = 0.3330798837690163F;
	constexpr f32 kC2 = 0.13651677250255173F;
	constexpr f32 kC3 = 0.04039937398994954F;
	constexpr f32 kC4 = 0.043819957860700094F;
	return mul_add(V{kC0}, x2, mul_add(V{kC1}, x2, mul_add(V{kC2}, x2, mul_add(V{kC3}, x2, V{kC4}))));
}

/// @brief tan(π·@p fc) in float over V (f32 or Pack<f32, N>), for the per-block coefficients of many filters at once:
/// within 1e-5 relative of @ref tan_pi on [1e-5, 0.49] (measured in tests/unit/dsp/float_math_spec.cpp).
/// @details @p fc is clamped to [@ref kFastTanPiLowest, @ref kFastTanPiHighest] first, NaN taking the lower bound. Up
/// to 0.25, x·P(x²) at x = π·fc (@ref tan_over_x); above, the reciprocal of the same at y = π·(0.5 − fc), where
/// 0.5 − fc is exact, so neither branch leaves [0, π/4] and the quotient keeps its relative accuracy. Both branches
/// are evaluated and each lane selects its own; the reciprocal is @ref reciprocal, NEON's estimate refined, so every
/// lane equals the scalar bit for bit. No division and no library call.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V fast_tan_pi(V fc) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	constexpr f32 kPi = std::numbers::pi_v<f32>;
	const V low = select(fc >= V{kFastTanPiLowest}, fc, V{kFastTanPiLowest}); // NaN fails the comparison
	const V f = min(low, V{kFastTanPiHighest});
	const V x = V{kPi} * f;
	const V below = x * tan_over_x(x * x);
	const V y = V{kPi} * (V{0.5F} - f);
	const V above = reciprocal(y * tan_over_x(y * y));
	return select(f > V{0.25F}, above, below);
}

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

} // namespace deluge::dsp::fp::detail
