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
#include "synth/matrix_float/descriptors.h"
#include "synth/matrix_float/math.h"
#include "synth/matrix_float/program.h"

#include <algorithm>
#include <cassert>
#include <span>
#include <utility>

namespace deluge::synth::matrix_float {

void evaluate(const Program& program, ModScope scope, const Sources& sources, std::span<const f32, kDepthSlots> depths,
              std::span<const f32> bases, std::span<f32> values, f32* pooled_depth) {
	assert(bases.size() >= program.num_dests && values.size() >= program.num_dests);
	evaluate_lanes<f32>(program, scope, sources, depths, bases, values, pooled_depth);
}

} // namespace deluge::synth::matrix_float
