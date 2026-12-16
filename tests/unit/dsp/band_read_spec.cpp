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
#include "dsp/core/sample.h"
#include "dsp/float/osc/band_read.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"
#include "dsp/float/osc/u32_pack.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>

#include "warp_spec_support.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

// The spec's own float arithmetic rounds as written, as the kernels' does, so its twin built with unsafe-math float
// flags (band_read_unsafe_math_spec) holds the read to the same results.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

// clang-format off
describe band_read_spec_body("band read", ${
	fp::build_saw_bands();
	fp::build_tri_bands();
	it("builds triangles: odd harmonics at 8/(π²h²), none even, none above the band's top", _ {
		const auto size3 = static_cast<double>(fp::band_size(3));
		const std::span<const f32> band3{fp::tri_bands() + fp::band_offset(3), fp::band_size(3)}; // harmonics up to 127
		for (int h : {1, 3, 5, 127}) {
			const double expected = 8.0 / (std::numbers::pi * std::numbers::pi * h * h);
			expect(warp_spec::bin(band3, static_cast<double>(h) / size3)).to_be_within(1e-5 + (1e-3 * expected)).of(expected);
		}
		expect(warp_spec::bin(band3, 2.0 / size3)).to_be_less_than(1e-6);
		expect(warp_spec::bin(band3, 129.0 / size3)).to_be_less_than(1e-6);
		expect(fp::tri_bands()[fp::band_offset(3) + (fp::band_size(3) / 4)]).to_be_within(2e-2f).of(1.f);
	});
	it("halves a band's size for every two halvings of its harmonics, down to 512, the bands back to back", _ {
		const std::array<std::size_t, fp::kSawBands> sizes{2048, 2048, 1024, 1024, 512, 512, 512, 512, 512, 512, 512};
		std::size_t at = 0;
		for (std::size_t b = 0; b < fp::kSawBands; ++b) {
			expect(fp::band_size(b)).to_equal(sizes[b]);
			expect(std::size_t{1} << fp::band_bits(b)).to_equal(sizes[b]);
			expect(fp::band_offset(b)).to_equal(at);
			at += sizes[b] + 1;
		}
		expect(fp::kBandSetSize).to_equal(at);
	});
	it("holds a small band's harmonics, and none above its top", _ {
		const auto size7 = static_cast<double>(fp::band_size(7));
		const std::span<const f32> band7{fp::saw_bands() + fp::band_offset(7), fp::band_size(7)}; // harmonics 1 to 8
		for (int h : {1, 2, 8}) {
			const double expected = 2.0 / (std::numbers::pi * h);
			expect(warp_spec::bin(band7, static_cast<double>(h) / size7)).to_be_within(1e-5 + (1e-3 * expected)).of(expected);
		}
		expect(warp_spec::bin(band7, 9.0 / size7)).to_be_less_than(1e-6);
	});
	it("reads a whole index exactly and interpolates linearly between", _ {
		const f32* t = fp::saw_bands();
		for (const std::size_t band : {std::size_t{0}, std::size_t{5}, std::size_t{9}}) {
			const auto start = static_cast<uint32_t>(fp::band_offset(band));
			const uint32_t bits = fp::band_bits(band);
			const uint32_t at_index_7 = uint32_t{7} << (32 - bits);
			expect(fp::read_band<f32>(t, start, bits, at_index_7)).to_equal(t[start + 7]);
			const uint32_t halfway = at_index_7 + (uint32_t{1} << (31 - bits));
			expect(fp::read_band<f32>(t, start, bits, halfway)).to_be_within(1e-7f).of(0.5f * (t[start + 7] + t[start + 8]));
			// The top of the cycle reads the band's last two samples, the repeated first among them.
			expect(fp::read_band<f32>(t, start, bits, ~uint32_t{0}))
			    .to_be_within(1e-6f).of(t[start + fp::band_size(band)]);
		}
	});
	it("reads every lane as the scalar read, bit for bit", _ {
		const f32* t = fp::tri_bands();
		fp::U32Pack<4> start;
		fp::U32Pack<4> bits;
		fp::U32Pack<4> phase;
		for (std::size_t i = 0; i < 4; ++i) {
			start.set(i, static_cast<uint32_t>(fp::band_offset(3 * i)));
			bits.set(i, fp::band_bits(3 * i)); // a different size in every lane
			phase.set(i, uint32_t{0x12345678} * static_cast<uint32_t>(i + 1));
		}
		const Pack<f32, 4> got = fp::read_band<Pack<f32, 4>>(t, start, bits, phase);
		for (std::size_t i = 0; i < 4; ++i) {
			expect(got.get(i)).to_equal(fp::read_band<f32>(t, start.get(i), bits.get(i), phase.get(i)));
		}
	});
});
// clang-format on
DELUGE_SPEC(band_read_spec, band_read_spec_body)
