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

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/u32_pack.h"

#include <numbers>

/// @file
/// @brief fp::exp2_fast: 2^x four lanes at a time with no libm, for per-block coefficients (the mode tables' voicing,
/// the FDN's line gains).
namespace deluge::dsp::fp {

/// @brief 2^@p x for x in [−60, 60], within 4e-6 relative: the nearest whole exponent into the float's exponent bits,
/// a quintic on the rest, in [−½, ½]. No libm.
[[nodiscard, gnu::always_inline]] inline Pack<f32, 4> exp2_fast(Pack<f32, 4> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using P = Pack<f32, 4>;
	using U = U32Pack<4>;
	const P c = min(max(x, P{-60.f}), P{60.f});
	const U whole = to_int_bits(c + P{60.5f}) - U{60U}; // floor(c + ½): the conversion truncates a positive
	const P f = c - from_int_bits(whole);
	const P p =
	    P{1.f}
	    + (f
	       * (P{std::numbers::ln2_v<f32>}
	          + (f * (P{0.24022651f} + (f * (P{0.05550411f} + (f * (P{0.00961813f} + (f * P{0.00133336f})))))))));
	return from_bits(bits(p) + (whole << 23));
}

} // namespace deluge::dsp::fp
