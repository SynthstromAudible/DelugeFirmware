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

#include "synth/pool/wfm_topology.h"

namespace deluge::synth::fp {

namespace {

constexpr std::size_t kN = kWfmOps;
using Components = std::array<int, kN>; ///< Each operator's component, named by its lowest operator; −1 if off.

/// The edges among active operators into @p edge, and each operator's inputs, by ascending source, into @p t.
void collect_inputs(const std::array<bool, kN>& on, const CellMask& phase_cells, const CellMask& position_cells,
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
void schedule_single(const std::array<bool, kN>& on, WfmTopology& t) {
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
[[nodiscard]] CellMask closure(const CellMask& edge) {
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
[[nodiscard]] Components components_of(const std::array<bool, kN>& on, const CellMask& reach) {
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
[[nodiscard]] bool sources_placed(std::size_t c, const Components& comp, const CellMask& edge,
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
[[nodiscard]] int next_component(const Components& comp, const CellMask& edge, const std::array<bool, kN>& placed) {
	for (std::size_t c = 0; c < kN; ++c) {
		if (comp[c] == static_cast<int>(c) && !placed[c] && sources_placed(c, comp, edge, placed)) {
			return static_cast<int>(c);
		}
	}
	return -1;
}

/// Component @p c appended to @p t 's schedule: its operators in index order; a loop if it has more than one or a
/// self edge.
void append_component(int c, const Components& comp, const CellMask& edge, WfmTopology& t) {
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

} // namespace

WfmTopology compile_topology(const std::array<bool, kWfmOps>& on, const CellMask& phase_cells,
                             const CellMask& position_cells, Schedule schedule) {
	WfmTopology t{};
	t.active = on;
	CellMask edge{};
	collect_inputs(on, phase_cells, position_cells, t, edge);
	if (schedule == Schedule::SINGLE) {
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

} // namespace deluge::synth::fp
