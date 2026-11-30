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

/// 2^x in every lane, for |x| < 126 (outside that the exponent wraps: clamp first if x can get there).
///
/// Relative error under 2e-7, so as good as float gets. The polynomial is the same fit as the envelopes' scalar
/// fastExp2 (modulation/envelope_curve.h), so a curve drawn with either looks the same. About 14 instructions per 4
/// lanes on the A9: no division, no table, no branch.
[[gnu::always_inline]] inline Argon<float> fast_exp2(Argon<float> x) {
	// floor(x), from a conversion that truncates toward zero: a negative x with a fraction truncated up, so step down
	const Argon<float> truncated = x.ConvertTo<int32_t>().ConvertTo<float>();
	const Argon<float> floored = (truncated > x).Select(truncated - Argon<float>{1.f}, truncated);
	const Argon<float> fraction = x - floored; // in [0, 1)

	// 2^fraction, a weighted least-squares fit on [0, 1], by Horner
	Argon<float> p{0.00185888436f};
	p = Argon<float>{0.00903089405f}.MultiplyAdd(p, fraction);
	p = Argon<float>{0.0557939352f}.MultiplyAdd(p, fraction);
	p = Argon<float>{0.240164314f}.MultiplyAdd(p, fraction);
	p = Argon<float>{0.693151594f}.MultiplyAdd(p, fraction);
	p = Argon<float>{1.f}.MultiplyAdd(p, fraction);

	// times 2^floor(x): add it straight into the exponent field
	const Argon<int32_t> exponent = floored.ConvertTo<int32_t>().ShiftLeft<23>();
	return (p.As<int32_t>() + exponent).As<float>();
}

} // namespace deluge::dsp
