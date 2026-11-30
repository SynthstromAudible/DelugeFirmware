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

namespace deluge::dsp::fixed::analog {

/// A saw: −1 to +1 over the cycle, dropping back at phase 0.
///
/// Timbre bends the ramp, as x + timbre · (x³ − x): 0 is straight, up to +1 bows it into an S (slow at the ends,
/// steep through the middle), down to −0.5 the other way. The ends stay at ±1 whatever the bend, so the drop's size
/// doesn't change and the ramp never turns back on itself. Colour and shape aren't used yet.
struct SawCore {
	struct Coeffs {};

	static Coeffs coeffs(const BlockParams& /*params*/) { return {}; }

	[[gnu::always_inline]] static Argon<float> evaluate(const Coeffs& /*coeffs*/, const Lanes& x) {
		const Argon<float> ramp = Argon<float>{-1.f}.MultiplyAdd(unit_phase(x.phase), Argon<float>{2.f}); // 2φ − 1
		const Argon<float> bend = x.timbre.Max(Argon<float>{-0.5f}).Min(Argon<float>{1.f});
		const Argon<float> cubic = (ramp * ramp * ramp) - ramp;
		return ramp.MultiplyAdd(bend, cubic);
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList edges;
		edges.add({.phase = 0, .kind = Edge::Kind::JUMP});
		return edges;
	}
};
static_assert(OscillatorCore<SawCore>);

} // namespace deluge::dsp::fixed::analog
