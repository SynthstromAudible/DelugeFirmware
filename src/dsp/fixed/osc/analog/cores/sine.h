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
#include <numbers>

namespace deluge::dsp::fixed::analog {

/// A sine, sin(2π · phase), as a polynomial: NEON arithmetic only. (A table sine has to gather, and NEON can't, so it
/// moves each lane's index out to the core registers, which stalls the A9 every time.) No params yet, and no edges.
/// It's the FM warper's base shape
struct SineCore {
	struct Coeffs {};

	static Coeffs coeffs(const BlockParams& /*params*/) { return {}; }

	[[gnu::always_inline]] static Argon<float> evaluate(const Coeffs& /*coeffs*/, const Lanes& x) {
		// The phase read as signed is the same angle, in [−½, ½) of a cycle
		const Argon<float> turns = x.phase.As<int32_t>().ConvertTo<float, 32>();
		// Folded into [−¼, ¼], where the series converges fast: sin(2π(½ − a)) = sin(2πa)
		const Argon<float> magnitude = turns.Absolute();
		const Argon<float> folded = magnitude.Min(Argon<float>{0.5f} - magnitude);
		const Argon<float> y = (turns < Argon<float>{0.f}).Select(Argon<float>{0.f} - folded, folded);
		const Argon<float> z = y * Argon<float>{2.f * std::numbers::pi_v<float>};
		const Argon<float> z2 = z * z;
		// The Taylor series to z⁹, in Horner form: within 4e-6 over ±π/2
		Argon<float> series = Argon<float>{-1.f / 5040.f}.MultiplyAdd(z2, Argon<float>{1.f / 362880.f});
		series = Argon<float>{1.f / 120.f}.MultiplyAdd(z2, series);
		series = Argon<float>{-1.f / 6.f}.MultiplyAdd(z2, series);
		series = Argon<float>{1.f}.MultiplyAdd(z2, series);
		return z * series;
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array: a memset every block
		return none;
	}
};
static_assert(OscillatorCore<SineCore>);

} // namespace deluge::dsp::fixed::analog
