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

// fp::U32Pack and the phase conversions: lane results equal the scalar ones, and the conversions are exact where
// their documentation says so.

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/u32_pack.h"

#include <array>
#include <cstddef>
#include <cstdint>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

// The spec's own float arithmetic rounds as written, as the kernels' does, so its twin built with unsafe-math float
// flags (u32_pack_unsafe_math_spec) holds the conversions to the same results.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {
constexpr std::array<uint32_t, 4> kPhases{uint32_t{0}, uint32_t{0x40000000}, uint32_t{0xfffffff0},
                                          uint32_t{0x12345678}};
constexpr std::array<f32, 4> kCycles{0.f, 0.25f, -1.75f, 300.f};
} // namespace

// clang-format off
describe u32_pack_spec_body("u32 phase lanes", ${
	it("wraps a sum, a difference and a product as uint32_t does", _ {
		fp::U32Pack<4> a;
		fp::U32Pack<4> b;
		for (std::size_t i = 0; i < 4; ++i) { a.set(i, kPhases[i]); b.set(i, kPhases[3 - i]); }
		const fp::U32Pack<4> sum = a + b;
		const fp::U32Pack<4> difference = a - b;
		const fp::U32Pack<4> product = a * b;
		for (std::size_t i = 0; i < 4; ++i) {
			expect(sum.get(i)).to_equal(static_cast<uint32_t>(kPhases[i] + kPhases[3 - i]));
			expect(difference.get(i)).to_equal(static_cast<uint32_t>(kPhases[i] - kPhases[3 - i]));
			expect(product.get(i)).to_equal(static_cast<uint32_t>(kPhases[i] * kPhases[3 - i]));
		}
	});
	it("compares unsigned and selects by the mask", _ {
		fp::U32Pack<4> a;
		for (std::size_t i = 0; i < 4; ++i) { a.set(i, kPhases[i]); }
		const fp::U32Pack<4> b{uint32_t{0x20000000}};
		const fp::U32Pack<4> picked = select(a < b, fp::U32Pack<4>{uint32_t{7}}, a);
		for (std::size_t i = 0; i < 4; ++i) {
			expect(picked.get(i)).to_equal(kPhases[i] < uint32_t{0x20000000} ? uint32_t{7} : kPhases[i]);
		}
	});
	it("reads a phase as cycles exactly to 24 bits, lane for lane", _ {
		fp::U32Pack<4> p;
		for (std::size_t i = 0; i < 4; ++i) { p.set(i, kPhases[i]); }
		const Pack<f32, 4> u = fp::to_unit(p);
		for (std::size_t i = 0; i < 4; ++i) {
			expect(u.get(i)).to_equal(fp::to_unit(kPhases[i]));
			expect(static_cast<double>(u.get(i))).to_equal(static_cast<double>(kPhases[i] >> 8) / 16777216.0);
		}
	});
	it("turns signed cycles into a wrapped phase, clamped to the limit, lane for lane", _ {
		Pack<f32, 4> c;
		for (std::size_t i = 0; i < 4; ++i) { c.set(i, kCycles[i]); }
		const fp::U32Pack<4> p = fp::phase_of(c);
		for (std::size_t i = 0; i < 4; ++i) { expect(p.get(i)).to_equal(fp::phase_of(kCycles[i])); }
		expect(fp::phase_of(0.25f)).to_equal(uint32_t{0x40000000});
		expect(fp::phase_of(-1.75f)).to_equal(uint32_t{0x40000000});
		expect(fp::phase_of(300.f)).to_equal(fp::phase_of(fp::kPhaseOfLimit));
	});
	it("makes an increment to full precision", _ {
		expect(fp::increment_of(0.25f)).to_equal(uint32_t{0x40000000});
		expect(fp::increment_of(1.f / 64.f)).to_equal(uint32_t{1} << 26);
		expect(fp::increment_of(0.1f)).to_equal(static_cast<uint32_t>(static_cast<double>(0.1f) * 4294967296.0));
	});
	it("gathers by u32 index, lane for lane", _ {
		const std::array<f32, 8> table{0.f, 1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 7.f};
		fp::U32Pack<4> index;
		for (std::size_t i = 0; i < 4; ++i) { index.set(i, uint32_t{7} - static_cast<uint32_t>(2 * i)); }
		const Pack<f32, 4> g = gather_at(table.data(), index); // the hidden friend, found by argument-dependent lookup
		for (std::size_t i = 0; i < 4; ++i) { expect(g.get(i)).to_equal(fp::gather_at(table.data(), index.get(i))); }
	});
	it("puts one lane without touching the others", _ {
		Pack<f32, 2> v{1.f};
		fp::put_lane(v, 1, 3.f);
		expect(v.get(0)).to_equal(1.f);
		expect(v.get(1)).to_equal(3.f);
		fp::U32Pack<2> p{uint32_t{5}};
		fp::put_lane(p, 0, uint32_t{9});
		expect(p.get(0)).to_equal(uint32_t{9});
		expect(p.get(1)).to_equal(uint32_t{5});
	});
});
// clang-format on
DELUGE_SPEC(u32_pack_spec, u32_pack_spec_body)
