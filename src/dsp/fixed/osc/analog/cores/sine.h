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

/// @p turns of a cycle (|turns| below 128) as a phase, UQ32: whole cycles wrap away. Converted with 24 fractional bits
/// so it can't saturate, then shifted up to 32
template <class V>
[[gnu::always_inline]] inline UintOf<V> phase_of_turns(V turns) {
	return turns.template ConvertTo<int32_t, 24>().template As<uint32_t>().template ShiftLeft<8>();
}

/// sin(2πz) for a scalar z, any size: once a block, for the levels
inline float sine_of(float z) {
	z -= static_cast<float>(static_cast<int32_t>(z));    // (−1, 1)
	z = z >= 0.5f ? z - 1.f : (z < -0.5f ? z + 1.f : z); // [−½, ½)
	const float magnitude = std::abs(z);
	const float y = std::copysign(std::min(magnitude, 0.5f - magnitude), z);
	const float y2 = y * y;
	return y * (kPolynomial[0] + y2 * (kPolynomial[1] + y2 * (kPolynomial[2] + y2 * kPolynomial[3])));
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

/// The sine oscillator: a sine, with its smoothness in timbre and a third harmonic in colour.
///
/// The sine is read through a triangle (its phase folded into a quarter cycle, rising and falling: the folded phase
/// is a triangle wave), and both controls work on that:
/// - Timbre < 0 makes it less smooth: the wave moves toward that triangle itself, all the way at −1. Its corners come
///   in at the top and bottom of the cycle.
/// - Timbre > 0 folds it: the triangle is scaled up, by 1 + 3 · timbre, before the sine, so the sine runs past its
///   peak and folds back down, up to four times over: the smooth, bright wavefolding of a sine shaper driven hard.
///   (Where the scaled triangle turns, it makes a corner, unless the fold's an odd number.)
/// - Colour moves it toward sin³, |colour| of the way: (3 sin x − sin 3x) / 4, so a third harmonic coming in against
///   the fundamental, the wave's sides steepening and its top flattening.
/// Each is scaled back to the plain sine's loudness (RMS), so the controls change the tone, not the level. The corners,
/// a quarter and three quarters through the cycle, are listed as edges whenever timbre isn't 0.
///
/// evaluate() does the same work whatever the controls, with no branches (as SawCore): the triangle is always scaled
/// (by 1 unfolded), and the triangle and sin³ always blended in (at 0 when their controls are).
struct SineCore {

	struct Coeffs {
		bool triangle; ///< Timbre below 0
		bool folds;    ///< Timbre above 0
		bool cubes;    ///< Colour not 0
		float toward;  ///< How far toward the triangle, 0 to 1
		float fold;    ///< The triangle's scale before the sine: 1 + 3 · timbre
		float cube;    ///< How far toward sin³, 0 to 1
		float scale;   ///< What brings it back to the plain sine's RMS
		/// What evaluate() reads, as a row (ConstantRows): {fold, toward, (1 − cube) · scale, cube · scale}
		ConstantRows<1> rows;
	};

	/// How far full timbre folds: the triangle scaled up to this
	static constexpr float kMaxFold = 4.f;

	static Coeffs coeffs(const BlockParams& params) {
		const float timbre = timbre_of(params);
		const float colour = colour_of(params);
		Coeffs coeffs{.triangle = timbre < 0.f,
		              .folds = timbre > 0.f,
		              .cubes = colour != 0.f,
		              .toward = std::max(-timbre, 0.f),
		              .fold = 1.f + ((kMaxFold - 1.f) * std::max(timbre, 0.f)),
		              .cube = colour,
		              .scale = 1.f};
		if (!coeffs.triangle && !coeffs.folds && !coeffs.cubes) {
			coeffs.rows = {coeffs.fold, coeffs.toward, 1.f, 0.f};
			return coeffs;
		}
		// The power (mean square) each makes of a full scale wave, against the sine's ½. Toward the triangle: the
		// sine's and triangle's ½ and ⅓, and their product's 4/π²
		float power = 0.5f;
		if (coeffs.triangle) {
			const float k = coeffs.toward;
			power = ((1.f - k) * (1.f - k) * 0.5f) + (2.f * k * (1.f - k) * 0.40528473f) + (k * k / 3.f);
		}
		else if (coeffs.folds) {
			// sin²(2πu) averaged over u in [0, fold / 4], the scaled triangle's range
			const float g = coeffs.fold;
			power = 0.5f - (sine_internal::sine_of(g * 0.5f) / (6.2831853f * g));
		}
		// Toward sin³ (as if from a sine): E[((1 − c) sin + c sin³)²], the ½, ⅜ and 5/16 of sin², sin⁴ and sin⁶
		const float c = coeffs.cube;
		const float cubed = ((1.f - c) * (1.f - c) * 0.5f) + (2.f * c * (1.f - c) * 0.375f) + (c * c * 0.3125f);
		coeffs.scale = 0.5f / std::sqrt(power * cubed);
		coeffs.rows = {coeffs.fold, coeffs.toward, (1.f - c) * coeffs.scale, c * coeffs.scale};
		return coeffs;
	}

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		using namespace sine_internal;
		const V y = fold_quarter(signed_turns(x.phase)); // the triangle, in turns: ±¼ at its peaks
		// The constants loaded and broadcast where they're used (rows), so the loop holds none. Folded: the triangle
		// scaled, back to a phase and folded again (scaled by 1, the triangle itself)
		Argon<float> k = load_row_here(coeffs.rows, 0);
		const V sine = sine_of_quarter(fold_quarter(signed_turns(phase_of_turns(y.Multiply(k.GetLane<0>())))));
		const V softened = sine.MultiplyAdd((y * V{4.f}) - sine, k.GetLane<1>()); // toward the triangle, ±1
		// ((1 − c) sin + c sin³), scaled
		Argon<float> again = load_row_here(coeffs.rows, 0);
		const V keep{again.GetLane<2>()};
		return softened * keep.MultiplyAdd(softened * softened, again.GetLane<3>());
	}

	static EdgeList edges(const Coeffs& coeffs) {
		EdgeList edges;                        // not `{}`, which zeroes its array
		if (coeffs.triangle || coeffs.folds) { // the triangle's turns: a quarter and three quarters through
			edges.add({.phase = 0x40000000u, .kind = Edge::Kind::CORNER});
			edges.add({.phase = 0xC0000000u, .kind = Edge::Kind::CORNER});
		}
		return edges;
	}

private:
	/// The block's timbre and colour (at its middle), as coeffs() takes them
	static float timbre_of(const BlockParams& params) {
		return std::clamp((params.timbre.start + params.timbre.end) * 0.5f, -1.f, 1.f);
	}
	static float colour_of(const BlockParams& params) {
		return std::min(std::abs((params.colour.start + params.colour.end) * 0.5f), 1.f);
	}
};
static_assert(OscillatorCore<SineCore>);

} // namespace deluge::dsp::fixed::analog
