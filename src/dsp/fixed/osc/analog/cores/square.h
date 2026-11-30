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

/// A pulse: +1 from phase 0 to its width, −1 for the rest of the cycle.
///
/// - Timbre is the width: ½ (square) at 0, out to ½ ± kMaxSwing at ±1.
/// - The width is the block's (its middle), not each sample's: the edges are listed per block, and the wave must
///   jump exactly where they say. A width moving at audio rate is a warp's job.
/// - Its DC (2 · width − 1) is taken off, so narrowing it doesn't move the level.
/// - Colour and shape aren't used yet.
struct SquareCore {
	/// How far timbre moves the width from ½, each way, at full scale: short of 0 and 1, where the pulse vanishes
	static constexpr float kMaxSwing = 0.45f;

	struct Coeffs {
		uint32_t width; ///< Where it drops, UQ32
		float dc;       ///< Its mean, taken off
	};

	static Coeffs coeffs(const BlockParams& params) {
		const float timbre = std::clamp((params.timbre.start + params.timbre.end) * 0.5f, -1.f, 1.f);
		const float width = 0.5f + (timbre * kMaxSwing);
		return {.width = static_cast<uint32_t>(width * 0x1p32f), .dc = (2.f * width) - 1.f};
	}

	[[gnu::always_inline]] static Argon<float> evaluate(const Coeffs& coeffs, const Lanes& x) {
		const Argon<float> high{1.f - coeffs.dc};
		const Argon<float> low{-1.f - coeffs.dc};
		return (x.phase < Argon<uint32_t>{coeffs.width}).Select(high, low);
	}

	static EdgeList edges(const Coeffs& coeffs) {
		EdgeList edges;
		edges.add({.phase = 0, .kind = Edge::Kind::JUMP});
		edges.add({.phase = coeffs.width, .kind = Edge::Kind::JUMP});
		return edges;
	}
};
static_assert(OscillatorCore<SquareCore>);

} // namespace deluge::dsp::fixed::analog
