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
#include <cstdint>

namespace deluge::dsp::fixed::analog {

/// The plain pulse, its width from timbre and its DC taken off: SquareCore with colour and shape 0, which the driver
/// renders instead
struct PulseCore {
	/// How far timbre moves the width from ½, each way, at full scale: short of 0 and 1, where the pulse vanishes
	static constexpr float kMaxSwing = 0.45f;

	struct Coeffs {
		uint32_t width; ///< Where it drops, UQ32
		float dc;       ///< Its mean, taken off
	};

	/// The block's width (at its middle), as a share of the cycle
	static float width_of(const BlockParams& params) {
		return 0.5f + (std::clamp((params.timbre.start + params.timbre.end) * 0.5f, -1.f, 1.f) * kMaxSwing);
	}

	static Coeffs coeffs(const BlockParams& params) {
		const float width = width_of(params);
		return {.width = static_cast<uint32_t>(width * 0x1p32f), .dc = (2.f * width) - 1.f};
	}

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		return (x.phase < UintOf<V>{coeffs.width}).Select(V{1.f - coeffs.dc}, V{-1.f - coeffs.dc});
	}

	static EdgeList edges(const Coeffs& coeffs) {
		EdgeList edges; // not `{}`, which zeroes its array
		edges.add({.phase = 0, .kind = Edge::Kind::JUMP});
		edges.add({.phase = coeffs.width, .kind = Edge::Kind::JUMP});
		return edges;
	}
};
static_assert(OscillatorCore<PulseCore>);

/// A pulse: +1 from phase 0 to its width, −1 for the rest of the cycle; colour softens it toward a triangle, shape
/// blends in a saw.
///
/// - Timbre is the width: ½ (square) at 0, out to ½ ± kMaxSwing at ±1.
/// - Colour (by its size) moves it toward a triangle that peaks where the pulse drops: rising while the pulse is high,
///   falling while it's low. Same width, same fundamental, the highs thinning out (1/n² rather than 1/n).
/// - Shape (0 to 1: an oscillator's shape menu) moves it toward a falling saw, which adds the even harmonics a square
///   lacks. Falling, so it jumps up at 0 with the pulse and adds to it (a rising saw would half cancel it), and adds no
///   edge of its own.
/// - The width, colour and shape are the block's (its middle), not each sample's: the edges are listed per block, and
///   the wave must jump or turn exactly where they say. A width moving at audio rate is a warp's job.
/// - Its DC (2 · width − 1) is taken off, so narrowing it doesn't move the level; colour and shape are scaled back to
///   the pulse's loudness (RMS).
///
/// With colour and shape 0 it's PulseCore, which the driver renders instead (Plain).
struct SquareCore {
	using Plain = PulseCore;
	static constexpr float kMaxSwing = PulseCore::kMaxSwing;

	struct Coeffs {
		bool softened;   ///< Colour not 0
		bool sawed;      ///< Shape not 0
		uint32_t width;  ///< Where it drops, UQ32
		float dc;        ///< Its mean, taken off
		float toward;    ///< How far toward the triangle, 0 to 1
		float saw;       ///< How far toward the saw, 0 to 1
		float rise;      ///< The triangle's rise per cycle: 2 / width
		float fall;      ///< Its fall per cycle: 2 / (1 − width)
		float fall_from; ///< Where its fall would start at phase 0: 1 + width · fall
		float scale;     ///< What brings it back to the pulse's RMS
	};

	/// Whether this block's is the plain pulse (PulseCore): colour and shape 0 all block. (As bits, as
	/// Ramp::is_zero(): a block that only comes to 0 in coeffs() is left to it, which renders it the same)
	static bool plain(const BlockParams& params) { return params.colour.is_zero() && params.shape.is_zero(); }

	static Coeffs coeffs(const BlockParams& params) {
		const float colour = colour_of(params);
		const float shape = shape_of(params);
		const float width = PulseCore::width_of(params);
		const float dc = (2.f * width) - 1.f;
		Coeffs coeffs{.softened = colour != 0.f,
		              .sawed = shape != 0.f,
		              .width = static_cast<uint32_t>(width * 0x1p32f),
		              .dc = dc,
		              .toward = colour,
		              .saw = shape,
		              .rise = 2.f / width,
		              .fall = 2.f / (1.f - width),
		              .fall_from = 1.f + (width * (2.f / (1.f - width))),
		              .scale = 1.f};
		if (coeffs.softened || coeffs.sawed) {
			// Powers (mean squares): the pulse's 1 − dc², the triangle's and saw's ⅓. The pulse and triangle don't
			// correlate (the triangle averages 0 over each of the pulse's levels); the falling saw correlates with the
			// pulse 2w(1 − w) and with the triangle −dc / 3
			const float pulse = 1.f - (dc * dc);
			const float softened = ((1.f - colour) * (1.f - colour) * pulse) + (colour * colour / 3.f);
			const float with_saw = ((1.f - colour) * 2.f * width * (1.f - width)) - (colour * dc / 3.f);
			const float power = ((1.f - shape) * (1.f - shape) * softened) + (shape * shape / 3.f)
			                    + (2.f * shape * (1.f - shape) * with_saw);
			coeffs.scale = std::sqrt(pulse / power);
		}
		return coeffs;
	}

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		const UintOf<V> width{coeffs.width};
		const V pulse = (x.phase < width).Select(V{1.f - coeffs.dc}, V{-1.f - coeffs.dc});
		const V position = unit_phase(x.phase);
		V wave = pulse;
		if (coeffs.softened) {
			const V rise = V{-1.f}.MultiplyAdd(position, V{coeffs.rise});
			const V fall = V{coeffs.fall_from}.MultiplyAdd(position, V{-coeffs.fall});
			const V triangle = (x.phase < width).Select(rise, fall);
			wave = wave.MultiplyAdd(triangle - wave, V{coeffs.toward});
		}
		if (coeffs.sawed) {
			const V saw = V{1.f}.MultiplyAdd(position, V{-2.f}); // falling: 1 − 2φ
			wave = wave.MultiplyAdd(saw - wave, V{coeffs.saw});
		}
		return wave * V{coeffs.scale};
	}

	static EdgeList edges(const Coeffs& coeffs) {
		EdgeList edges;
		edges.add({.phase = 0, .kind = Edge::Kind::JUMP}); // (sized by evaluating: 0 when there's nothing to jump)
		edges.add({.phase = coeffs.width, .kind = Edge::Kind::JUMP});
		if (coeffs.softened) { // the triangle's foot and peak
			edges.add({.phase = 0, .kind = Edge::Kind::CORNER});
			edges.add({.phase = coeffs.width, .kind = Edge::Kind::CORNER});
		}
		return edges;
	}

private:
	/// The block's colour and shape (at its middle), as coeffs() takes them
	static float colour_of(const BlockParams& params) {
		return std::min(std::abs((params.colour.start + params.colour.end) * 0.5f), 1.f);
	}
	static float shape_of(const BlockParams& params) {
		return std::clamp((params.shape.start + params.shape.end) * 0.5f, 0.f, 1.f);
	}
};
static_assert(OscillatorCore<SquareCore>);

} // namespace deluge::dsp::fixed::analog
