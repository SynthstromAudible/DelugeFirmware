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

/// The plain saw, 2 · phase − 1: SawCore with timbre and colour 0, which the driver renders instead
struct PlainSawCore {
	struct Coeffs {};

	static Coeffs coeffs(const BlockParams& /*params*/) { return {}; }

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& /*coeffs*/, const Lanes<V>& x) {
		return V{-1.f}.MultiplyAdd(unit_phase(x.phase), V{2.f});
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList edges; // not `{}`, which zeroes its array
		edges.add({.phase = 0, .kind = Edge::Kind::JUMP});
		return edges;
	}
};
static_assert(OscillatorCore<PlainSawCore>);

/// A saw with a second, smaller jump that timbre sweeps through the cycle, and colour skewing it toward a triangle.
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
/// Colour (either way, by its size) skews the ramp toward a triangle: the rise takes `peak` of the cycle and the drop
/// the rest, peak going from the cycle's end (the saw) to its middle at full colour. The drop becomes a fall, so the
/// high harmonics thin out (1/n² rather than 1/n) and the low ones stand out: the opposite of timbre. Any such ramp
/// from −1 to 1 has the saw's RMS, so the level holds. Its corners replace the jump as edges. (Its shortest fall is
/// 1/64 of a cycle: any shorter and a corner's slopes couldn't be measured either side of it.)
///
/// Like the square's width, the second jump's place and size and the skew are the block's (at its middle), not each
/// sample's: the edges are listed per block, and the wave must turn exactly where they say.
///
/// Shape (0 to 1: an oscillator's shape menu) bends the ramp into an S: each ramp value s (−1 to 1) becomes
/// s · (1 + a − a · s²), a = shape, so the middle of each rise steepens and its ends flatten, toward a rounder wave
/// with less of the top end. The bend is smooth and odd, so it adds no edges: the jump and corners stay where they
/// are, at their bent sizes. Scaled back to the saw's RMS (any of these ramps takes every value from −1 to 1 evenly,
/// so that's the same scale whatever the skew). 3 vector ops for 4 samples.
///
/// With timbre, colour and shape 0 it's PlainSawCore, which the driver renders instead.
struct SawCore {
	using Plain = PlainSawCore;

	/// The second jump's size at full scale, as a share of the main drop's
	static constexpr float kSecondSize = 0.5f;
	/// How far into the cycle (from its end) full timbre sweeps the second jump
	static constexpr float kSweep = 0.9f;
	/// The latest the peak comes with any colour: the fall at least 1/64 of the cycle
	static constexpr float kLatestPeak = 1.f - (1.f / 64.f);

	struct Coeffs {
		bool skewed;     ///< Colour not 0
		bool copied;     ///< Timbre not 0: a second jump
		bool bent;       ///< Shape not 0
		float copy;      ///< The shifted copy's level: + for a second drop, − for a second rise
		float scale;     ///< What brings the sum back to the plain saw's RMS
		uint32_t shift;  ///< How far ahead the copy is read, UQ32: its drop lands at 2^32 − shift
		uint32_t peak;   ///< Where the skewed ramp turns, UQ32
		float rise;      ///< Its rise per cycle: 2 / peak
		float fall;      ///< Its fall per cycle: 2 / (1 − peak)
		float fall_from; ///< Where the fall would start at phase 0: 1 + peak · fall
		float linear;    ///< The bend's s term, its RMS scale folded in: (1 + a) · scale
		float cubic;     ///< And its s³ term: −a · scale
	};

	/// Whether this block's is the plain saw (PlainSawCore): timbre, colour and shape 0 all block. (As bits, as
	/// Ramp::is_zero(): a block that only averages 0 is left to coeffs(), which renders it the same)
	static bool plain(const BlockParams& params) {
		return params.timbre.is_zero() && params.colour.is_zero() && params.shape.is_zero();
	}

	static Coeffs coeffs(const BlockParams& params) {
		const float timbre = timbre_of(params);
		const float colour = colour_of(params);
		const float amount = std::abs(timbre);
		const float bend = shape_of(params);
		Coeffs coeffs{.skewed = colour != 0.f,
		              .copied = amount != 0.f,
		              .bent = bend != 0.f,
		              .copy = 0.f,
		              .scale = 1.f,
		              .shift = 0,
		              .peak = 0,
		              .rise = 2.f,
		              .fall = 0.f,
		              .fall_from = 0.f,
		              .linear = 1.f,
		              .cubic = 0.f};
		if (coeffs.bent) {
			// The bent ramp's power over the straight one's (⅓): 3 · E[(b s + c s³)²] = 3 (b²/3 + 2bc/5 + c²/7)
			const float b = 1.f + bend;
			const float c = -bend;
			const float scale = 1.f / std::sqrt(3.f * ((b * b / 3.f) + (2.f * b * c / 5.f) + (c * c / 7.f)));
			coeffs.linear = b * scale;
			coeffs.cubic = c * scale;
		}
		if (coeffs.skewed) {
			const float peak = std::min(1.f - (0.5f * colour), kLatestPeak);
			coeffs.peak = static_cast<uint32_t>(peak * 0x1p32f);
			coeffs.rise = 2.f / peak;
			coeffs.fall = 2.f / (1.f - peak);
			coeffs.fall_from = 1.f + (peak * coeffs.fall);
		}
		if (coeffs.copied) {
			const float size = kSecondSize * std::min(1.f, 4.f * amount);
			coeffs.copy = timbre > 0.f ? size : -size;
			const float second = 1.f - (kSweep * amount); // how far through the cycle the second jump is
			// A saw shifted by w of a cycle correlates with itself 1 − 6w(1 − w), so the sum's power is (1 + c² + 2cρ)
			// times the saw's (near enough for a skewed one too)
			const float lag = 1.f - second;
			const float correlation = 1.f - (6.f * lag * (1.f - lag));
			const float power = 1.f + (coeffs.copy * coeffs.copy) + (2.f * coeffs.copy * correlation);
			coeffs.scale = 1.f / std::sqrt(power);
			coeffs.shift = static_cast<uint32_t>((1.f - second) * 0x1p32f);
		}
		return coeffs;
	}

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		const V minus_one{-1.f};
		// The ramp read at @p phase: the saw, 2φ − 1, or skewed, rising to the peak and falling from it; then bent
		auto ramp = [&](UintOf<V> phase) __attribute__((always_inline)) {
			const V position = unit_phase(phase);
			V s = minus_one.MultiplyAdd(position, V{2.f});
			if (coeffs.skewed) {
				const V rise = minus_one.MultiplyAdd(position, V{coeffs.rise});
				const V fall = V{coeffs.fall_from}.MultiplyAdd(position, V{-coeffs.fall});
				s = (phase < UintOf<V>{coeffs.peak}).Select(rise, fall);
			}
			if (coeffs.bent) {
				s = s * V{coeffs.linear}.MultiplyAdd(s * s, V{coeffs.cubic});
			}
			return s;
		};
		const V saw = ramp(x.phase);
		if (!coeffs.copied) {
			return saw;
		}
		// The copy, read `shift` ahead (the phase wraps by itself)
		const V copy = ramp(x.phase + UintOf<V>{coeffs.shift});
		return saw.MultiplyAdd(copy, V{coeffs.copy}) * coeffs.scale;
	}

	static EdgeList edges(const Coeffs& coeffs) {
		EdgeList edges;
		// (At 0 the copy's turns are the main one's: sized as one, listed once)
		const bool second = coeffs.copied && coeffs.shift != 0;
		if (coeffs.skewed) { // corners: the foot of the rise, and the peak
			edges.add({.phase = 0, .kind = Edge::Kind::CORNER});
			edges.add({.phase = coeffs.peak, .kind = Edge::Kind::CORNER});
			if (second) {
				edges.add({.phase = 0u - coeffs.shift, .kind = Edge::Kind::CORNER});
				edges.add({.phase = coeffs.peak - coeffs.shift, .kind = Edge::Kind::CORNER});
			}
			return edges;
		}
		edges.add({.phase = 0, .kind = Edge::Kind::JUMP});
		if (second) {
			edges.add({.phase = 0u - coeffs.shift, .kind = Edge::Kind::JUMP}); // where the copy drops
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
	static float shape_of(const BlockParams& params) {
		return std::clamp((params.shape.start + params.shape.end) * 0.5f, 0.f, 1.f);
	}
};
static_assert(OscillatorCore<SawCore>);

} // namespace deluge::dsp::fixed::analog
