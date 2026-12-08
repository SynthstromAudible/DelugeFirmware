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

#include <bit>
#include <cstdint>

namespace deluge::dsp {

/// 2^x for one value, for |x| < 126: relative error under 2e-7, as good as float gets. About 12 instructions in the
/// VFP registers, for per-block work (a ratio from semitones, an envelope's curve) where the library's exp2f would be
/// a call costing several times as much. Its own header, with no Argon, so the envelopes (modulation/envelope_curve.h)
/// can share it; fast_math.h has the same fit 4 lanes at a time.
[[gnu::always_inline]] constexpr float fast_exp2(float x) {
	auto whole = static_cast<int32_t>(x); // toward zero
	float fraction = x - static_cast<float>(whole);
	if (fraction < 0.f) { // floor, for negative x
		fraction += 1.f;
		whole -= 1;
	}
	// A weighted least-squares fit of 2^f on [0, 1], by Horner
	float p = 0.00185888436f;
	p = (p * fraction) + 0.00903089405f;
	p = (p * fraction) + 0.0557939352f;
	p = (p * fraction) + 0.240164314f;
	p = (p * fraction) + 0.693151594f;
	p = (p * fraction) + 1.f;
	return std::bit_cast<float>(std::bit_cast<int32_t>(p) + (whole << 23));
}

} // namespace deluge::dsp
