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

#include "synth/matrix_float/program.h"

#include <array>
#include <span>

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

} // namespace deluge::synth::matrix_float
