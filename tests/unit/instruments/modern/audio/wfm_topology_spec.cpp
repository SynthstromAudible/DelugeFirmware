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

// The Wavetable FM grid's topology: which operators run, in what order, which run per sample (a cycle or a self edge),
// and each operator's inputs with their timing (a send from a higher operator, or itself, is the previous sample's).

#include <array>
#include <cstddef>
#include <initializer_list>
#include <string>

#include "support/spec_main.h"
#include <cppspec.hpp>

import deluge.instruments.modern.audio.pool;

using namespace deluge::instruments::modern::audio::pool;

namespace {

[[nodiscard]] std::array<bool, kWfmOps> on(std::initializer_list<int> ops) {
	std::array<bool, kWfmOps> a{};
	for (const int k : ops) {
		a[static_cast<std::size_t>(k)] = true;
	}
	return a;
}

[[nodiscard]] CellMask cells(std::initializer_list<std::array<int, 2>> pairs) {
	CellMask m{};
	for (const auto& p : pairs) {
		m[static_cast<std::size_t>(p[0])][static_cast<std::size_t>(p[1])] = true;
	}
	return m;
}

/// The schedule's operators, as "0 1 2".
[[nodiscard]] std::string order_of(const WfmTopology& t) {
	std::string s;
	for (std::size_t k = 0; k < t.order_count; ++k) {
		s += (k > 0 ? " " : "") + std::to_string(t.order[k]);
	}
	return s;
}

/// Component @p c 's operators, as "0 1".
[[nodiscard]] std::string members(const WfmTopology& t, std::size_t c) {
	std::string s;
	for (std::size_t k = 0; k < t.components[c].count; ++k) {
		s += (k > 0 ? " " : "") + std::to_string(t.order[t.components[c].first + k]);
	}
	return s;
}

/// An input, as "from 1 delayed self phase position" (the flags it has).
[[nodiscard]] std::string str(const WfmInput& in) {
	std::string s = "from " + std::to_string(in.from);
	s += in.delayed ? " delayed" : "";
	s += in.self ? " self" : "";
	s += in.phase ? " phase" : "";
	s += in.position ? " position" : "";
	return s;
}

} // namespace

// clang-format off
describe wfm_topology_spec_body("Wavetable FM topology", ${
	it("orders a modulator after nothing and its carrier after it", _ {
		const WfmTopology t = compile_topology(on({0, 1}), cells({{0, 1}}), CellMask{});
		expect(order_of(t)).to_equal(std::string{"0 1"});
		expect(static_cast<int>(t.component_count)).to_equal(2);
		expect(t.components[0].loop).to_equal(false);
		expect(t.components[1].loop).to_equal(false);
		expect(static_cast<int>(t.input_count[1])).to_equal(1);
		expect(str(t.inputs[1][0])).to_equal(std::string{"from 0 phase"});
		expect(t.any_cell).to_equal(true);
	});

	it("delays a send from a higher operator to a lower one", _ {
		const WfmTopology t = compile_topology(on({0, 1}), cells({{1, 0}}), CellMask{});
		expect(order_of(t)).to_equal(std::string{"1 0"});
		expect(str(t.inputs[0][0])).to_equal(std::string{"from 1 delayed phase"});
		expect(t.components[0].loop).to_equal(false);
		expect(t.components[1].loop).to_equal(false);
	});

	it("makes self-feedback a loop of one", _ {
		const WfmTopology t = compile_topology(on({0}), cells({{0, 0}}), CellMask{});
		expect(static_cast<int>(t.component_count)).to_equal(1);
		expect(t.components[0].loop).to_equal(true);
		expect(str(t.inputs[0][0])).to_equal(std::string{"from 0 delayed self phase"});
	});

	it("makes a two-operator cycle one loop", _ {
		const WfmTopology t = compile_topology(on({0, 1}), cells({{0, 1}, {1, 0}}), CellMask{});
		expect(static_cast<int>(t.component_count)).to_equal(1);
		expect(t.components[0].loop).to_equal(true);
		expect(members(t, 0)).to_equal(std::string{"0 1"});
	});

	it("keeps position feedback a loop and marks it moving", _ {
		const WfmTopology t = compile_topology(on({2}), CellMask{}, cells({{2, 2}}));
		expect(static_cast<int>(t.component_count)).to_equal(1);
		expect(t.components[0].loop).to_equal(true);
		expect(t.moving[2]).to_equal(true);
		expect(str(t.inputs[2][0])).to_equal(std::string{"from 2 delayed self position"});
	});

	it("ignores cells to or from an operator that is off", _ {
		const WfmTopology t = compile_topology(on({0}), cells({{0, 3}, {3, 0}}), CellMask{});
		expect(t.active[3]).to_equal(false);
		expect(static_cast<int>(t.input_count[0])).to_equal(0);
		expect(t.any_cell).to_equal(false);
		expect(order_of(t)).to_equal(std::string{"0"});
	});

	it("orders a chain topologically", _ {
		const WfmTopology t = compile_topology(on({0, 1, 2}), cells({{2, 1}, {1, 0}}), CellMask{});
		expect(order_of(t)).to_equal(std::string{"2 1 0"});
	});

	it("puts every active operator in one loop under SINGLE", _ {
		const WfmTopology t = compile_topology(on({0, 2, 5}), cells({{0, 2}}), CellMask{}, Schedule::Single);
		expect(static_cast<int>(t.component_count)).to_equal(1);
		expect(t.components[0].loop).to_equal(true);
		expect(members(t, 0)).to_equal(std::string{"0 2 5"});
	});

	it("lists each operator's inputs by ascending source", _ {
		const WfmTopology t = compile_topology(on({1, 2, 4}), cells({{4, 2}}), cells({{1, 2}}));
		expect(static_cast<int>(t.input_count[2])).to_equal(2);
		expect(str(t.inputs[2][0])).to_equal(std::string{"from 1 position"});
		expect(str(t.inputs[2][1])).to_equal(std::string{"from 4 delayed phase"});
		expect(t.moving[2]).to_equal(true);
	});

	it("merges a phase cell and a position cell on the same pair into one input", _ {
		const WfmTopology t = compile_topology(on({0, 1}), cells({{0, 1}}), cells({{0, 1}}));
		expect(static_cast<int>(t.input_count[1])).to_equal(1);
		expect(str(t.inputs[1][0])).to_equal(std::string{"from 0 phase position"});
	});
});
// clang-format on
DELUGE_SPEC(wfm_topology_spec, wfm_topology_spec_body)
