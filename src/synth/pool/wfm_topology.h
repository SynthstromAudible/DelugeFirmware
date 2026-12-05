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

#include <array>
#include <cstddef>
#include <cstdint>

/// @file
/// @brief The Wavetable FM grid's topology: which operators run, in what order, which of them run sample by sample
/// (a feedback loop), and each operator's inputs with their timing.
namespace deluge::synth::fp {

inline constexpr std::size_t kWfmOps = 6; ///< Operators in a Wavetable FM voice.

/// @brief One kind of grid cell (phase or position) for every pair, indexed [from][to].
using CellMask = std::array<std::array<bool, kWfmOps>, kWfmOps>;

/// @brief How the active operators are scheduled.
enum class Schedule : uint8_t {
	SPLIT,  ///< Each operator outside a feedback loop on its own, op-major; each loop's members sample by sample.
	SINGLE, ///< Every active operator in one sample-by-sample loop (the probe's alternative).
};

/// @brief One input of an operator: a source operator and the cells it sends through.
struct WfmInput {
	uint8_t from = 0;      ///< The source operator.
	bool delayed = false;  ///< from >= to: reads the source's previous sample.
	bool self = false;     ///< from == to: reads the average of its last two sends.
	bool phase = false;    ///< A phase cell.
	bool position = false; ///< A position cell.
	bool operator==(const WfmInput&) const = default;
};

/// @brief A run of operators in the schedule.
struct WfmComponent {
	uint8_t first = 0; ///< Its first operator's place in WfmTopology::order.
	uint8_t count = 0; ///< Its operators.
	bool loop = false; ///< Rendered sample by sample (a cycle, or a self edge); else one operator, op-major.
	bool operator==(const WfmComponent&) const = default;
};

/// @brief A compiled grid.
struct WfmTopology {
	std::array<bool, kWfmOps> active{};                          ///< The operators that run.
	std::array<uint8_t, kWfmOps> order{};                        ///< By component; within one, in index order.
	uint8_t order_count = 0;                                     ///< Active operators.
	std::array<WfmComponent, kWfmOps> components{};              ///< In the order they render.
	uint8_t component_count = 0;                                 ///< Components.
	std::array<std::array<WfmInput, kWfmOps>, kWfmOps> inputs{}; ///< Per operator, by ascending source.
	std::array<uint8_t, kWfmOps> input_count{};                  ///< Per operator.
	std::array<bool, kWfmOps> moving{};                          ///< Receives a position cell: reads a moving frame.
	bool any_cell = false;                                       ///< Any input at all: the voice renders at 2×.
	bool operator==(const WfmTopology&) const = default;
};

/// @brief The topology of the operators @p on with the cells @p phase_cells and @p position_cells: cells to or from an
/// operator that is off are ignored; under SPLIT the components are the grid's strongly connected components, in
/// topological order (among those free to go, the one with the lowest operator first).
[[nodiscard]] WfmTopology compile_topology(const std::array<bool, kWfmOps>& on, const CellMask& phase_cells,
                                           const CellMask& position_cells, Schedule schedule = Schedule::SPLIT);

} // namespace deluge::synth::fp
