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

/// A pulse: +1 from phase 0 to its width, −1 for the rest of the cycle, with a smooth bump added to it or taken from
/// it.
///
/// - Timbre is the width: ½ (square) at 0, out to ½ ± kMaxSwing at ±1.
/// - Colour (−1 to 1) is the body: a smooth, nearly sinusoidal bump b(s) = s · (1 − s²)², centred on the middle of the
///   pulse's high part, added at colour > 0 (more fundamental: warmer, rounder) and taken away at colour < 0 (less: a
///   hollow, nasal pulse). At ±1 it's kMaxBody of the bump: at width ½, −1 takes the fundamental out entirely, and +1
///   would nearly double it, but the loudness scaling below then brings the whole wave back down, so the fundamental
///   ends up about 8% higher and the upper harmonics lower. The bump's slope and curvature are the same either side of
///   where its own cycle wraps, so it adds no edges: the pulse's two jumps are all there is to band limit, at any
///   setting.
/// - Shape isn't used.
/// - The width and body are the block's (its middle), not each sample's: the edges are listed per block, and the wave
///   must jump exactly where they say. A width moving at audio rate is a warp's job.
/// - Its DC (2 · width − 1) is taken off, so narrowing it doesn't push the wave off centre. Its loudness still falls
///   as it narrows, as any pulse's does: its power is 4 · width · (1 − width) of the square's, about 1 dB down at half
///   swing and 7.2 dB at full. What's held is the body's effect: with it the wave is scaled back to the plain pulse's
///   loudness (RMS) at its width, boosting by at most kMaxBoost (a deep notch would otherwise clip), which leaves a
///   square at full negative colour 2.5 dB down.
///
/// evaluate() does the same work whatever the controls, with no branches (as SawCore): about 10 vector ops for 4
/// samples, the bump added at level 0 when colour is.
struct SquareCore {
	/// How far timbre moves the width from ½, each way, at full scale: short of 0 and 1, where the pulse vanishes
	static constexpr float kMaxSwing = 0.45f;
	/// The bump's level at full colour: what takes a square's fundamental (4/π) out, the bump's own being 0.2682
	static constexpr float kMaxBody = 4.75f;
	/// Where in its own cycle the bump's fundamental peaks: s = ½ (b is odd, so its fundamental is a pure sin(πs)),
	/// three quarters through. Lined up with the middle of the pulse's high part, where the pulse's own fundamental
	/// peaks, so −1 cancels it. (The bump itself peaks a little earlier, at s = 1/√5)
	static constexpr float kPeak = 0.75f;
	/// The bump's power (mean square) over its cycle: ∫ s² (1 − s²)⁴ ds over [0, 1]
	static constexpr float kBumpPower = 0.03694084f;
	/// The most the RMS scaling boosts
	static constexpr float kMaxBoost = 1.5f;

	struct Coeffs {
		uint32_t width; ///< Where it drops, UQ32
		/// Where the bump is read from: its own phase, moved so it peaks mid-high, and half a cycle more, so it's read
		/// as signed turns t = s / 2
		uint32_t bump_offset;
		/// What evaluate() reads, as a row (ConstantRows): the pulse's levels {1 − dc, −1 − dc}, then the bump's level
		/// in t, 2 · body (b = 2t · (1 − 4t²)²), all scaled; then −4
		ConstantRows<1> rows;
	};

	/// Once a block, for every square of every voice: so without a divide, a square root (reciprocal_root()) or a
	/// floor, which is a library call
	static Coeffs coeffs(const BlockParams& params) {
		// The block's timbre and colour at its middle, to ±1, as a vector, not by float compares, which wait on the
		// VFP's flags (vmrs). Only the two it uses (BlockParams::middles() less shape): with all three, GCC's registers
		// in the synced square's loop come out an instruction worse
		const Argon<float> ramps = Argon<float>::Load(&params.timbre.start); // timbre's start and end, colour's
		const ArgonHalf<float> middles =
		    (ramps.GetLow().PairwiseAdd(ramps.GetHigh()) * 0.5f).Max(ArgonHalf<float>{-1.f}).Min(ArgonHalf<float>{1.f});
		const float width = 0.5f + (scalar_lane<0>(middles) * kMaxSwing);
		const float dc = (2.f * width) - 1.f;
		const float body = scalar_lane<1>(middles) * kMaxBody;
		// The bump's own phase, s = 2 · wrap(φ + kPeak − width / 2) − 1: its fundamental peaks where the pulse's high
		// part is halfway. At φ = 0 it's `start` of the way through its cycle: between 0.275 and 0.725
		const float start = kPeak - (0.5f * width);
		// Power: the pulse's 4w(1 − w) = 1 − dc², the bump's body² · kBumpPower, and twice their product's mean,
		// body · ∫ P · b. The bump averages 0 over a cycle, so that's 2 · body · ∫ b over the high part, which is the
		// bump's integral B(s) = −(1 − s²)³ / 6 from φ = 0 to the width (ds = 2 dφ; B(±1) is 0, so the wrap is
		// seamless)
		auto integral = [](float s) {
			const float u = 1.f - (s * s);
			return (u * u * u) * (-1.f / 6.f);
		};
		// At φ = 0 the bump hasn't wrapped: s = 2 · start − 1. At the width it's start + width of the way through,
		// between 0.775 and 1.225, wrapped past 1 or not: either way |s| = 1 − 2 · |start + width − 1|, and B is even
		const float cross = integral(1.f - (2.f * std::abs(start + width - 1.f))) - integral((2.f * start) - 1.f);
		const float pulse = 1.f - (dc * dc);
		const float power = pulse + (2.f * body * cross) + (body * body * kBumpPower);
		// √(pulse / power), as pulse / √(pulse · power)
		const float scale =
		    scalar_lane<0>(Argon<float>{pulse * reciprocal_root(pulse * power)}.Min(Argon<float>{kMaxBoost}));
		return {.width = static_cast<uint32_t>(width * 0x1p32f),
		        // start + ½, wrapped: in integers, where the wrap is free
		        .bump_offset = static_cast<uint32_t>(start * 0x1p32f) + 0x80000000u,
		        .rows = {(1.f - dc) * scale, (-1.f - dc) * scale, 2.f * body * scale, -4.f}};
	}

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		// The constants loaded and broadcast where they're used (rows, splat_here()), so the loop holds none
		const auto high = x.phase < widen<UintOf<V>>(splat_here(coeffs.width));
		Argon<float> k = load_row_here(coeffs.rows, 0);
		const V pulse = high.Select(V{k.GetLane<0>()}, V{k.GetLane<1>()});
		// The bump, b(s) = s (1 − s²)², in t = s / 2: 2t (1 − 4t²)², its 2 and level in the row
		const V t = signed_turns(x.phase + widen<UintOf<V>>(splat_here(coeffs.bump_offset)));
		const V u = V{1.f}.MultiplyAdd(t * t, k.GetLane<3>());
		return pulse.MultiplyAdd(t * (u * u), k.GetLane<2>());
	}

	/// The pulse's step between its levels, up at 0 and down at the width. (The bump has none: smooth through its own
	/// wrap)
	static EdgeList edges(const Coeffs& coeffs) {
		EdgeList edges; // not `{}`, which zeroes its array
		const float up = coeffs.rows[0] - coeffs.rows[1];
		edges.add({.phase = 0, .jump = up});
		edges.add({.phase = coeffs.width, .jump = -up});
		return edges;
	}
};
static_assert(OscillatorCore<SquareCore>);

} // namespace deluge::dsp::fixed::analog
