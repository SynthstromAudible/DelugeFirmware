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
#include <cmath>
#include <cstdint>

namespace deluge::dsp::fixed::analog {

/// A saw with a second, smaller jump that timbre sweeps through the cycle, and shape bending its ramp into an S.
///
/// Timbre: the wave is the saw plus a copy of itself shifted by part of a cycle, at up to half its size: the copy's
/// drop is the second jump, `second` of the way through the cycle. A comb of notches moves through the harmonics as it
/// sweeps, much as pulse width modulation moves a square's.
/// - 0 is the plain saw.
/// - Timbre > 0: a second drop, swept in from the cycle's end as timbre rises, to 1/10 of the way through the cycle
///   at +1. Its size grows with it to half the main drop's over the first quarter of timbre, then stays there.
/// - Timbre < 0: the same, but a second rise (the copy taken away instead of added), which puts the notches between
///   where the drop's are: a different sound, not a mirror of the positive side.
/// - Shifted copies have no DC, so neither does the sum. It's scaled to the plain saw's loudness (RMS), so a sweep
///   doesn't move the level: the copy, partly cancelling the saw, would otherwise take up to 5 dB off. The peaks go up
///   to about ±1.6.
///
/// Like the square's width, the second jump's place and size are the block's (at its middle), not each sample's: the
/// edges are listed per block, and the wave must jump exactly where they say.
///
/// Shape (0 to 1: an oscillator's shape menu) bends the ramp into an S: each ramp value s (−1 to 1) becomes
/// s · (1 + a − a · s²), a = shape, so the middle of each rise steepens and its ends flatten, toward a rounder wave
/// with less of the top end. The bend is smooth and odd, so it adds no edges: the jumps stay where they are, at their
/// bent sizes. Scaled back to the saw's RMS.
///
/// Colour isn't used.
///
/// evaluate() does the same work whatever the controls, with no branches: a control at 0 is computed with values that
/// change nothing (the copy at level 0, the bend 1 · s). The compiler won't take a per-block test out of the render
/// loop, and a branch there splits the loop so its two vectors' work can't be interleaved: this keeps the cost the same
/// at any setting. Each ramp is 5 vector ops for 4 samples: the phase moved half a cycle and read as signed turns,
/// t = φ − ½ (s = 2t), then the bend as t · (2b + 8c · t²).
struct SawCore {
	/// The second jump's size at full scale, as a share of the main drop's
	static constexpr float kSecondSize = 0.5f;
	/// How far into the cycle (from its end) full timbre sweeps the second jump
	static constexpr float kSweep = 0.9f;

	struct Coeffs {
		bool copied;    ///< Timbre not 0: a second jump
		float copy;     ///< The shifted copy's level: + for a second drop, − for a second rise
		float scale;    ///< What brings the sum back to the plain saw's RMS
		uint32_t shift; ///< How far ahead the copy is read, UQ32: its drop lands at 2^32 − shift
		float linear;   ///< The bend's s term, its RMS scale folded in: (1 + a) · scale
		float cubic;    ///< And its s³ term: −a · scale
		/// What evaluate() reads, as a row (ConstantRows): the bend in t = s / 2, scaled, {2 · linear, 8 · cubic} ·
		/// scale, then the copy's level
		ConstantRows<1> rows;
	};

	static Coeffs coeffs(const BlockParams& params) {
		// The block's timbre to ±1 and shape to 0 to 1, as a vector (BlockParams::middles()), not by float compares,
		// which wait on the VFP's flags (vmrs). Each is tested for 0 as its ramp's bits (is_zero()), for the same
		// reason: one that's 0 at its middle but not all block takes the general way, which gives the same there
		const Argon<float> middles = params.middles().Max(Argon<float>{-1.f, -1.f, 0.f, 0.f}).Min(Argon<float>{1.f});
		const float timbre = scalar_lane<0>(middles);
		const float amount = std::abs(timbre);
		const float bend = scalar_lane<2>(middles);
		// Worked out as values, the Coeffs made in one go at the end: one made first and filled in has its row zeroed
		// (a memset) only to be written over
		float linear = 1.f;
		float cubic = 0.f;
		if (!params.shape.is_zero()) {
			// The bent ramp's power over the straight one's (⅓): 3 · E[(b s + c s³)²] = b² + (6/5) bc + (3/7) c²
			const float b = 1.f + bend;
			const float c = -bend;
			const float scale = reciprocal_root((b * b) + (1.2f * b * c) + ((3.f / 7.f) * c * c));
			linear = b * scale;
			cubic = c * scale;
		}
		const bool copied = !params.timbre.is_zero();
		float copy = 0.f;
		float scale = 1.f;
		uint32_t shift = 0;
		if (copied) {
			// Its size, given timbre's sign: + for a second drop, − for a second rise
			const Argon<float> size = (middles.Absolute() * 4.f).Min(Argon<float>{1.f}) * kSecondSize;
			copy = scalar_lane<0>(Argon<uint32_t>{0x80000000u}.BitwiseSelect(middles, size));
			const float second = 1.f - (kSweep * amount); // how far through the cycle the second jump is
			// A saw shifted by w of a cycle correlates with itself 1 − 6w(1 − w), so the sum's power is (1 + c² + 2cρ)
			// times the saw's (near enough for a bent one too)
			const float lag = 1.f - second;
			const float correlation = 1.f - (6.f * lag * (1.f - lag));
			const float power = 1.f + (copy * copy) + (2.f * copy * correlation);
			scale = reciprocal_root(power);
			shift = static_cast<uint32_t>((1.f - second) * 0x1p32f);
		}
		return {.copied = copied,
		        .copy = copy,
		        .scale = scale,
		        .shift = shift,
		        .linear = linear,
		        .cubic = cubic,
		        .rows = {2.f * linear * scale, 8.f * cubic * scale, copy, 0.f}};
	}

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		// Each bent ramp is t · (2b + 8c · t²), t = φ − ½ as signed turns (the phase moved half a cycle, so it wraps
		// where the saw drops); the copy's is read `shift` ahead (the phase wraps by itself). Step by step side by
		// side, so neither waits on its own chain. The constants loaded and broadcast where they're used (rows,
		// splat_here()), so the loop holds none
		Argon<float> k = load_row_here(coeffs.rows, 0);
		const V t = signed_turns(x.phase + widen<UintOf<V>>(splat_here(uint32_t{0x80000000u})));
		const V u = signed_turns(x.phase + widen<UintOf<V>>(splat_here(uint32_t{coeffs.shift + 0x80000000u})));
		const V t_squared = t * t;
		const V u_squared = u * u;
		const V linear{k.GetLane<0>()};
		const V saw = t * linear.MultiplyAdd(t_squared, k.GetLane<1>());
		const V copy = u * linear.MultiplyAdd(u_squared, k.GetLane<1>());
		return saw.MultiplyAdd(copy, k.GetLane<2>()); // the copy at its level (0 with timbre at 0)
	}

	/// A ramp drops from s = 1 to −1, so its bent value from b + c to −(b + c), scaled; the copy's drop at its level.
	/// (No change of slope: the bend's slope, b + 3c s², is the same at ±1)
	static EdgeList edges(const Coeffs& coeffs) {
		EdgeList edges; // not `{}`, which zeroes its array
		const float drop = -2.f * coeffs.scale * (coeffs.linear + coeffs.cubic);
		if (coeffs.copied && coeffs.shift != 0) {
			edges.add({.phase = 0, .jump = drop});
			edges.add({.phase = 0u - coeffs.shift, .jump = drop * coeffs.copy}); // where the copy drops
		}
		else {
			edges.add({.phase = 0, .jump = drop * (1.f + coeffs.copy)}); // (the copy's drop, if any, on the main one)
		}
		return edges;
	}
};
static_assert(OscillatorCore<SawCore>);

} // namespace deluge::dsp::fixed::analog
