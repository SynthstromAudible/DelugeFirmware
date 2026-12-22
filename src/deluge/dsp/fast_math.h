/*
 * Copyright © 2024-2025 Owlet Records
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
 *
 * --- Additional terms under GNU GPL version 3 section 7 ---
 * This file requires preservation of the above copyright notice and author attribution
 * in all copies or substantial portions of this file.
 */

#pragma once

#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace deluge::dsp {

/// Fast approximations for DSP control-rate maths, where small errors aren't heard. Ported from owlet-firmware with
/// the arithmetic unchanged: the multiband compressor's (DOTT's) response was tuned by ear against these.

/// exp(x) by Schraudolph's method: the float's bits read as 2^(x/ln 2), with a quadratic tweak. Exactly 1 at x = 0;
/// several percent out elsewhere. x is clamped to ±20.
[[gnu::always_inline]] inline float fastExp(float x) {
	x = std::fmax(-20.0f, std::fmin(20.0f, x));
	// 12102203 = 2^23 / ln(2), 1065353216 = 127 << 23 (the exponent bias)
	const auto bits = static_cast<int32_t>((12102203.0f * x) + 1065353216.0f);
	const float correction = 1.0f + (x * (0.08f * x));
	return std::bit_cast<float>(bits) * correction;
}

/// Natural log from the float's exponent and a cubic in its mantissa. Within about 1% for x > 0; -100 for x <= 0.
[[gnu::always_inline]] inline float fastLog(float x) {
	if (x <= 0.0f) {
		return -100.0f;
	}
	auto bits = std::bit_cast<int32_t>(x);
	const int32_t exponent = (bits >> 23) - 127;
	bits = (bits & 0x007FFFFF) | 0x3F800000; // the mantissa, in [1, 2)
	const float t = std::bit_cast<float>(bits) - 1.0f;
	const float log_mantissa = t * (1.0f - t * (0.5f - t * 0.33f));
	return (static_cast<float>(exponent) * std::numbers::ln2_v<float>)+log_mantissa;
}

/// tan(x) by a Padé (5,4) approximant, close for |x| < pi/2: for filter coefficients up to about 0.48 of the sample
/// rate.
[[gnu::always_inline]] inline float fastTan(float x) {
	const float x2 = x * x;
	const float x4 = x2 * x2;
	return x * (945.0f - 105.0f * x2 + x4) / (945.0f - 420.0f * x2 + 15.0f * x4);
}

} // namespace deluge::dsp
