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

#include <numbers>

/// @file
/// @brief tan(π·fc) over the lanes of V (f32, or a Pack): multiplies, adds and dsp::reciprocal (the NEON estimate and
/// its exact host emulation), so a lane gives the scalar's bits, on the host and the A9 alike. For a block's
/// coefficients, not a sample's step.
namespace deluge::dsp::fp {

/// @brief tan(π·@p fc) in each lane for @p fc in (0, 0.49]: reduced about ¼ (tan(π·fc), or 1/tan(π·(½ − fc)) above ¼,
/// exact subtractions there), the sine and cosine by their series on [0, π/4], the quotient by dsp::reciprocal; within
/// 2⁻²⁰ relative of the true value.
template <class V>
[[nodiscard]] inline V tan_pi(V fc) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using dsp::select;
	const auto upper = V{0.25f} < fc;
	const V r = select(upper, V{0.5f} - fc, fc);
	const V x = V{std::numbers::pi_v<f32>} * r;
	const V x2 = x * x;
	// sin x = x(1 − x²/3! + x⁴/5! − …), cos x = 1 − x²/2! + …, to x¹³ and x¹²: far below a float's ulp on [0, π/4]
	V s = V{1.f / 6227020800.f};
	s = V{-1.f / 39916800.f} + (x2 * s);
	s = V{1.f / 362880.f} + (x2 * s);
	s = V{-1.f / 5040.f} + (x2 * s);
	s = V{1.f / 120.f} + (x2 * s);
	s = V{-1.f / 6.f} + (x2 * s);
	s = x + (x * (x2 * s));
	V c = V{1.f / 479001600.f};
	c = V{-1.f / 3628800.f} + (x2 * c);
	c = V{1.f / 40320.f} + (x2 * c);
	c = V{-1.f / 720.f} + (x2 * c);
	c = V{1.f / 24.f} + (x2 * c);
	c = V{-0.5f} + (x2 * c);
	c = V{1.f} + (x2 * c);
	const V num = select(upper, c, s);
	const V den = select(upper, s, c);
	return num * reciprocal(den);
}

} // namespace deluge::dsp::fp
