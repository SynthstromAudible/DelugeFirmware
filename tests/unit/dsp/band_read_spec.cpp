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

// The triangle bands' spectrum, and read_band from u32 phase: exact at whole indices, linear between, lane for lane.

#include "dsp/core/pack_f32.h"
#include "dsp/float/osc/band_read.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"
#include "dsp/float/osc/u32_pack.h"

#include <cmath>
#include <cppspec.hpp>
#include <cstdint>
#include <numbers>
#include <span>

#include "warp_spec_support.h"

#include "support/spec_main.h"

using namespace deluge::dsp;

// The spec's own float arithmetic rounds as written, as the kernels' does, so its twin built with the device's float
// flags (band_read_unsafe_math_spec) holds the read to the same results.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {
constexpr auto kStride = static_cast<uint32_t>(fp::kSawBandSize + 1);
} // namespace

// clang-format off
describe band_read_spec_body("band read", ${
	fp::build_saw_bands();
	fp::build_tri_bands();
	it("builds triangles: odd harmonics at 8/(π²h²), none even, none above the band's top", _ {
		const std::span<const f32> band3{fp::tri_bands() + (3 * kStride), fp::kSawBandSize}; // harmonics up to 127
		for (int h : {1, 3, 5, 127}) {
			const double expected = 8.0 / (std::numbers::pi * std::numbers::pi * h * h);
			expect(warp_spec::bin(band3, static_cast<double>(h) / fp::kSawBandSize))
			    .to_be_within(1e-5 + (1e-3 * expected)).of(expected);
		}
		expect(warp_spec::bin(band3, 2.0 / fp::kSawBandSize)).to_be_less_than(1e-6);
		expect(warp_spec::bin(band3, 129.0 / fp::kSawBandSize)).to_be_less_than(1e-6);
		expect(fp::tri_bands()[(3 * kStride) + (fp::kSawBandSize / 4)]).to_be_within(2e-2f).of(1.f);
	});
	it("reads a whole index exactly and interpolates linearly between", _ {
		const f32* t = fp::saw_bands();
		const uint32_t start = 5 * kStride;
		const uint32_t at_index_7 = uint32_t{7} << (32 - fp::kBandBits);
		expect(fp::read_band<f32>(t, start, at_index_7)).to_equal(t[start + 7]);
		const uint32_t halfway = at_index_7 + (uint32_t{1} << (31 - fp::kBandBits));
		expect(fp::read_band<f32>(t, start, halfway)).to_be_within(1e-7f).of(0.5f * (t[start + 7] + t[start + 8]));
		expect(std::isfinite(fp::read_band<f32>(t, start, ~uint32_t{0}))).to_be_true();
	});
	it("reads every lane as the scalar read, bit for bit", _ {
		const f32* t = fp::tri_bands();
		fp::U32Pack<4> start;
		fp::U32Pack<4> phase;
		for (std::size_t i = 0; i < 4; ++i) {
			start.set(i, static_cast<uint32_t>(2 * i) * kStride);
			phase.set(i, uint32_t{0x12345678} * static_cast<uint32_t>(i + 1));
		}
		const Pack<f32, 4> got = fp::read_band<Pack<f32, 4>>(t, start, phase);
		for (std::size_t i = 0; i < 4; ++i) {
			expect(got.get(i)).to_equal(fp::read_band<f32>(t, start.get(i), phase.get(i)));
		}
	});
});
// clang-format on
DELUGE_SPEC(band_read_spec, band_read_spec_body)
