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

// The pool's bank shapes for each live part count, and their cost.

#include <array>
#include <cstddef>

#include "support/spec_main.h"
#include <cppspec.hpp>

import deluge.instruments.modern.audio.pool;

using namespace deluge::instruments::modern::audio::pool;

// clang-format off
describe pool_shapes_spec_body("pool bank shapes", ${
	it("fills Poly4 banks and puts the rest in one bank", _ {
		struct Row { std::size_t parts; Shapes shapes; };
		const std::array<Row, 10> rows{{
		    {0, {.poly4 = 0, .remainder = Width::None}},  {1, {.poly4 = 0, .remainder = Width::Mono}},
		    {2, {.poly4 = 0, .remainder = Width::Poly2}}, {3, {.poly4 = 0, .remainder = Width::Poly4}},
		    {4, {.poly4 = 1, .remainder = Width::None}},  {5, {.poly4 = 1, .remainder = Width::Mono}},
		    {6, {.poly4 = 1, .remainder = Width::Poly2}}, {7, {.poly4 = 1, .remainder = Width::Poly4}},
		    {8, {.poly4 = 2, .remainder = Width::None}},  {9, {.poly4 = 2, .remainder = Width::Mono}},
		}};
		for (const Row& row : rows) {
			expect(shapes_for(row.parts) == row.shapes).to_equal(true);
			// Lanes hold every part and park at most one: lanes − parts is 0 or 1 (it would wrap if lanes fell short).
			expect(shapes_for(row.parts).lanes() - row.parts).to_be_less_than(std::size_t{2});
		}
		expect(shapes_for(7).poly4_banks()).to_equal(std::size_t{2});
		expect(shapes_for(6).poly4_banks()).to_equal(std::size_t{1});
	});
	it("costs the banks it renders", _ {
		const CostTable table{.mono = 95.f, .poly2 = 120.f, .poly4 = 200.f};
		expect(cost_of(shapes_for(0), table)).to_equal(0.f);
		expect(cost_of(shapes_for(1), table)).to_equal(95.f);
		expect(cost_of(shapes_for(3), table)).to_equal(200.f);
		expect(cost_of(shapes_for(6), table)).to_equal(320.f);
		expect(cost_of(shapes_for(9), table)).to_equal(495.f);
	});
});
// clang-format on
DELUGE_SPEC(pool_shapes_spec, pool_shapes_spec_body)
