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
#include "synth/matrix_float/evaluator.h"

#include <algorithm>
#include <cassert>
#include <utility>

namespace deluge::synth::matrix_float {

void evaluate(const Program& program, ModScope scope, const Sources& sources, std::span<const f32, kDepthSlots> depths,
              std::span<const f32> bases, std::span<f32> values) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	assert(bases.size() >= program.num_dests && values.size() >= program.num_dests);
	const Program::Pass& pass = program.pass[std::to_underlying(scope)];
	std::array<f32, kDepthSlots> depth{};
	std::ranges::copy(depths, depth.begin());
	const auto shaped = [&](std::size_t c) {
		return shape(sources[pass.source[c]], pass.bipolar[c], pass.polarity[c], pass.invert[c], pass.exponent[c]);
	};
	for (std::size_t c = 0; c < pass.num_depth; ++c) {
		const uint8_t t = pass.target[c];
		depth[t] = std::clamp(depth[t] + (depths[pass.slot[c]] * shaped(c)), -1.f, 1.f);
	}
	std::array<f32, kMaxDestinations> m{};
	for (std::size_t d = 0; d < program.num_dests; ++d) {
		if (program.dests[d].scope != scope) {
			continue;
		}
		values[d] = bases[d];
		if (program.cabled[d]) {
			m[d] = program.dests[d].space.to_mod(bases[d]);
		}
	}
	for (std::size_t c = pass.num_depth; c < pass.num_depth + pass.num_param; ++c) {
		const uint8_t d = pass.target[c];
		m[d] = m[d] + ((depth[pass.slot[c]] * program.span[d]) * shaped(c));
	}
	for (std::size_t d = 0; d < program.num_dests; ++d) {
		if (program.dests[d].scope == scope && program.cabled[d]) {
			values[d] = program.dests[d].space.to_value(m[d]);
		}
	}
}

} // namespace deluge::synth::matrix_float
