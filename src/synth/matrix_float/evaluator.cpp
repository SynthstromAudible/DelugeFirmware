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
              std::span<const f32> bases, std::span<f32> values, f32* pooled_depth) {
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
	for (std::size_t k = 0; k < pass.num_cabled; ++k) {
		const uint8_t d = pass.cabled[k];
		m[d] = program.dests[d].space.to_mod(bases[d]);
	}
	// The pool applies its cable only at a depth of exactly 1, where the envelope alone ends the part; else it is the
	// evaluator's, like any cable
	const int pooled =
	    scope == ModScope::PART && program.pooled >= 0 && depth[program.pooled_slot] == 1.f ? program.pooled : -1;
	if (pooled_depth != nullptr) {
		*pooled_depth = program.pooled >= 0 ? depth[program.pooled_slot] : 0.f;
	}
	for (std::size_t c = pass.num_depth; c < pass.num_depth + pass.num_param; ++c) {
		if (static_cast<int>(c) == pooled) {
			continue; // the pool applies it, sample by sample
		}
		const uint8_t d = pass.target[c];
		const f32 s = shaped(c);
		const f32 dc = depth[pass.slot[c]];
		if (program.dests[d].space.kind == ModSpace::SCALE) {
			// A factor; (depth·s) + (1 − depth) is s exactly at depth 1
			m[d] = m[d] * (pass.bipolar_shaped[c] ? 1.f + (dc * s) : (dc * s) + (1.f - dc));
		}
		else {
			m[d] = m[d] + ((dc * program.span[d]) * s);
		}
	}
	for (std::size_t k = 0; k < pass.num_cabled; ++k) {
		const uint8_t d = pass.cabled[k];
		values[d] = program.dests[d].space.to_value(m[d]);
	}
}

} // namespace deluge::synth::matrix_float
