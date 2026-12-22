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
/// with m fitted to β (store_warp_row()) so the harmonics match the exact wave's: within 1.2 dB above −30 dB, across
/// the knob (tests/spec/va_sine_spec.cpp). Per sample: a reciprocal, a few multiply-adds and a short cosine polynomial,
/// the same work at any setting.
namespace deluge::dsp::fixed::analog {

namespace sine_internal {

/// cos(πw) for w in [−½, ½] (warp_offset()), an even polynomial of degree 4: (z − ¼) (c z − 4) in z = w². Its
/// factors pin it to 1 at w = 0 and to exactly 0 at w = ±½, the zero crossings, so the wave stays continuous there
/// and is never negative before signed_size() puts t's sign on; c = 3.584131 is then the minimax fit (least worst
/// absolute error). Within 9.2e-4 (−61 dB), its worst harmonic −64 dB below the fundamental: it's the warpers'
/// modulation, which the warp's own distance from the exact wave (about a dB in its harmonics) swamps, and a shorter
/// polynomial is a shorter chain every sample. Never steeper than the cosine (its steepest is 0.992 of it), so a bound
/// on how fast the wave moves (FmWarp::slew()) needs no allowance for it.
///
/// Read as its two factors side by side, then a multiply: by Horner's rule the second multiply-add would wait on the
/// first, and a multiply-add takes 10 cycles on the A9 where a multiply takes 6. Here {¼, c, −4, 0}
alignas(16) inline constexpr std::array<float, 4> kCosine{0.25f, 3.584131002f, -4.f, 0.f};

/// cos(πw) and cos(3πw) for w in [−½, ½], each as (z − ¼) · (q0 + q1 z + q2 z²) in z = w²: an even polynomial of
/// degree 6, exactly 0 at w = ±½, the zero crossings, with the q's the minimax fit (least worst absolute error). Here
/// {q0, q1, q2, 0}. SineCore blends the two (colour: cos³ x = (3 cos x + cos 3x) / 4).
///
/// The first is within 8e-6 (−102 dB), so the plain sine is clean. The second only within 2.9e-2: a cosine through
/// three quarters of a cycle is a lot for a cubic in z. It comes in with colour, at most about 0.3 of it, so at full
/// colour the wave is within 9e-3 of the sine and its cube's blend, as a little more of the fifth and seventh
/// harmonics (tests/spec/va_sine_spec.cpp). Two more terms would bring that to 6e-4, for 10 to 15 more cycles per 8
/// samples of every sine oscillator (llvm-mca): the shape's a matter of taste, and the cycles aren't
alignas(16) inline constexpr std::array<float, 4> kCosine1{-3.9999687671661377f, 3.735456705093384f,
                                                           -1.2178009748458862f, 0.f};
alignas(16) inline constexpr std::array<float, 4> kCosine3{-3.884941816329956f, 146.91464233398438f,
                                                           -409.2262268066406f, 0.f};

/// A block's middles (BlockParams::middles()) as the sines take them, each to 0 to 1: lane 2 is β, its shape's size,
/// and lane 1 SineCore's colour, which goes one way (below 0 the plain sine), so clamped rather than its size. As a
/// vector, not by std::min or std::clamp, which wait on the VFP's flags (vmrs)
[[gnu::always_inline]] inline Argon<float> magnitudes(const BlockParams& params) {
	const Argon<float> middles = params.middles();
	const Argon<uint32_t> colour{0u, ~0u, 0u, 0u};
	return colour.BitwiseSelect(middles, middles.Absolute()).Max(Argon<float>{0.f}).Min(Argon<float>{1.f});
}

/// The warp's m for feedback β is kWarpScale · β / (1 − kWarpPole · β), fitted to Kepler's solution (see the file's
/// comment): for each β, the m whose harmonics' levels in dB come closest to the exact wave's, then this curve through
/// them (least relative error). Near 1.3 β / (1 − β) for most of the knob, falling short of that toward 1, where the
/// exact wave's zero crossing turns vertical and no smooth warp follows it
inline constexpr float kWarpScale = 1.2977f;
inline constexpr float kWarpPole = 0.9274f;

/// kWarpScale, times 2 and 4, as the warp's row needs them
alignas(16) inline constexpr std::array<float, 4> kWarpRow{2.f * kWarpScale, 4.f * kWarpScale, 0.f, 0.f};

/// The warp's row (warp_offset()), {2m, 4m, 0, 0} for the warp's m at feedback @p beta, into the 4 floats at @p row.
/// Once a block per sine unit, from its coeffs(); nothing else works m out (steepest() reads it back from the row). The
/// division by a NEON reciprocal estimate and a Newton step (within about 1e-5), not the VFP's divide: that takes about
/// 15 cycles, and holds up whatever comes after it, every block, for every unit
[[gnu::always_inline]] inline void store_warp_row(float* row, float beta) {
	const Argon<float> denominator{1.f - (kWarpPole * beta)};
	Argon<float> inverse = reciprocal_estimate(denominator);
	inverse = inverse * reciprocal_step(denominator, inverse);
	(Argon<float>::Load(kWarpRow.data()) * (inverse * beta)).StoreTo(row);
}

/// Where a sample reads its sine, as cos πw: w = 2 W(@p a) − ½, in [−½, ½], for a = |t| (t the phase in [−½, ½)) and
/// the warp in @p k (its row, store_warp_row(), loaded). With d = 1 + 4m·a, 2W − ½ = (2a (1 + 2m·a) − ½) / d, whose
/// numerator is a·d + (a − ½): a multiply-add on d, done while d's reciprocal is.
///
/// sin 2πW is then cos πw, read where the cosine needs no folding and is never negative, so t's sign goes on with one
/// bitwise select (signed_size()). Each step here waits on the one before (a multiply-accumulate takes 9 or 10 cycles
/// on the A9, a multiply 6), so the chain's kept short: after the reciprocal's estimate e, its Newton step r = 2 − d·e
/// and the numerator times e are side by side, and w is a multiply on from them
template <class V>
[[gnu::always_inline]] inline V warp_offset(Argon<float> k, V a) {
	const V denominator = V{1.f}.MultiplyAdd(a, k.GetLane<1>());   // 1 + 4m·a
	const V numerator = (a - V{0.5f}).MultiplyAdd(a, denominator); // a·d + a − ½
	// 1 / d: NEON's estimate is good to about 1 part in 256 (and a staircase: it's a table lookup), and one Newton step
	// squares that relative error, to about 2e-5. w is at most ½, so its error is at most about 1e-5 (5e-6 of a cycle),
	// which moves the cosine (slope π) by about 3e-5: −90 dB, far inside the warp's own distance from the exact wave
	const V estimate = reciprocal_estimate(denominator);
	return (numerator * estimate) * reciprocal_step(denominator, estimate);
}

/// @p size with the sign of @p turns
template <class V>
[[gnu::always_inline]] inline V signed_size(V turns, V size) {
	return UintOf<V>{0x80000000u}.BitwiseSelect(turns, size);
}

} // namespace sine_internal

/// The warpers' sine (FM's and ring's base shape): the fed back sine, shape its feedback, β = |shape| (0 to 1). Timbre
/// (the warper's own, its modulator's pulse width) and colour (the warp's depth) aren't read. A warper's ratio isn't
/// among its params at all (WarperSetup::ratio).
struct FeedbackSineCore {
	static constexpr bool kSmooth = true; ///< Smooth at any feedback: nothing to band limit

	struct Coeffs {
		ConstantRows<1> rows; ///< What evaluate() reads: the warp (sine_internal::store_warp_row())
		/// steepest(), for a warp that bounds how fast it moves its target. (Also what keeps a Coeffs past 16 bytes:
		/// GCC copies one of exactly 16 through the core registers, twice over, every time one's worked out)
		float steepest;
	};

	static Coeffs coeffs(const BlockParams& params) {
		using namespace sine_internal;
		Coeffs coeffs; // all written
		store_warp_row(coeffs.rows.data(), scalar_lane<2>(magnitudes(params)));
		// The warp's slope at the zero crossing, 1 + m, where it's steepest: m read back from its row ({2m, 4m, ...}),
		// so the division isn't done again
		coeffs.steepest = 1.f + (0.5f * coeffs.rows[0]);
		return coeffs;
	}

	/// The sign of t on cos πw (sine_internal::warp_offset()), the cosine as its two factors in z = w² (kCosine)
	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		using namespace sine_internal;
		const V turns = signed_turns(x.phase);
		const V w = warp_offset(load_row_here(coeffs.rows, 0), turns.Absolute());
		const V z = w * w;
		Argon<float> c = load_here(kCosine.data());
		const V near = z - V{c.GetLane<0>()};                           // z − ¼
		const V far = V{c.GetLane<2>()}.MultiplyAdd(z, c.GetLane<1>()); // c z − 4
		return signed_size(turns, near * far);
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array: a memset every block
		return none;
	}

	/// The steepest the wave gets with @p coeffs, as its slope over the plain sine's steepest (2π a cycle). For a warp
	/// that bounds how fast it moves its target (FmWarp::slew())
	static float steepest(const Coeffs& coeffs) { return coeffs.steepest; }
};
static_assert(OscillatorCore<FeedbackSineCore>);

/// The sine oscillator: the fed back sine (FeedbackSineCore), shape its feedback, with colour moving it toward its
/// cube. Timbre isn't used.
///
/// Colour (0 to 1: its menu goes one way, voice_virtual_analog.cpp) moves it toward y³, colour of the way:
/// (1 − c)·y + c·y³. On the plain sine that's sin³ = (3 sin x − sin 3x) / 4, a third harmonic coming in against the
/// fundamental: the peaks narrow and the wave flattens through its zero crossings. Below 0, where a patch cable can
/// take it, it's the plain sine (not a mirror of the positive side), and above 1 full colour. Scaled back to the plain
/// sine's loudness (RMS), so colour changes the tone, not the level: exactly at no feedback, near enough with it.
///
/// In one polynomial, worked out once a block: the warped sine's size is cos πw (sine_internal::warp_offset()), and
/// keep · cos + cube · cos³ = (keep + ¾ cube) cos πw + ¼ cube cos 3πw, a blend of two polynomials in w² (kCosine1,
/// kCosine3) that's one polynomial in w², its coefficients blended. So colour costs nothing per sample, and is the
/// same work at any setting.
struct SineCore {
	static constexpr bool kSmooth = true; ///< No edges at any setting: nothing to band limit

	struct Coeffs {
		/// What evaluate() reads: the warp (sine_internal::store_warp_row()), then the blend's {q0, q1, q2} and the ¼
		/// of its (z − ¼)
		ConstantRows<2> rows;
	};

	/// Once a block, for every carrier of every voice, so without a divide or a square root: the VFP's take about 15
	/// cycles each and hold up what comes after
	static Coeffs coeffs(const BlockParams& params) {
		using namespace sine_internal;
		const Argon<float> magnitude = magnitudes(params);
		const float c = scalar_lane<1>(magnitude);
		// The level, back to the plain sine's RMS: E[((1 − c) sin + c sin³)²] is ½ − c/4 + c²/16 (from the ½, ⅜ and
		// 5/16 of sin², sin⁴ and sin⁶), so the scale is (1 − c/2 + c²/8)^−½: here as 1 + c·S(c), S fitted (within
		// 1e-4, and exact at c = 0)
		const float scale = 1.f + (c * (0.2481257766f + (c * (0.0423749126f + (c * -0.0254738610f)))));
		// keep · cos + cube · cos³ = (keep + ¾ cube) cos + ¼ cube cos 3x, with keep = (1 − c) · scale, cube = c · scale
		const float third = 0.25f * c * scale;
		const float first = scale - third;
		Coeffs coeffs; // all written
		store_warp_row(coeffs.rows.data(), scalar_lane<2>(magnitude));
		(Argon<float>::Load(kCosine1.data()) * first)
		    .MultiplyAdd(Argon<float>::Load(kCosine3.data()), third)
		    .StoreTo(coeffs.rows.data() + 4);
		coeffs.rows[7] = 0.25f;
		return coeffs;
	}

	/// The sign of t on the blend at w (sine_internal::warp_offset()): (z − ¼) times its other factor, in z = w². The
	/// factor by Horner's rule, one running sum: the loops holding a carrier (which also load its phase offsets and mix
	/// it into the output) are short of registers, and Estrin's shorter chain spills there (llvm-mca: 124 to 129 cycles
	/// per 8 samples like this, 135 to 160 by Estrin's)
	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		using namespace sine_internal;
		const V turns = signed_turns(x.phase);
		const V w = warp_offset(load_row_here(coeffs.rows, 0), turns.Absolute());
		const V z = w * w;
		Argon<float> q = load_row_here(coeffs.rows, 1);
		const V factor = V{q.GetLane<0>()}.MultiplyAdd(z, V{q.GetLane<1>()}.MultiplyAdd(z, q.GetLane<2>()));
		return signed_size(turns, (z - V{q.GetLane<3>()}) * factor);
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array: a memset every block
		return none;
	}
};
static_assert(OscillatorCore<SineCore>);

} // namespace deluge::dsp::fixed::analog
