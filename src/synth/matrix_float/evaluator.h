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

#include "synth/matrix_float/descriptors.h"
#include "synth/matrix_float/math.h"
#include "synth/matrix_float/program.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

/// @file
/// @brief Evaluates one scope's pass of a layer's Program: once a block for the layer, once a block for each part.
namespace deluge::synth::matrix_float {

/// @brief Every source's value, by Source; the evaluator reads those its cables name.
using Sources = std::array<f32, kSourceCount>;

/// @brief @p scope's cabled destinations of @p program into @p values (indexed as the program's destinations): each its
/// base in its space, plus each cable's depth × span × its shaped source (a SCALE destination's base times each
/// cable's factor, 1 + depth·(s − 1), or 1 + depth·s for a bipolar reading) (depth cables having added to the depths
/// they target, clamped to [−1, 1]), out of the space and clamped. The rest of @p values is left as it is: the caller
/// fills it with the bases (an uncabled destination is its base exactly).
/// @param depths The layer's depth-slot params.
/// @param bases Each destination's value before modulation (the host's modulation already added).
/// @param pooled_depth When given, in the PART pass: the depth of the cable the pool may apply (Program::pooled),
/// depth cables included; 0 when there is none. At a depth of exactly 1 the evaluator leaves it out (the pool applies
/// it); at any other, it applies it as any cable.
void evaluate(const Program& program, ModScope scope, const Sources& sources, std::span<const f32, kDepthSlots> depths,
              std::span<const f32> bases, std::span<f32> values, f32* pooled_depth = nullptr);

/// @brief Every source's value, by Source, in each lane of @p V.
template <class V>
using SourcesT = std::array<V, kSourceCount>;

/// @brief evaluate() over the lanes of @p V (a Pack: a bank's parts, a lane each): the sources, the depths after depth
/// cables, the values and the pool cable's depth differ per lane; the program, the layer's depths and the bases are
/// every lane's. Each lane computes what evaluate() does for it. Depths are at most 1 (clamped): the pool's cable, on a
/// SCALE destination, is a factor of 1 in a lane whose depth is 1.
template <class V>
void evaluate_lanes(const Program& program, ModScope scope, const SourcesT<V>& sources,
                    std::span<const f32, kDepthSlots> depths, std::span<const f32> bases, std::span<V> values,
                    V* pooled_depth = nullptr) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using dsp::select;
	const Program::Pass& pass = program.pass[std::to_underlying(scope)];
	std::array<V, kDepthSlots> depth{};
	for (std::size_t k = 0; k < kDepthSlots; ++k) {
		depth[k] = V{depths[k]};
	}
	const auto shaped = [&](std::size_t c) {
		return shape_lanes(sources[pass.source[c]], pass.bipolar[c], pass.polarity[c], pass.invert[c],
		                   pass.exponent[c]);
	};
	for (std::size_t c = 0; c < pass.num_depth; ++c) {
		const uint8_t t = pass.target[c];
		depth[t] = clamp_lanes(depth[t] + (V{depths[pass.slot[c]]} * shaped(c)), -1.f, 1.f);
	}
	// Written for the cabled destinations before any read: no value-initialisation
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): the loop below writes what is read
	std::array<V, kMaxDestinations> m;
	for (std::size_t k = 0; k < pass.num_cabled; ++k) {
		const uint8_t d = pass.cabled[k];
		m[d] = V{program.dests[d].space.to_mod(bases[d])}; // a base is every lane's
	}
	const int pooled = scope == ModScope::Part ? program.pooled : -1;
	if (pooled_depth != nullptr) {
		*pooled_depth = program.pooled >= 0 ? depth[program.pooled_slot] : V{0.f};
	}
	for (std::size_t c = pass.num_depth; c < pass.num_depth + pass.num_param; ++c) {
		const uint8_t d = pass.target[c];
		const V s = shaped(c);
		const V dc = depth[pass.slot[c]];
		if (program.dests[d].space.kind == ModSpace::Scale) {
			// A factor; (depth·s) + (1 − depth) is s exactly at depth 1
			const V factor = pass.bipolar_shaped[c] ? V{1.f} + (dc * s) : (dc * s) + (V{1.f} - dc);
			// The pool applies its cable in a lane whose depth is exactly 1 (a depth is at most 1): a factor of 1 there
			m[d] = static_cast<int>(c) == pooled ? m[d] * select(dc < V{1.f}, factor, V{1.f}) : m[d] * factor;
		}
		else {
			m[d] = m[d] + ((dc * V{program.span[d]}) * s);
		}
	}
	for (std::size_t k = 0; k < pass.num_cabled; ++k) {
		const uint8_t d = pass.cabled[k];
		values[d] = program.dests[d].space.to_value_lanes(m[d]);
	}
}

} // namespace deluge::synth::matrix_float
