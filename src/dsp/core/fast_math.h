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

#include "dsp/core/fast_exp2.h"
#include <argon.hpp>
#include <cstdint>

/// @file
/// @brief Transcendentals NEON has no instruction for, as short branch-free Argon sequences.
///
/// Only uses what Argon already has, so any of these could move into Argon itself unchanged.
namespace deluge::dsp {

/// 2^x in every lane, for |x| < 126 (from there to 128 the result runs out of exponent, and past it x is taken as 128:
/// clamp first if x can get there).
///
/// Relative error under 2e-7, so as good as float gets. The polynomial is the same fit as the envelopes' scalar
/// fast_exp2 (fast_exp2.h), so a curve drawn with either looks the same. About 14 instructions per 4 lanes on the A9:
/// no division, no table, no branch.
///
/// The A9 takes 9 cycles over a multiply-add before the next can use it, so it's three deep here, where Horner's rule
/// would be five
[[gnu::always_inline]] inline Argon<float> fast_exp2(Argon<float> x) {
	// x with 24 bits after the point: its top byte is floor(x), negative x included, and the rest the fraction, [0, 1)
	const Argon<int32_t> fixed = x.ConvertTo<int32_t, 24>();
	const Argon<float> f = (fixed & Argon<int32_t>{0x00FFFFFF}).ConvertTo<float, 24>();

	// 2^f, a weighted least-squares fit on [0, 1], two terms at a time
	const Argon<float> squared = f * f;
	const Argon<float> high = Argon<float>{0.00903089405f}.MultiplyAdd(f, 0.00185888436f);
	const Argon<float> middle = Argon<float>{0.240164314f}.MultiplyAdd(f, 0.0557939352f);
	const Argon<float> low = Argon<float>{1.f}.MultiplyAdd(f, 0.693151594f);
	const Argon<float> p = low.MultiplyAdd(middle.MultiplyAdd(high, squared), squared);

	// times 2^floor(x): add it straight into the exponent field
	const Argon<int32_t> exponent = fixed.ShiftRight<24>().ShiftLeft<23>();
	return (p.As<int32_t>() + exponent).As<float>();
}

/// log2(x) in every lane, for x > 0 (zero, negatives, denormals, infinity and NaN give garbage, not a trap).
///
/// Absolute error under 3e-6 of an octave (about 0.005 cent), measured over 0.01 to 1000, so a mode ratio raised to a
/// power and brought back through fast_exp2 stays well inside a cent. Exact at every power of two, because the
/// polynomial has no constant term and the mantissa of a power of two is 1. No division, table or branch, and as few
/// multiply-adds deep as fast_exp2()
[[gnu::always_inline]] inline Argon<float> fast_log2(Argon<float> x) {
	const Argon<int32_t> bits = x.As<int32_t>();

	// the exponent field (x is positive, so there is no sign bit to strip) less its bias is the whole octaves
	const Argon<float> octaves = (bits.ShiftRight<23>() - Argon<int32_t>{127}).ConvertTo<float>();

	// the mantissa with the exponent forced to 0, so m in [1, 2); t = m - 1 in [0, 1)
	const Argon<int32_t> mantissaBits = (bits & Argon<int32_t>{0x007fffff}) | Argon<int32_t>{0x3f800000};
	const Argon<float> t = mantissaBits.As<float>() - Argon<float>{1.f};

	// log2(1 + t), a weighted least-squares fit on [0, 1] with no constant term, two terms at a time
	const Argon<float> squared = t * t;
	const Argon<float> high = Argon<float>{0.1234513595700264f}.MultiplyAdd(t, -0.026457404717803f);
	const Argon<float> middle = Argon<float>{0.45827075839042664f}.MultiplyAdd(t, -0.27953800559043884f);
	const Argon<float> low = Argon<float>{1.442553162574768f}.MultiplyAdd(t, -0.7182819247245789f);
	const Argon<float> p = low.MultiplyAdd(middle.MultiplyAdd(high, squared), squared);
	return octaves.MultiplyAdd(p, t);
}

} // namespace deluge::dsp
