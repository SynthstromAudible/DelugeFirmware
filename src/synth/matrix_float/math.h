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

#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/u32_pack.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <numbers>

/// @file
/// @brief The float mod matrix's own functions: 2^x, log2, a power and a sine, as polynomials, so the host and the
/// A9 compute the same bits (no libm) and every spec can pin its results. Each rounds as written: no contraction, no
/// reassociation, no reciprocals.
namespace deluge::synth::matrix_float {

using dsp::f32;

/// Lane access over f32 (one lane) and Pack<f32, N> (N), and their uint32 phases.
namespace lanes {
/// How many lanes a V has: 1 for f32, N for a Pack<f32, N>.
template <class V>
inline constexpr std::size_t kCount = 1;
template <std::size_t N>
inline constexpr std::size_t kCount<dsp::Pack<f32, N>> = N;
/// Lane @p l of @p v.
[[nodiscard]] inline f32 get(f32 v, std::size_t /*l*/) {
	return v;
}
template <std::size_t N>
[[nodiscard]] inline f32 get(const dsp::Pack<f32, N>& v, std::size_t l) {
	return v.get(l);
}
[[nodiscard]] inline uint32_t get(uint32_t v, std::size_t /*l*/) {
	return v;
}
template <std::size_t N>
[[nodiscard]] inline uint32_t get(const dsp::fp::U32Pack<N>& v, std::size_t l) {
	return v.get(l);
}
inline void set(uint32_t& v, std::size_t /*l*/, uint32_t x) {
	v = x;
}
template <std::size_t N>
inline void set(dsp::fp::U32Pack<N>& v, std::size_t l, uint32_t x) {
	v.set(l, x);
}
/// Lane @p l of @p v set to @p x.
inline void set(f32& v, std::size_t /*l*/, f32 x) {
	v = x;
}
template <std::size_t N>
inline void set(dsp::Pack<f32, N>& v, std::size_t l, f32 x) {
	v.set(l, x);
}
} // namespace lanes

/// @brief @p x clamped to [@p lo, @p hi] in each lane, as std::clamp: lo below it, hi above it.
template <class V>
[[nodiscard]] inline V clamp_lanes(V x, f32 lo, f32 hi) {
	using dsp::select;
	return select(x < V{lo}, V{lo}, select(V{hi} < x, V{hi}, x));
}

/// @brief 2^@p x in each lane of @p V (f32 or a Pack), @p x clamped to [−126, 126]: a whole power by the exponent bits,
/// the rest a degree-6 series on [−½, ½] (relative error under 3·10⁻⁷); every lane computes what the scalar does.
template <class V>
[[nodiscard]] inline V exp2(V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	// (f · ln 2)^k / k!, Horner
	constexpr f32 kC1 = std::numbers::ln2_v<f32>;
	constexpr f32 kC2 = 0.240226506959101f;
	constexpr f32 kC3 = 0.0555041086648216f;
	constexpr f32 kC4 = 0.00961812910762848f;
	constexpr f32 kC5 = 0.00133335581464284f;
	constexpr f32 kC6 = 0.000154035303933816f;
	const auto series = [](V f) {
		V p = V{kC5} + (f * V{kC6});
		p = V{kC4} + (f * p);
		p = V{kC3} + (f * p);
		p = V{kC2} + (f * p);
		p = V{kC1} + (f * p);
		return V{1.f} + (f * p);
	};
	if constexpr (std::same_as<V, f32>) {
		x = std::clamp(x, -126.f, 126.f);
		// The nearest whole number: x + 128.5 is positive, so the cast truncates to its floor
		const int32_t n = static_cast<int32_t>(x + 128.5f) - 128;
		const f32 f = x - static_cast<f32>(n); // −½ … ½
		return series(f) * std::bit_cast<f32>(static_cast<uint32_t>(n + 127) << 23);
	}
	else {
		constexpr std::size_t kN = lanes::kCount<V>;
		x = clamp_lanes(x, -126.f, 126.f);
		const auto n = __builtin_convertvector((x + V{128.5f}).v, dsp::detail::I32Lanes<kN>) - 128;
		const V f = x - V{__builtin_convertvector(n, dsp::detail::F32Lanes<kN>)};
		const auto bits = __builtin_convertvector(n + 127, dsp::detail::U32Lanes<kN>) << 23;
		return series(f) * V{std::bit_cast<dsp::detail::F32Lanes<kN>>(bits)};
	}
}

/// @brief log2 @p x for @p x > 0 (normal): the exponent bits, and the mantissa's log by the atanh series in
/// t = (m − 1) / (m + 1), m in [√½, √2).
[[nodiscard]] inline f32 log2(f32 x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const auto bits = std::bit_cast<uint32_t>(x);
	int32_t e = static_cast<int32_t>((bits >> 23) & 0xFFU) - 127;
	f32 m = std::bit_cast<f32>((bits & 0x007FFFFFU) | 0x3F800000U); // 1 … 2
	if (m > std::numbers::sqrt2_v<f32>) {
		m = m * 0.5f;
		e += 1;
	}
	const f32 t = (m - 1.f) / (m + 1.f);
	const f32 t2 = t * t;
	f32 s = 1.f / 9.f;
	s = (1.f / 7.f) + (t2 * s);
	s = (1.f / 5.f) + (t2 * s);
	s = (1.f / 3.f) + (t2 * s);
	s = 1.f + (t2 * s);
	constexpr f32 kTwoOverLn2 = 2.88539008177793f;
	return static_cast<f32>(e) + ((kTwoOverLn2 * t) * s);
}

/// @brief @p x ^ @p e for @p x in [0, 1] and @p e > 0: 2^(e · log2 x); 0 for x = 0.
[[nodiscard]] inline f32 power(f32 x, f32 e) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if (!(x > 0.f)) {
		return 0.f;
	}
	if (e == 1.f) {
		return x;
	}
	return exp2(e * log2(x));
}

/// @brief sin(2π @p phase) for @p phase in [0, 1), in each lane of @p V (f32 or a Pack): folded to [−¼, ¼] of a turn,
/// then the odd series to y¹³.
template <class V>
[[nodiscard]] inline V sine(V phase) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using dsp::select;
	V x = select(phase < V{0.5f}, phase, phase - V{1.f}); // −½ … ½
	x = select(x > V{0.25f}, V{0.5f} - x, select(x < V{-0.25f}, V{-0.5f} - x, x));
	constexpr f32 kTwoPi = 6.28318530717959f;
	const V y = V{kTwoPi} * x;
	const V y2 = y * y;
	V p{1.f / 6227020800.f};
	p = V{-1.f / 39916800.f} + (y2 * p);
	p = V{1.f / 362880.f} + (y2 * p);
	p = V{-1.f / 5040.f} + (y2 * p);
	p = V{1.f / 120.f} + (y2 * p);
	p = V{-1.f / 6.f} + (y2 * p);
	p = V{1.f} + (y2 * p);
	return y * p;
}

/// @brief √@p x for @p x ≥ 0: the hardware's correctly rounded root, the same everywhere.
[[nodiscard]] inline f32 root(f32 x) {
	return std::sqrt(x);
}

} // namespace deluge::synth::matrix_float
