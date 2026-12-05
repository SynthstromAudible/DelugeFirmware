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

#include <argon.hpp>
#ifndef __arm__
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#endif

/// @file
/// NEON's reciprocal and reciprocal square root estimates and their Newton steps, as the A9 works them out, on the
/// device and in a host build (the specs) alike.
///
/// On the device each is its instruction (VRECPE, VRECPS, VRSQRTE, VRSQRTS), so these cost nothing over Argon's own
/// methods. On the host SIMDe stands in for NEON, and doesn't work them out as the A9 does: its estimates are the exact
/// value or a different approximation, so what the Newton steps refine lands elsewhere, usually closer than the
/// device gets, and a spec passes on numbers the device never makes. Here the host works each lane out by the ARMv7
/// architecture's own definitions (the ARM ARM's FPRecipEstimate, FPRSqrtEstimate, FPRecipStep and FPRSqrtStep, in
/// the standard FPSCR mode NEON runs in), so a spec checks the device's error.
///
/// Not emulated: flushing a denormal product or result to zero, which nothing here meets.
namespace deluge::dsp::neon {

#ifndef __arm__
/// The A9's arithmetic, a lane at a time (host builds only)
namespace a9 {

/// @p value rounded to a float, once: through memory, so an x87 build doesn't keep it at extended precision
[[nodiscard]] inline float rounded(double value) {
	volatile float result = static_cast<float>(value);
	return result;
}

/// VRECPE.F32: 1 / @p value to 8 bits (ARM ARM FPRecipEstimate and recip_estimate()): its significand's top 9 bits
/// looked up, as 512 / (q + ½) rounded to a multiple of 1/256
[[nodiscard]] inline float reciprocal_estimate(float value) {
	constexpr uint32_t kSign = 0x80000000u;
	constexpr uint32_t kInfinity = 0x7F800000u;
	constexpr uint32_t kDefaultNaN = 0x7FC00000u;
	constexpr int32_t kEstimateExponentBase = 253; // the estimate's exponent is this minus the operand's
	const auto bits = std::bit_cast<uint32_t>(value);
	const uint32_t sign = bits & kSign;
	const auto exponent = static_cast<int32_t>((bits >> 23) & 0xFF);
	const uint32_t fraction = bits & 0x7FFFFFu;
	if (exponent == 0xFF) {
		return std::bit_cast<float>(fraction != 0 ? kDefaultNaN : sign);
	}
	if (exponent == 0) {
		return std::bit_cast<float>(sign | kInfinity); // zero, or a denormal flushed to zero
	}
	if (exponent >= kEstimateExponentBase) {
		return std::bit_cast<float>(sign); // at least 2^126: the reciprocal would be denormal, flushed to zero
	}
	const uint32_t scaled = 256 + (fraction >> 15);                      // the significand to 9 bits, in [256, 512)
	const uint32_t estimate = (((1u << 19) / (scaled * 2 + 1)) + 1) / 2; // 512 / (q + ½), rounded, in [256, 512)
	const auto estimate_exponent = static_cast<uint32_t>(kEstimateExponentBase - exponent);
	return std::bit_cast<float>(sign | (estimate_exponent << 23) | ((estimate & 0xFF) << 15));
}

/// VRSQRTE.F32: 1 / √@p value to 8 bits (ARM ARM FPRSqrtEstimate and recip_sqrt_estimate()): the significand scaled
/// to [¼, 1), keeping the exponent's evenness, its top bits looked up, rounded to a multiple of 1/256
[[nodiscard]] inline float reciprocal_sqrt_estimate(float value) {
	constexpr uint32_t kInfinity = 0x7F800000u;
	constexpr uint32_t kDefaultNaN = 0x7FC00000u;
	const auto bits = std::bit_cast<uint32_t>(value);
	const auto exponent = static_cast<int32_t>((bits >> 23) & 0xFF);
	const uint32_t fraction = bits & 0x7FFFFFu;
	if (exponent == 0xFF && fraction != 0) {
		return std::bit_cast<float>(kDefaultNaN);
	}
	if (exponent == 0) {
		return std::bit_cast<float>((bits & 0x80000000u) | kInfinity); // zero, or a denormal flushed to zero
	}
	if ((bits & 0x80000000u) != 0) {
		return std::bit_cast<float>(kDefaultNaN);
	}
	if (exponent == 0xFF) {
		return 0.f;
	}
	// In [½, 1) for an even exponent field, [¼, ½) for an odd one
	const double significand = 1. + (static_cast<double>(fraction) * 0x1p-23);
	const double scaled = significand * (((exponent & 1) == 0) ? 0.5 : 0.25);
	double root = 0.;
	if (scaled < 0.5) {
		const auto q = static_cast<int32_t>(scaled * 512.);
		root = 1. / std::sqrt((static_cast<double>(q) + 0.5) / 512.);
	}
	else {
		const auto q = static_cast<int32_t>(scaled * 256.);
		root = 1. / std::sqrt((static_cast<double>(q) + 0.5) / 256.);
	}
	const auto estimate = static_cast<uint32_t>((256. * root) + 0.5); // in [256, 512)
	const auto result_exponent = static_cast<uint32_t>((380 - exponent) / 2);
	return std::bit_cast<float>(((result_exponent & 0xFF) << 23) | ((estimate & 0xFF) << 15));
}

/// VRECPS.F32: 2 − @p a · @p b, the product rounded and then the difference (ARMv7's isn't fused)
[[nodiscard]] inline float reciprocal_step(float a, float b) {
	if ((std::isinf(a) && b == 0.f) || (a == 0.f && std::isinf(b))) {
		return 2.f;
	}
	const float product = rounded(static_cast<double>(a) * static_cast<double>(b));
	return rounded(2. - static_cast<double>(product));
}

/// VRSQRTS.F32: (3 − @p a · @p b) / 2, the product rounded, then the halved difference rounded once
[[nodiscard]] inline float reciprocal_sqrt_step(float a, float b) {
	if ((std::isinf(a) && b == 0.f) || (a == 0.f && std::isinf(b))) {
		return 1.5f;
	}
	const float product = rounded(static_cast<double>(a) * static_cast<double>(b));
	return rounded((3. - static_cast<double>(product)) * 0.5);
}

/// @p f on each lane of @p a (and of @p b)
template <class F>
[[nodiscard]] inline Argon<float> lanewise(Argon<float> a, F&& f) {
	alignas(16) std::array<float, 4> lanes{};
	a.StoreTo(lanes.data());
	for (float& lane : lanes) {
		lane = f(lane);
	}
	return Argon<float>::Load(lanes.data());
}
template <class F>
[[nodiscard]] inline Argon<float> lanewise(Argon<float> a, Argon<float> b, F&& f) {
	alignas(16) std::array<float, 4> lanes{};
	alignas(16) std::array<float, 4> others{};
	a.StoreTo(lanes.data());
	b.StoreTo(others.data());
	for (size_t i = 0; i < lanes.size(); i++) {
		lanes[i] = f(lanes[i], others[i]);
	}
	return Argon<float>::Load(lanes.data());
}

} // namespace a9
#endif

/// 1 / @p x to about 8 bits (VRECPE): refine with reciprocal_step(), or take reciprocal()
[[gnu::always_inline]] inline Argon<float> reciprocal_estimate(Argon<float> x) {
#ifdef __arm__
	return x.ReciprocalEstimate();
#else
	return a9::lanewise(x, a9::reciprocal_estimate);
#endif
}

/// 2 − @p x · @p y (VRECPS): a Newton step for an estimate y of 1 / x, as y · reciprocal_step(x, y)
[[gnu::always_inline]] inline Argon<float> reciprocal_step(Argon<float> x, Argon<float> y) {
#ifdef __arm__
	return x.ReciprocalStep(y);
#else
	return a9::lanewise(x, y, a9::reciprocal_step);
#endif
}

/// 1 / @p x: the estimate and @p kSteps Newton steps, each squaring its relative error: about 1.5e-5 after one, 3e-7
/// after two (rounding's own, a few 1e-8, is all a third would leave)
template <int kSteps>
[[gnu::always_inline]] inline Argon<float> reciprocal(Argon<float> x) {
	Argon<float> estimate = reciprocal_estimate(x);
	for (int i = 0; i < kSteps; i++) {
		estimate = estimate * reciprocal_step(x, estimate);
	}
	return estimate;
}

/// 1 / √@p x to about 8 bits (VRSQRTE): refine with reciprocal_sqrt_step(), or take reciprocal_sqrt()
[[gnu::always_inline]] inline Argon<float> reciprocal_sqrt_estimate(Argon<float> x) {
#ifdef __arm__
	return x.ReciprocalSqrtEstimate();
#else
	return a9::lanewise(x, a9::reciprocal_sqrt_estimate);
#endif
}

/// (3 − @p x · @p y) / 2 (VRSQRTS): a Newton step for an estimate y of 1 / √v, as y · reciprocal_sqrt_step(v · y, y)
[[gnu::always_inline]] inline Argon<float> reciprocal_sqrt_step(Argon<float> x, Argon<float> y) {
#ifdef __arm__
	return x.ReciprocalSqrtStep(y);
#else
	return a9::lanewise(x, y, a9::reciprocal_sqrt_step);
#endif
}

/// 1 / √@p x: the estimate and @p kSteps Newton steps (as Argon's ReciprocalSqrtEstimateRefine())
template <int kSteps>
[[gnu::always_inline]] inline Argon<float> reciprocal_sqrt(Argon<float> x) {
	Argon<float> estimate = reciprocal_sqrt_estimate(x);
	for (int i = 0; i < kSteps; i++) {
		estimate = estimate * reciprocal_sqrt_step(x * estimate, estimate);
	}
	return estimate;
}

} // namespace deluge::dsp::neon
