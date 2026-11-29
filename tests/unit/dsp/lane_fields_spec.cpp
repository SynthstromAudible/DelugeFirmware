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

// set_lane and get_lane over a struct with an f32 field and a u32 field: the u32 moves exactly, other lanes stay.

#include "dsp/core/pack_f32.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/float/osc/u32_pack.h"

#include <cppspec.hpp>
#include <cstdint>
#include <tuple>

#include "support/spec_main.h"

using namespace deluge::dsp;

namespace {
template <class V>
struct Mixed {
	V level{};
	fp::U32Of<V> phase{};
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields = std::tuple{&Mixed::level, &Mixed::phase};
};
} // namespace

// clang-format off
describe lane_fields_spec_body("lane fields", ${
	it("moves a u32 field exactly and an f32 field as before", _ {
		Mixed<Pack<f32, 4>> packed{};
		set_lane(packed, 2, Mixed<f32>{.level = 0.5f, .phase = uint32_t{0xfedcba98}});
		const Mixed<f32> back = get_lane<Mixed<f32>>(packed, 2);
		expect(back.level).to_equal(0.5f);
		expect(back.phase).to_equal(uint32_t{0xfedcba98});
	});
	it("leaves the other lanes as they were", _ {
		Mixed<Pack<f32, 4>> packed{};
		set_lane(packed, 1, Mixed<f32>{.level = 1.f, .phase = uint32_t{0xffffffff}});
		for (std::size_t lane : {std::size_t{0}, std::size_t{2}, std::size_t{3}}) {
			const Mixed<f32> other = get_lane<Mixed<f32>>(packed, lane);
			expect(other.level).to_equal(0.f);
			expect(other.phase).to_equal(uint32_t{0});
		}
	});
});
// clang-format on
DELUGE_SPEC(lane_fields_spec, lane_fields_spec_body)
