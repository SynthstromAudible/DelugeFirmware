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
#include "dsp/core/sample.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/warp/warp_osc.h"

#include <cstddef>
#include <cstdint>
#include <tuple>

#include "support/spec_main.h"
#include <cppspec.hpp>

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
	it("moves a warp oscillator's block values and state, arrays and u32 phases included", _ {
		using P4 = Pack<f32, 4>;
		fp::warp::OscBlockT<P4> block{};
		fp::warp::OscBlockT<f32> lane{};
		lane.inc = 0x12345678U;
		lane.slot[1].k_whole = 7U;
		lane.slot[1].depth = 0.25f;
		set_lane(block, 3, lane);
		const auto back = get_lane<fp::warp::OscBlockT<f32>>(block, 3);
		expect(back.inc).to_equal(uint32_t{0x12345678U});
		expect(back.slot[1].k_whole).to_equal(uint32_t{7U});
		expect(back.slot[1].depth).to_equal(0.25f);
		fp::warp::OscStateT<P4> state{};
		fp::warp::OscStateT<f32> s{};
		s.master_previous[0] = 0xdeadbeefU;
		s.feedback2 = -0.5f;
		set_lane(state, 1, s);
		expect(get_lane<fp::warp::OscStateT<f32>>(state, 1).master_previous[0]).to_equal(uint32_t{0xdeadbeefU});
		expect(get_lane<fp::warp::OscStateT<f32>>(state, 1).feedback2).to_equal(-0.5f);
	});
});
// clang-format on
DELUGE_SPEC(lane_fields_spec, lane_fields_spec_body)
