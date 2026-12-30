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

/// @file
/// @brief The Wavetable FM grid's topology: which operators run, in what order, which of them run sample by sample
/// (a feedback loop), and each operator's inputs with their timing.
export module deluge.instruments.modern.audio.pool:wfm_topology;

import std.compat;

export namespace deluge::instruments::modern::audio::pool {

inline constexpr std::size_t kWfmOps = 6; ///< Operators in a Wavetable FM voice.

/// @brief One kind of grid cell (phase or position) for every pair, indexed [from][to].
using CellMask = std::array<std::array<bool, kWfmOps>, kWfmOps>;

/// @brief How the active operators are scheduled.
enum class Schedule : uint8_t {
	Split,  ///< Each operator outside a feedback loop on its own, op-major; each loop's members sample by sample.
	Single, ///< Every active operator in one sample-by-sample loop (the probe's alternative).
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
/// operator that is off are ignored; under Split the components are the grid's strongly connected components, in
/// topological order (among those free to go, the one with the lowest operator first).
[[nodiscard]] WfmTopology compile_topology(const std::array<bool, kWfmOps>& on, const CellMask& phase_cells,
                                           const CellMask& position_cells, Schedule schedule = Schedule::Split);

namespace detail::topology {

inline constexpr std::size_t kN = kWfmOps;
using Components = std::array<int, kN>; ///< Each operator's component, named by its lowest operator; −1 if off.

/// The edges among active operators into @p edge, and each operator's inputs, by ascending source, into @p t.
inline void collect_inputs(const std::array<bool, kN>& on, const CellMask& phase_cells, const CellMask& position_cells,
                           WfmTopology& t, CellMask& edge) {
	for (std::size_t to = 0; to < kN; ++to) {
		for (std::size_t from = 0; from < kN; ++from) {
			const bool phase = on[from] && on[to] && phase_cells[from][to];
			const bool position = on[from] && on[to] && position_cells[from][to];
			if (!phase && !position) {
				continue;
			}
			edge[from][to] = true;
			t.inputs[to][t.input_count[to]++] = {.from = static_cast<uint8_t>(from),
			                                     .delayed = from >= to,
			                                     .self = from == to,
			                                     .phase = phase,
			                                     .position = position};
			t.moving[to] = t.moving[to] || position;
			t.any_cell = true;
		}
	}
}

/// Every active operator in one loop, in index order.
inline void schedule_single(const std::array<bool, kN>& on, WfmTopology& t) {
	for (std::size_t k = 0; k < kN; ++k) {
		if (on[k]) {
			t.order[t.order_count++] = static_cast<uint8_t>(k);
		}
	}
	if (t.order_count > 0) {
		t.components[0] = {.first = 0, .count = t.order_count, .loop = true};
		t.component_count = 1;
	}
}

/// Which operators reach which over @p edge by a path of one or more edges (Warshall's closure).
[[nodiscard]] inline CellMask closure(const CellMask& edge) {
	CellMask reach = edge;
	for (std::size_t m = 0; m < kN; ++m) {
		for (std::size_t i = 0; i < kN; ++i) {
			for (std::size_t j = 0; j < kN; ++j) {
				reach[i][j] = reach[i][j] || (reach[i][m] && reach[m][j]);
			}
		}
	}
	return reach;
}

/// Each active operator's strongly connected component: the operators it reaches and that reach it.
[[nodiscard]] inline Components components_of(const std::array<bool, kN>& on, const CellMask& reach) {
	Components c{};
	for (std::size_t i = 0; i < kN; ++i) {
		c[i] = -1;
		if (!on[i]) {
			continue;
		}
		c[i] = static_cast<int>(i);
		for (std::size_t j = 0; j < i; ++j) {
			if (on[j] && reach[i][j] && reach[j][i]) {
				c[i] = c[j];
				break;
			}
		}
	}
	return c;
}

/// Whether component @p c 's every source outside it is placed.
[[nodiscard]] inline bool sources_placed(std::size_t c, const Components& comp, const CellMask& edge,
                                         const std::array<bool, kN>& placed) {
	for (std::size_t to = 0; to < kN; ++to) {
		if (comp[to] != static_cast<int>(c)) {
			continue;
		}
		for (std::size_t from = 0; from < kN; ++from) {
			const int fc = comp[from];
			if (edge[from][to] && fc != static_cast<int>(c) && !placed[static_cast<std::size_t>(fc)]) {
				return false;
			}
		}
	}
	return true;
}

/// The lowest-named unplaced component whose sources are placed, or −1.
[[nodiscard]] inline int next_component(const Components& comp, const CellMask& edge,
                                        const std::array<bool, kN>& placed) {
	for (std::size_t c = 0; c < kN; ++c) {
		if (comp[c] == static_cast<int>(c) && !placed[c] && sources_placed(c, comp, edge, placed)) {
			return static_cast<int>(c);
		}
	}
	return -1;
}

/// Component @p c appended to @p t 's schedule: its operators in index order; a loop if it has more than one or a
/// self edge.
inline void append_component(int c, const Components& comp, const CellMask& edge, WfmTopology& t) {
	WfmComponent run{.first = t.order_count, .count = 0, .loop = false};
	for (std::size_t k = 0; k < kN; ++k) {
		if (comp[k] == c) {
			t.order[t.order_count++] = static_cast<uint8_t>(k);
			++run.count;
			run.loop = run.loop || edge[k][k];
		}
	}
	run.loop = run.loop || run.count > 1;
	t.components[t.component_count++] = run;
}

} // namespace detail::topology

inline WfmTopology compile_topology(const std::array<bool, kWfmOps>& on, const CellMask& phase_cells,
                                    const CellMask& position_cells, Schedule schedule) {
	using namespace detail::topology;
	WfmTopology t{};
	t.active = on;
	CellMask edge{};
	collect_inputs(on, phase_cells, position_cells, t, edge);
	if (schedule == Schedule::Single) {
		schedule_single(on, t);
		return t;
	}
	const Components comp = components_of(on, closure(edge));
	std::array<bool, kN> placed{};
	for (int c = next_component(comp, edge, placed); c >= 0; c = next_component(comp, edge, placed)) {
		placed[static_cast<std::size_t>(c)] = true;
		append_component(c, comp, edge, t);
	}
	return t;
}

} // namespace deluge::instruments::modern::audio::pool
