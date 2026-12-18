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

// The rotated wavetable's arithmetic: the mirror, the rotated coordinates (exactly flat at θ = 0), wraps by the
// shortest step and their fraction, and the capped event list.

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/wavetable/rotate.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <random>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fp;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

// clang-format off
describe float_wavetable_rotate_spec_body("float wavetable rotation", ${
	it("mirrors into the unit range, continuously", _ {
		expect(wavetable::mirror_unit(-0.3f)).to_equal(0.3f);
		expect(wavetable::mirror_unit(1.4f)).to_equal(0.6f);
		expect(wavetable::mirror_unit(0.25f)).to_equal(0.25f);
		for (const f32 edge : {0.f, 1.f}) {
			for (const f32 d : {1e-3f, -1e-3f}) {
				const f32 change = std::abs(wavetable::mirror_unit(edge + d) - wavetable::mirror_unit(edge));
				expect(static_cast<double>(change)).to_be_less_than(1e-3 + 1e-7);
			}
		}
	});
	it("rotates to the flat read at θ = 0", _ {
		std::mt19937 rng{21};
		std::uniform_real_distribution<float> dp{0.f, 1.f};
		for (int i = 0; i < 1000; ++i) {
			const uint32_t p = rng();
			const f32 pos = dp(rng);
			expect(wavetable::rotated_x<f32>(p, 0.f)).to_equal(p);
			expect(wavetable::rotated_y<f32>(p, pos, 0.f)).to_equal(pos);
		}
	});
	it("reads the frame axis as the wave at 90°", _ {
		std::mt19937 rng{22};
		for (int i = 0; i < 1000; ++i) {
			const uint32_t p = rng();
			const auto off = static_cast<int64_t>(wavetable::rotated_x<f32>(p, -1.f)) - (int64_t{1} << 31);
			expect(static_cast<double>(std::abs(off))).to_be_less_than(1024.0);
			expect(static_cast<double>(wavetable::rotated_y<f32>(p, 0.5f, 1.f)))
			    .to_be_within(1e-6).of(static_cast<double>(to_unit(p)));
		}
	});
	it("detects forward and backward wraps by the shortest step", _ {
		expect(wavetable::wrap_kind(0xF0000000U, 0x10000000U)).to_equal(1);
		expect(wavetable::wrap_kind(0x10000000U, 0xF0000000U)).to_equal(-1);
		expect(wavetable::wrap_kind(0x10000000U, 0x20000000U)).to_equal(0);
		expect(wavetable::wrap_kind(0x20000000U, 0x10000000U)).to_equal(0);
		expect(wavetable::wrap_kind(0x20000000U, 0x20000000U)).to_equal(0);
		expect(wavetable::wrap_tau(0xF0000000U, 0x10000000U)).to_equal(0.5f);
		expect(wavetable::wrap_tau(0x10000000U, 0xF0000000U)).to_equal(0.5f);
		expect(wavetable::any_wrap<f32>(0xF0000000U, 0x10000000U)).to_be_true();
		expect(wavetable::any_wrap<f32>(0x10000000U, 0x20000000U)).to_be_false();
		U32Pack<4> prev{0x10000000U};
		U32Pack<4> now{0x20000000U};
		expect(wavetable::any_wrap<Pack<f32, 4>>(prev, now)).to_be_false();
		prev.set(2, 0xF0000000U);
		expect(wavetable::any_wrap<Pack<f32, 4>>(prev, now)).to_be_true();
		prev.set(2, 0x30000000U);
		expect(wavetable::any_wrap<Pack<f32, 4>>(prev, now)).to_be_false();
		now.set(1, 0xF0000000U);
		expect(wavetable::any_wrap<Pack<f32, 4>>(prev, now)).to_be_true();
	});
	it("keeps the first 16 events per lane", _ {
		wavetable::WrapEvents<4> events;
		for (uint16_t i = 0; i < 20; ++i) {
			events.add(1, {.index = i, .lane = 1, .sign = 1, .tau = 0.5f, .weight = 1.f, .y = 0.f});
		}
		expect(events.count(1)).to_equal(std::size_t{16});
		expect(events.count(0)).to_equal(std::size_t{0});
		for (uint16_t i = 0; i < 16; ++i) {
			expect(events.of(1)[i].index).to_equal(i);
		}
		events.clear();
		expect(events.count(1)).to_equal(std::size_t{0});
	});
});
// clang-format on
DELUGE_SPEC(float_wavetable_rotate_spec, float_wavetable_rotate_spec_body)
