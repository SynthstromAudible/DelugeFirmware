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

/// A saw with a second, smaller jump that timbre sweeps through the cycle: a comb of notches moving through its
/// harmonics, much as pulse width modulation moves a square's.
///
/// The wave is the saw plus a copy of itself shifted by part of a cycle, at up to half its size: the copy's drop is the
/// second jump, `second` of the way through the cycle.
/// - 0 is the plain saw.
/// - Timbre > 0: a second drop, swept in from the cycle's end as timbre rises, to 1/10 of the way through the cycle
///   at +1. Its size grows with it to half the main drop's over the first quarter of timbre, then stays there.
/// - Timbre < 0: the same, but a second rise (the copy taken away instead of added), which puts the notches between
///   where the drop's are: a different sound, not a mirror of the positive side.
/// - Shifted copies of a saw have no DC, so neither does the sum. It's scaled to the plain saw's loudness (RMS), so a
///   sweep doesn't move the level: the copy, partly cancelling the saw, would otherwise take up to 5 dB off. The peaks
///   go up to about ±1.6.
///
/// Like the square's width, the second jump's place and size are the block's (at its middle), not each sample's: the
/// edges are listed per block, and the wave must jump exactly where they say. Colour and shape aren't used yet.
struct SawCore {
	/// The second jump's size at full scale, as a share of the main drop's
	static constexpr float kSecondSize = 0.5f;
	/// How far into the cycle (from its end) full timbre sweeps the second jump
	static constexpr float kSweep = 0.9f;

	struct Coeffs {
		bool plain;     ///< No second jump this block: the plain saw, with none of its work
		float copy;     ///< The shifted copy's level: + for a second drop, − for a second rise
		float scale;    ///< What brings the sum back to the plain saw's RMS
		uint32_t shift; ///< How far ahead the copy is read, UQ32: its drop lands at 2^32 − shift
	};

	static Coeffs coeffs(const BlockParams& params) {
		const float timbre = std::clamp((params.timbre.start + params.timbre.end) * 0.5f, -1.f, 1.f);
		const float amount = std::abs(timbre);
		if (amount == 0.f) {
			return {.plain = true, .copy = 0.f, .scale = 1.f, .shift = 0};
		}
		const float size = kSecondSize * std::min(1.f, 4.f * amount);
		const float copy = timbre > 0.f ? size : -size;
		const float second = 1.f - (kSweep * amount); // how far through the cycle the second jump is
		// A saw shifted by w of a cycle correlates with itself 1 − 6w(1 − w), so the sum's power is (1 + c² + 2cρ)
		// times the saw's
		const float lag = 1.f - second;
		const float correlation = 1.f - (6.f * lag * (1.f - lag));
		const float power = 1.f + (copy * copy) + (2.f * copy * correlation);
		return {.plain = false,
		        .copy = copy,
		        .scale = 1.f / std::sqrt(power),
		        .shift = static_cast<uint32_t>((1.f - second) * 0x1p32f)};
	}

	[[gnu::always_inline]] static Argon<float> evaluate(const Coeffs& coeffs, const Lanes& x) {
		const Argon<float> minus_one{-1.f};
		const Argon<float> two{2.f};
		const Argon<float> saw = minus_one.MultiplyAdd(unit_phase(x.phase), two); // 2φ − 1
		if (coeffs.plain) { // the same every sample of a block, so the compiler takes it out of the loop
			return saw;
		}
		// The copy, read `shift` ahead (the phase wraps by itself)
		const Argon<float> copy = minus_one.MultiplyAdd(unit_phase(x.phase + Argon<uint32_t>{coeffs.shift}), two);
		return saw.MultiplyAdd(copy, Argon<float>{coeffs.copy}) * coeffs.scale;
	}

	static EdgeList edges(const Coeffs& coeffs) {
		EdgeList edges;
		edges.add({.phase = 0, .kind = Edge::Kind::JUMP});
		if (!coeffs.plain && coeffs.shift != 0) { // (at 0 the copy's drop is the main one's: sized as one, listed once)
			edges.add({.phase = 0u - coeffs.shift, .kind = Edge::Kind::JUMP}); // where the copy drops
		}
		return edges;
	}
};
static_assert(OscillatorCore<SawCore>);

} // namespace deluge::dsp::fixed::analog
