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
#include <algorithm>
#include <argon.hpp>
#include <array>
#include <cmath>
#include <cstdint>

namespace deluge::dsp::fixed::analog {

namespace sine_internal {

/// sin(2πy) for y in [0, ¼], the minimax odd polynomial of degree 7 (Remez, least worst absolute error). Near the
/// Taylor coefficients, (2π)^k / k! alternating in sign, but spread to share the error across the range. In order: y,
/// y³, y⁵, y⁷
alignas(16) inline constexpr std::array<float, 4> kPolynomial{6.283164024f, -41.33714294f, 81.34076691f, -70.99343109f};

/// @p turns (in [−½, ½) of a cycle) folded into [−¼, ¼], where the series converges fast: sin(2π(½ − a)) = sin(2πa).
/// The sign put back onto the folded magnitude with one bitwise select, not a compare, a negate and a select
template <class V>
[[gnu::always_inline]] inline V fold_quarter(V turns) {
	const V magnitude = turns.Absolute();
	const V folded = magnitude.Min(V{0.5f} - magnitude);
	return UintOf<V>{0x80000000u}.BitwiseSelect(turns, folded);
}

/// sin(2πy), y in [−¼, ¼]: the polynomial, in Horner form in y² (within 8e-7, in float). Its coefficients loaded here
/// as one vector, each broadcast or multiplied by from its lane: one register for a moment, where four broadcast
/// constants would take four all through a loop, and the fused FM loop (part.cpp) renders two sines and needs all 16
template <class V>
[[gnu::always_inline]] inline V sine_of_quarter(V y) {
	Argon<float> k = load_here(kPolynomial.data());
	const V y2 = y * y;
	V series = V{k.GetLane<2>()}.MultiplyAdd(y2, k.GetLane<3>());
	series = V{k.GetLane<1>()}.MultiplyAdd(y2, series);
	series = V{k.GetLane<0>()}.MultiplyAdd(y2, series);
	return y * series;
}

} // namespace sine_internal

/// A plain sine, sin(2π · phase), as a polynomial: NEON arithmetic only. (A table sine has to gather, and NEON can't,
/// so it moves each lane's index out to the core registers, which stalls the A9 every time.) No params, no edges: the
/// FM and ring warpers' base shape
struct PureSineCore {
	static constexpr bool kSmooth = true; ///< No edges: nothing to band limit
	struct Coeffs {};

	static Coeffs coeffs(const BlockParams& /*params*/) { return {}; }

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& /*coeffs*/, const Lanes<V>& x) {
		using namespace sine_internal;
		return sine_of_quarter(fold_quarter(signed_turns(x.phase)));
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array: a memset every block
		return none;
	}
};
static_assert(OscillatorCore<PureSineCore>);

/// The sine oscillator: a sine with a third harmonic in colour. Its other control, the oscillator's shape menu, is its
/// feedback (voice_virtual_analog.cpp), which the driver applies; timbre isn't used.
///
/// Colour moves it toward sin³, |colour| of the way: (1 − c) · sin + c · sin³, and sin³ = (3 sin x − sin 3x) / 4, so
/// a third harmonic comes in against the fundamental, the wave's sides steepening and its top flattening. Scaled back
/// to the plain sine's loudness (RMS), so colour changes the tone, not the level.
///
/// Smooth whatever the colour (sin³ has no corners), so there's never anything to band limit. evaluate() does the same
/// work at any colour, with no branches: 3 vector ops for 4 samples past the sine, the scale folded into the blend.
struct SineCore {
	static constexpr bool kSmooth = true; ///< No edges at any setting: nothing to band limit

	struct Coeffs {
		/// What evaluate() reads, as a row (ConstantRows): {(1 − cube) · scale, cube · scale}, the scale bringing it
		/// back to the plain sine's RMS
		ConstantRows<1> rows;
	};

	static Coeffs coeffs(const BlockParams& params) {
		const float c = std::min(std::abs((params.colour.start + params.colour.end) * 0.5f), 1.f);
		// The power (mean square) toward sin³, as a sine's: E[((1 − c) sin + c sin³)²], from the ½, ⅜ and 5/16 of sin²,
		// sin⁴ and sin⁶, against the sine's ½
		const float power = ((1.f - c) * (1.f - c) * 0.5f) + (2.f * c * (1.f - c) * 0.375f) + (c * c * 0.3125f);
		const float scale = std::sqrt(0.5f / power);
		return {.rows = {(1.f - c) * scale, c * scale, 0.f, 0.f}};
	}

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		using namespace sine_internal;
		const V sine = sine_of_quarter(fold_quarter(signed_turns(x.phase)));
		// ((1 − c) sin + c sin³), scaled. The constants loaded and broadcast where they're used (rows), so the loop
		// holds none
		Argon<float> k = load_row_here(coeffs.rows, 0);
		const V keep{k.GetLane<0>()};
		return sine * keep.MultiplyAdd(sine * sine, k.GetLane<1>());
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array: a memset every block
		return none;
	}
};
static_assert(OscillatorCore<SineCore>);

} // namespace deluge::dsp::fixed::analog
