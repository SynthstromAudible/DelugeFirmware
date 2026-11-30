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

#include "dsp/fixed/osc/analog/core.h"
#include <argon.hpp>

namespace deluge::dsp::fixed::analog {

/// A sine, sin(2π · phase), as a polynomial: NEON arithmetic only. (A table sine has to gather, and NEON can't, so it
/// moves each lane's index out to the core registers, which stalls the A9 every time.) No params yet, and no edges.
/// It's the FM warper's base shape
struct SineCore {
	static constexpr bool kSmooth = true; ///< No edges: nothing to band limit
	struct Coeffs {};

	static Coeffs coeffs(const BlockParams& /*params*/) { return {}; }

	[[gnu::always_inline]] static Argon<float> evaluate(const Coeffs& /*coeffs*/, const Lanes& x) {
		// The phase read as signed is the same angle, in [−½, ½) of a cycle
		const Argon<float> turns = x.phase.As<int32_t>().ConvertTo<float, 32>();
		// Folded into [−¼, ¼], where the series converges fast: sin(2π(½ − a)) = sin(2πa). turns' sign put back onto
		// the folded magnitude with one bitwise select, not a compare, a negate and a select
		const Argon<float> magnitude = turns.Absolute();
		const Argon<float> folded = magnitude.Min(Argon<float>{0.5f} - magnitude);
		const Argon<float> y = Argon<uint32_t>{0x80000000u}.BitwiseSelect(turns, folded);
		// An odd polynomial to y⁷, in Horner form in y²: within 8e-7 over a quarter cycle (in float), closer than the
		// Taylor series to y⁹ and a multiply-add shorter. Its coefficients loaded here as one vector, each broadcast
		// or multiplied by from its lane: one register for a moment, where four broadcast constants would take four
		// all through a loop, and the fused FM loop (part.cpp) renders two sines and needs all 16 it has
		Argon<float> k = load_here(kPolynomial.data());
		const Argon<float> y2 = y * y;
		Argon<float> series = Argon<float>{k.GetLane<2>()}.MultiplyAdd(y2, k.GetLane<3>());
		series = Argon<float>{k.GetLane<1>()}.MultiplyAdd(y2, series);
		series = Argon<float>{k.GetLane<0>()}.MultiplyAdd(y2, series);
		return y * series;
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array: a memset every block
		return none;
	}

private:
	/// sin(2πy) for y in [0, ¼], the minimax odd polynomial of degree 7 (Remez, least worst absolute error). Near
	/// the Taylor coefficients, (2π)^k / k! alternating in sign, but spread to share the error across the range. In
	/// order: y, y³, y⁵, y⁷
	alignas(16) static constexpr std::array<float, 4> kPolynomial{6.283164024f, -41.33714294f, 81.34076691f,
	                                                              -70.99343109f};
};
static_assert(OscillatorCore<SineCore>);

} // namespace deluge::dsp::fixed::analog
