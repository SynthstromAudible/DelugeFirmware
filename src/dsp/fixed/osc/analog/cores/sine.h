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

/// @file
/// @brief The sine cores: a sine with its own feedback, as a phase warp rather than a loop.
///
/// A sine fed back into itself with no delay, y = sin(θ + β·y), is a sine read at a warped phase (Kepler's equation,
/// u = θ + β sin u): the warp hurries through the zero crossing and dawdles over the far side, turning the wave toward
/// a saw as β goes to 1. The cores read the sine at a cheap warp of that shape, on a = |t| (t the phase in [−½, ½)):
///
///   W(a) = a (1 + m + 2m·a) / (1 + 4m·a)
///
/// with m fitted to β (warp_of()) so the harmonics match the exact wave's: within 1.2 dB above −30 dB, across the
/// knob (tests/spec/va_sine_spec.cpp). Per sample: a reciprocal, a few multiply-adds and a short cosine polynomial,
/// the same work at any setting.
namespace deluge::dsp::fixed::analog {

namespace sine_internal {

/// cos(2πv) for v in [−¼, ¼], the minimax even polynomial of degree 6 with its constant term 1 (least worst absolute
/// error): its coefficients of v², v⁴, v⁶. Within 8e-6, which is far closer than the warp is to the exact wave anyway
alignas(16) inline constexpr std::array<float, 4> kCosine{-19.73666763f, 64.69063568f, -78.49544525f, 0.f};

/// β for a block: its shape's mean, 0 to 1 across the knob
[[gnu::always_inline]] inline float beta_of(BlockParams::Ramp shape) {
	return std::min(std::abs((shape.start + shape.end) * 0.5f), 1.f);
}

/// The warp's m for feedback @p beta, fitted to Kepler's solution (see the file's comment): for each β, the m whose
/// harmonics' levels in dB come closest to the exact wave's, then this curve through them (least relative error). Near
/// 1.3 β / (1 − β) for most of the knob, falling short of that toward 1, where the exact wave's zero crossing turns
/// vertical and no smooth warp follows it. Called once a block per sine unit, from its coeffs(); nothing else divides by
/// it (steepest() reads m back from the Coeffs)
[[gnu::always_inline]] inline float warp_of(float beta) {
	return 1.2977f * beta / (1.f - (0.9274f * beta));
}

/// The warp's row, for warp @p m, as warped_sine() reads it: {2m, 4m, 0, 0}
[[gnu::always_inline]] inline std::array<float, 4> warp_row(float m) {
	return {2.f * m, 4.f * m, 0.f, 0.f};
}

/// The warped sine, at @p phase, for the warp in row 0 of @p rows (warp_row()): the sign of t on sin(2π W(|t|)). For
/// either width (V), and any core's rows that start with the warp's (ConstantRows).
///
/// Read as cos 2πv, v = W − ¼, in [−¼, ¼], where the cosine needs no folding and is never negative (so t's sign goes
/// on with one bitwise select). And v straight from the warp, the ¼ taken in: v = (a (1 + 2m·a) − ¼) / (1 + 4m·a).
/// Each step waits on the one before (a multiply-accumulate takes 9 or 10 cycles on the A9), so the chain is kept
/// short: the warp's numerator and its reciprocal side by side, then the cosine in Estrin's form
template <class V, class Rows>
[[gnu::always_inline]] inline V warped_sine(const Rows& rows, UintOf<V> phase) {
	const V turns = signed_turns(phase); // t, in [−½, ½)
	const V a = turns.Absolute();
	Argon<float> k = load_row_here(rows, 0);
	const V denominator = V{1.f}.MultiplyAdd(a, k.GetLane<1>());                 // 1 + 4m·a
	const V numerator = V{-0.25f}.MultiplyAdd(a, V{1.f}.MultiplyAdd(a, k.GetLane<0>())); // a (1 + 2m·a) − ¼
	// 1 / denominator: NEON's estimate is good to about 1 part in 256 (and a staircase: it's a table lookup), and one
	// Newton step squares that relative error, to about 2e-5. v = W − ¼ is at most ¼, so its error is at most about 5e-6
	// of a cycle, which moves the cosine (slope 2π) by about 3e-5: −90 dB, and far inside the warp's own distance from
	// the exact wave
	V inverse = denominator.ReciprocalEstimate();
	inverse = inverse * denominator.ReciprocalStep(inverse);
	const V v = numerator * inverse;                         // W(|t|) − ¼
	const V v2 = v * v;
	const V v4 = v2 * v2;
	Argon<float> c = load_here(kCosine.data());
	const V low = V{1.f}.MultiplyAdd(v2, c.GetLane<0>());
	const V size = low.MultiplyAdd(v4, V{c.GetLane<1>()}.MultiplyAdd(v2, c.GetLane<2>())); // cos 2πv = sin 2πW
	return UintOf<V>{0x80000000u}.BitwiseSelect(turns, size);
}

} // namespace sine_internal

/// The warpers' sine (FM's and ring's base shape): the fed back sine, shape its feedback, β = |shape| (0 to 1). Timbre
/// and colour aren't read: they're the warp's (its ratio and depth).
struct FeedbackSineCore {
	static constexpr bool kSmooth = true; ///< Smooth at any feedback: nothing to band limit

	struct Coeffs {
		ConstantRows<1> rows; ///< What evaluate() reads: the warp (sine_internal::warp_row())
	};

	static Coeffs coeffs(const BlockParams& params) {
		using namespace sine_internal;
		return {.rows = warp_row(warp_of(beta_of(params.shape)))};
	}

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		return sine_internal::warped_sine<V>(coeffs.rows, x.phase);
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array: a memset every block
		return none;
	}

	/// The steepest the wave gets with @p coeffs, as its slope over the plain sine's steepest (2π a cycle): the warp's
	/// slope at the zero crossing, 1 + m, where it's steepest. m read back from the warp's row ({2m, 4m, ...}), so the
	/// division isn't done again. For a warp that bounds how fast it moves its target (FmWarp::slew())
	static float steepest(const Coeffs& coeffs) { return 1.f + (0.5f * coeffs.rows[0]); }
};
static_assert(OscillatorCore<FeedbackSineCore>);

/// The sine oscillator: the fed back sine (FeedbackSineCore), shape its feedback, with colour moving it toward its
/// cube. Timbre isn't used.
///
/// Colour moves it toward y³, |colour| of the way: (1 − c)·y + c·y³. On the plain sine that's sin³ = (3 sin x −
/// sin 3x) / 4, a third harmonic coming in against the fundamental, the sides steepening and the top flattening.
/// Scaled back to the plain sine's loudness (RMS), so colour changes the tone, not the level: exactly at no feedback,
/// near enough with it. As y · (keep + cube · y²): the same work at any colour.
struct SineCore {
	static constexpr bool kSmooth = true; ///< No edges at any setting: nothing to band limit

	struct Coeffs {
		/// What evaluate() reads: the warp (sine_internal::warp_row()), then the colour, the output as
		/// y · (keep + cube · y²): {keep, cube, 0, 0}
		ConstantRows<2> rows;
	};

	static Coeffs coeffs(const BlockParams& params) {
		using namespace sine_internal;
		const float c = std::min(std::abs((params.colour.start + params.colour.end) * 0.5f), 1.f);
		// The power (mean square) toward sin³, as a sine's: E[((1 − c) sin + c sin³)²], from the ½, ⅜ and 5/16 of sin²,
		// sin⁴ and sin⁶, against the sine's ½
		const float power = ((1.f - c) * (1.f - c) * 0.5f) + (2.f * c * (1.f - c) * 0.375f) + (c * c * 0.3125f);
		const float scale = std::sqrt(0.5f / power);
		const std::array<float, 4> warp = warp_row(warp_of(beta_of(params.shape)));
		return {.rows = {warp[0], warp[1], warp[2], warp[3], (1.f - c) * scale, c * scale, 0.f, 0.f}};
	}

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		const V y = sine_internal::warped_sine<V>(coeffs.rows, x.phase);
		Argon<float> k = load_row_here(coeffs.rows, 1);
		return y * V{k.GetLane<0>()}.MultiplyAdd(y * y, k.GetLane<1>());
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array: a memset every block
		return none;
	}
};
static_assert(OscillatorCore<SineCore>);

} // namespace deluge::dsp::fixed::analog
