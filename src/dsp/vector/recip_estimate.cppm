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
module;

/// @file
/// @brief recip_estimate and recip_step, rsqrt_estimate and rsqrt_step: ARM's VRECPE.F32, VRECPS.F32, VRSQRTE.F32 and
/// VRSQRTS.F32 as scalar C++, bit for bit, so a host (and the scalar form of a kernel written over V) takes the
/// reciprocal and the reciprocal square root the device's NEON takes.
/// @details Each follows the ARMv7-A Architecture Reference Manual's pseudocode (FPRecipEstimate, FPRecipStep,
/// FPRSqrtEstimate, FPRSqrtStep) under the standard FPSCR value NEON always uses: round to nearest, flush-to-zero,
/// default NaN. The arithmetic is integer, and recip_step's one product is formed exactly in double, so neither depends
/// on the host's float modes or the including file's float flags.
/// tests/unit/dsp/arm/recip_estimate_neon_parity_spec.cpp holds them to the instructions. Only a host calls them (on
/// NEON, pack_f32's reciprocal and rsqrt take the instructions), so their integer divides never reach the A9, which has
/// no divide instruction: a device caller would call out to the run-time library's divide.
export module deluge.dsp.vector:recip_estimate;

import std.compat;
import deluge.dsp.core;

namespace deluge::dsp::detail {
export inline constexpr uint32_t kDefaultNaN = 0x7fc00000U; ///< ARM's default NaN.
inline constexpr uint32_t kSignBit = 0x80000000U;
inline constexpr uint32_t kExponentMask = 0x7f800000U;
inline constexpr uint32_t kMantissaMask = 0x007fffffU;

[[nodiscard]] constexpr bool is_nan_bits(uint32_t x) {
	return (x & kExponentMask) == kExponentMask && (x & kMantissaMask) != 0;
}
[[nodiscard]] constexpr bool is_inf_bits(uint32_t x) {
	return (x & ~kSignBit) == kExponentMask;
}
/// Zero once flushed: a zero or a denormal.
[[nodiscard]] constexpr bool is_flushed_zero_bits(uint32_t x) {
	return (x & kExponentMask) == 0;
}
} // namespace deluge::dsp::detail

export namespace deluge::dsp {

/// @brief ARM's reciprocal estimate of @p x (VRECPE.F32): 1/x to about 8 bits.
/// @details The estimate reads the sign, the exponent and the top 8 mantissa bits m: with q = 256 + m (the operand
/// scaled into [0.5, 1) as q/512), it is s/256 with s = round(256 · 512/(q + 0.5)), in [257, 511], at exponent
/// 253 − e. NaN gives the default NaN; ±0 (and the denormals, flushed) give ±inf; ±inf and |x| ≥ 2^126 give ±0.
[[nodiscard]] constexpr float recip_estimate(float x) {
	using namespace detail;
	const auto bits = std::bit_cast<uint32_t>(x);
	const uint32_t sign = bits & kSignBit;
	const uint32_t exponent = (bits & kExponentMask) >> 23;
	if (is_nan_bits(bits)) {
		return std::bit_cast<float>(kDefaultNaN);
	}
	if (is_inf_bits(bits) || exponent >= 253) {
		return std::bit_cast<float>(sign);
	}
	if (exponent == 0) {
		return std::bit_cast<float>(sign | kExponentMask);
	}
	const uint32_t q = 256 + ((bits & kMantissaMask) >> 15);
	// round(256 · 1024/(2q + 1)), exactly: floor((2·262144 + (2q + 1)) / (2·(2q + 1))).
	const uint32_t s = (524288U + ((2 * q) + 1)) / ((4 * q) + 2);
	return std::bit_cast<float>(sign | ((253U - exponent) << 23) | ((s - 256U) << 15));
}

/// @brief ARM's reciprocal step (VRECPS.F32): 2 − @p a · @p b, the product and the difference each rounded, with
/// flush-to-zero on the operands and the product, the default NaN, and 0 · ∞ taken as 0 (so the step is 2).
/// @details A product whose exact value is below 2^-126 in magnitude flushes to zero, as ARM decides before rounding;
/// the product of two floats is exact in double, which is how it is decided here.
[[nodiscard]] inline float recip_step(float a, float b) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using namespace detail;
	auto ua = std::bit_cast<uint32_t>(a);
	auto ub = std::bit_cast<uint32_t>(b);
	if (is_nan_bits(ua) || is_nan_bits(ub)) {
		return std::bit_cast<float>(kDefaultNaN);
	}
	if (is_flushed_zero_bits(ua)) {
		ua &= kSignBit;
	}
	if (is_flushed_zero_bits(ub)) {
		ub &= kSignBit;
	}
	const bool zero_a = (ua & ~kSignBit) == 0;
	const bool zero_b = (ub & ~kSignBit) == 0;
	if ((is_inf_bits(ua) && zero_b) || (zero_a && is_inf_bits(ub))) {
		return 2.f;
	}
	const double exact = static_cast<double>(std::bit_cast<float>(ua)) * static_cast<double>(std::bit_cast<float>(ub));
	float product = 0.f;
	if (exact < 0x1p-126 && exact > -0x1p-126) {
		product = std::bit_cast<float>((ua ^ ub) & kSignBit);
	}
	else {
		product = static_cast<float>(exact);
	}
	return 2.f - product;
}

/// @brief ARM's reciprocal square root estimate of @p x (VRSQRTE.F32): 1/√x to about 8 bits.
/// @details The estimate reads the exponent's parity and the top mantissa bits: an even biased exponent scales the
/// operand into [0.5, 1) and keeps eight bits, an odd one into [0.25, 0.5) and keeps seven. With a the 9-bit scaled
/// operand (2a + 1 below 256, else 2(a rounded down to even) + 2, in units the integer search below expects), the
/// estimate is (b + 1)/2 for the smallest b ≥ 512 with a·(b + 1)² ≥ 2^28, as the manual's integer form, at exponent
/// (380 − e)/2. NaN and negative non-zero operands give the default NaN; ±0 (and the denormals, flushed) give ±inf;
/// +inf gives +0.
[[nodiscard]] constexpr float rsqrt_estimate(float x) {
	using namespace detail;
	const auto bits = std::bit_cast<uint32_t>(x);
	const uint32_t sign = bits & kSignBit;
	const uint32_t exponent = (bits & kExponentMask) >> 23;
	if (is_nan_bits(bits)) {
		return std::bit_cast<float>(kDefaultNaN);
	}
	if (exponent == 0) {
		return std::bit_cast<float>(sign | kExponentMask);
	}
	if (sign != 0) {
		return std::bit_cast<float>(kDefaultNaN);
	}
	if (is_inf_bits(bits)) {
		return 0.f;
	}
	uint64_t a = 0;
	if ((exponent & 1U) == 0) {
		a = 256 + ((bits & kMantissaMask) >> 15);
		a = ((a >> 1) << 1);
		a = (a + 1) * 2;
	}
	else {
		a = 128 + ((bits & kMantissaMask) >> 16);
		a = (a * 2) + 1;
	}
	uint64_t b = 512;
	while (a * (b + 1) * (b + 1) < (uint64_t{1} << 28)) {
		++b;
	}
	const auto estimate = static_cast<uint32_t>((b + 1) / 2);
	return std::bit_cast<float>((((380U - exponent) / 2) << 23) | ((estimate - 256U) << 15));
}

/// @brief ARM's reciprocal square root step (VRSQRTS.F32): (3 − @p a · @p b)/2, the product, the difference and the
/// halving each rounded, with flush-to-zero on the operands, the product and the result, the default NaN, and 0 · ∞
/// taken as 0 (so the step is 1.5).
[[nodiscard]] inline float rsqrt_step(float a, float b) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using namespace detail;
	auto ua = std::bit_cast<uint32_t>(a);
	auto ub = std::bit_cast<uint32_t>(b);
	if (is_nan_bits(ua) || is_nan_bits(ub)) {
		return std::bit_cast<float>(kDefaultNaN);
	}
	if (is_flushed_zero_bits(ua)) {
		ua &= kSignBit;
	}
	if (is_flushed_zero_bits(ub)) {
		ub &= kSignBit;
	}
	const bool zero_a = (ua & ~kSignBit) == 0;
	const bool zero_b = (ub & ~kSignBit) == 0;
	if ((is_inf_bits(ua) && zero_b) || (zero_a && is_inf_bits(ub))) {
		return 1.5f;
	}
	const double exact = static_cast<double>(std::bit_cast<float>(ua)) * static_cast<double>(std::bit_cast<float>(ub));
	float product = 0.f;
	if (exact < 0x1p-126 && exact > -0x1p-126) {
		product = std::bit_cast<float>((ua ^ ub) & kSignBit);
	}
	else {
		product = static_cast<float>(exact);
	}
	const float half = (3.f - product) * 0.5f;
	const auto uh = std::bit_cast<uint32_t>(half);
	return is_flushed_zero_bits(uh) ? std::bit_cast<float>(uh & kSignBit) : half;
}

} // namespace deluge::dsp
