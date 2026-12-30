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
#include <array>
#include <cstdint>

/// @file
/// @brief The sine cores: a sine with its own feedback, as a polynomial in the phase rather than a loop.
///
/// A sine fed back into itself with no delay, y = sin(θ + β·y), is a wave that turns from a sine toward a saw as β goes
/// to 1: it hurries through the zero crossing at the start of the cycle and dawdles over the one halfway. Around that
/// second one it's smooth and odd at any β, so it's a polynomial in v, the phase from there: 0 halfway, ±1 at the
/// cycle's two ends. With z = v²,
///
///   y = v (1 − z) (c0 + c1 z + c2 z² + c3 z⁴ + c4 z⁸)
///
/// whose (1 − z) pins it to 0 at the ends, so it's continuous there, where v jumps from one to the other. The high
/// powers are for the steep crossing at high β. Being odd, it needs no absolute value and no sign put back.
///
/// Each c is a cubic in β (kFeedback), all fitted together to the exact wave (Kepler's equation): its first 8
/// harmonics' levels are within 1.2 dB wherever they're above −40 dB, at any β (tests/spec/va_sine_spec.cpp). Further
/// up it's looser: near full feedback the crossing isn't quite as steep, so the top's a little duller (at β = 1 the
/// 16th harmonic is 4 dB down on the exact wave's, the 24th 8 dB), and at low feedback there are harmonics about −55 dB
/// the exact wave hasn't got. The work's the same whatever the feedback.
namespace deluge::dsp::fixed::analog {

namespace sine_internal {

/// The polynomial's coefficients as cubics in β: row j is what β^j multiplies, {c0, c1, c2, c3, c4} and padding. Row 0
/// is the plain sine, least worst error: within 2.1e-5 (−94 dB). The others are the fit to the exact wave, least worst
/// error in its harmonics' dB, given row 0. Printed by contrib/analysis/tables/feedback_sine.py
alignas(16) inline constexpr std::array<std::array<float, 8>, 4> kFeedback{{
    {3.14134622f, -2.02045321f, 0.489933372f, -0.0491181314f, 0.010349039f, 0.f, 0.f, 0.f},
    {-2.33142281f, 9.50675297f, -1.69325197f, -11.094492f, 9.16082764f, 0.f, 0.f, 0.f},
    {-0.636823475f, 2.54460597f, -17.2353458f, 58.1703568f, -60.3298149f, 0.f, 0.f, 0.f},
    {1.75595963f, -12.9356756f, 30.1061821f, -58.7664757f, 70.5502853f, 0.f, 0.f, 0.f},
}};

/// What brings a sine moved toward its cube by colour c back to the plain sine's loudness (RMS), k in
/// 1 + k0 c + k1 c² + k2 c³: a fit to the exact (1 − c/2 + c²/8)^−½. Within 0.001 dB, and exact at c = 0. Printed by
/// the same script
inline constexpr std::array<float, 3> kColourLevel{0.248125836f, 0.0423747227f, -0.0254736915f};

/// A block's middles (BlockParams::middles()) as the sines take them, each to 0 to 1: lane 2 is β, its shape's size,
/// and lane 1 SineCore's colour, which goes one way (below 0 the plain sine), so clamped rather than its size. As a
/// vector, not by std::min or std::clamp, which wait on the VFP's flags (vmrs)
[[gnu::always_inline]] inline Argon<float> magnitudes(const BlockParams& params) {
	const Argon<float> middles = params.middles();
	const Argon<uint32_t> colour{0u, ~0u, 0u, 0u};
	return colour.BitwiseSelect(middles, middles.Absolute()).Max(Argon<float>{0.f}).Min(Argon<float>{1.f});
}

/// {c0, c1, c2, c3} and {c4, 0, 0, 0} at the feedback in @p magnitude's lane 2 (magnitudes())
[[gnu::always_inline]] inline Vec8<float> coefficients(Argon<float> magnitude) {
	const auto beta = magnitude.GetLane<2>();
	const auto row = [](size_t j) { return Vec8<float>::Load(kFeedback[j].data()); };
	return row(0).MultiplyAdd(row(1).MultiplyAdd(row(2).MultiplyAdd(row(3), beta), beta), beta);
}

/// The fed back sine at @p phase, by the coefficients in @p rows (coefficients(), and whatever else in lanes 1 to 3 of
/// the second row, left in @p second for the caller)
/// @tparam kFewRegisters For a loop with little room left in NEON's registers (SyncedSineCore): a longer chain that
/// keeps fewer values at once
template <class V, bool kFewRegisters = false>
[[gnu::always_inline]] inline V fed_back_sine(const ConstantRows<2>& rows, UintOf<V> phase, Argon<float>& second) {
	// Half a cycle less the phase, as a signed half cycle: 1 to 0 to −1 across the cycle
	const V v = (UintOf<V>{0x80000000u} - phase).template As<int32_t>().template ConvertTo<float, 31>();
	Argon<float> c = load_row_here(rows, 0);
	second = load_row_here(rows, 1);
	// In two halves, side by side, as each step waits on the one before (a multiply-add takes 9 or 10 cycles on the A9)
	const V z = v * v;
	const V z2 = z * z;
	const V z4 = z2 * z2;
	V low{c.GetLane<0>()};
	if constexpr (kFewRegisters) {
		low = low.MultiplyAdd(z, V{c.GetLane<1>()}.MultiplyAdd(z, c.GetLane<2>()));
	}
	else {
		low = low.MultiplyAdd(z, c.GetLane<1>()).MultiplyAdd(z2, c.GetLane<2>());
	}
	const V high = V{c.GetLane<3>()}.MultiplyAdd(z4, second.GetLane<0>());
	// v (1 − z) · (low + z⁴ · high), multiplied out: the same work, and GCC orders the ring warper's loop better
	const V ends = v.MultiplySubtract(v, z);
	return (ends * low).MultiplyAdd(ends * z4, high);
}

} // namespace sine_internal

/// The fed back sine alone, shape its feedback, β = |shape| (0 to 1): the warpers' sine (FM's and ring's base shape).
/// Timbre (the warper's own, its modulator's pulse width) and colour (the warp's depth) aren't read. A warper's ratio
/// isn't among its params at all (WarperSetup::ratio).
struct FeedbackSineCore {
	static constexpr bool kSmooth = true; ///< Smooth at any feedback: nothing to band limit
	/// The furthest it gets from 0 at any feedback, rounded up: the fit goes a little past 1, most near β = 0.8
	static constexpr float kPeak = 1.013f;

	struct Coeffs {
		ConstantRows<2> rows; ///< sine_internal::coefficients()
	};

	static Coeffs coeffs(const BlockParams& params) {
		using namespace sine_internal;
		Coeffs coeffs; // all written
		coefficients(magnitudes(params)).StoreTo(coeffs.rows.data());
		return coeffs;
	}

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		Argon<float> second{0.f};
		return sine_internal::fed_back_sine<V>(coeffs.rows, x.phase, second);
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array: a memset every block
		return none;
	}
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
struct SineCore {
	static constexpr bool kSmooth = true; ///< No edges at any setting: nothing to band limit

	struct Coeffs {
		ConstantRows<2> rows; ///< sine_internal::coefficients(), then what y and y³ are multiplied by in lanes 5 and 6
	};

	/// Once a block, for every carrier of every voice, so without a divide or a square root: the VFP's take about 15
	/// cycles each and hold up what comes after
	static Coeffs coeffs(const BlockParams& params) {
		using namespace sine_internal;
		const Argon<float> magnitude = magnitudes(params);
		const float c = scalar_lane<1>(magnitude);
		// The level, back to the plain sine's RMS: E[((1 − c) sin + c sin³)²] is ½ − c/4 + c²/16 (from the ½, ⅜ and
		// 5/16 of sin², sin⁴ and sin⁶), so the scale is (1 − c/2 + c²/8)^−½, fitted (kColourLevel)
		const float scale = 1.f + (c * (kColourLevel[0] + (c * (kColourLevel[1] + (c * kColourLevel[2])))));
		Coeffs coeffs; // all written
		coefficients(magnitude).StoreTo(coeffs.rows.data());
		coeffs.rows[6] = c * scale;
		coeffs.rows[5] = scale - coeffs.rows[6];
		return coeffs;
	}

	template <class V, bool kFewRegisters = false>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		Argon<float> second{0.f};
		const V y = sine_internal::fed_back_sine<V, kFewRegisters>(coeffs.rows, x.phase, second);
		return y * V{second.GetLane<1>()}.MultiplyAdd(y * y, second.GetLane<2>());
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array: a memset every block
		return none;
	}
};
static_assert(OscillatorCore<SineCore>);

/// SineCore for a synced loop, whose restarts leave it short of registers: the same wave to a rounding, worked out so
/// that fewer values are held at once. Worked out SineCore's way there, GCC spills, and finishes one 4 of the 8 samples
/// before the other rather than side by side. The other loops have the room, and are quicker SineCore's way
struct SyncedSineCore : SineCore {
	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		return SineCore::evaluate<V, true>(coeffs, x);
	}
};
static_assert(OscillatorCore<SyncedSineCore>);

} // namespace deluge::dsp::fixed::analog
