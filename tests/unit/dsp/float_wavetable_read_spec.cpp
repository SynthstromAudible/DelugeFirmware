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

// The flat wavetable read: a scalar bilinear reference, bit for bit; every lane as one voice; a single cycle at every
// position; the last frame at position 1.

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/wavetable/read.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

#include "dsp/float/wavetable/table.h"
#include "float_wavetable_tables.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fp;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

/// The scalar bilinear reference: the four int16 at frames j, j + 1 and samples n, n + 1, each × 2^−15, blended in
/// f32 in the read's order.
f32 reference(const wavetable::View& t, std::size_t band, uint32_t x, f32 y) {
	const uint32_t bits = band_bits(band);
	const uint32_t n = x >> (32 - bits);
	const f32 top = static_cast<f32>(wavetable::stored_frames(t.frames) - 1);
	const f32 fy = y * top;
	const f32 jf = std::min(std::trunc(fy), top - 1.f);
	const auto j = static_cast<std::size_t>(jf);
	const int16_t* row0 = t.samples + wavetable::band_offset(t.frames, band) + (j * wavetable::row_samples(band));
	const int16_t* row1 = row0 + wavetable::row_samples(band);
	const f32 s00 = static_cast<f32>(row0[n]) * 0x1p-15f;
	const f32 s01 = static_cast<f32>(row0[n + 1]) * 0x1p-15f;
	const f32 s10 = static_cast<f32>(row1[n]) * 0x1p-15f;
	const f32 s11 = static_cast<f32>(row1[n + 1]) * 0x1p-15f;
	const f32 tx = to_unit(x << bits);
	const f32 ty = fy - jf;
	const f32 a = s00 + (tx * (s01 - s00));
	const f32 b = s10 + (tx * (s11 - s10));
	return a + (ty * (b - a));
}

} // namespace

// clang-format off
describe float_wavetable_read_spec_body("float wavetable read", ${
	const wavetable_tables::Table t64 = wavetable_tables::build(64, 5U);
	it("reads as a scalar bilinear reference, bit for bit", _ {
		std::mt19937 rng{11};
		std::uniform_real_distribution<float> dy{0.f, 1.f};
		for (std::size_t band = 0; band < kSawBands; ++band) {
			for (int i = 0; i < 1000; ++i) {
				const uint32_t x = rng();
				const f32 y = i == 0 ? 0.f : (i == 1 ? 1.f : dy(rng));
				expect(wavetable::read_view<f32>(t64.view, band, x, y)).to_equal(reference(t64.view, band, x, y));
			}
		}
	});
	it("reads every lane as one voice", _ {
		std::mt19937 rng{12};
		std::uniform_real_distribution<float> dy{0.f, 1.f};
		for (int i = 0; i < 200; ++i) {
			std::array<std::size_t, 4> band{};
			std::array<uint32_t, 4> x{};
			std::array<f32, 4> y{};
			for (std::size_t l = 0; l < 4; ++l) {
				band[l] = rng() % kSawBands;
				x[l] = rng();
				y[l] = dy(rng);
			}
			U32Pack<4> off{};
			U32Pack<4> bits{};
			Pack<f32, 4> row{};
			U32Pack<4> xs{};
			Pack<f32, 4> ys{};
			for (std::size_t l = 0; l < 4; ++l) {
				off.set(l, static_cast<uint32_t>(2 * wavetable::band_offset(t64.view.frames, band[l])));
				bits.set(l, band_bits(band[l]));
				row.set(l, static_cast<f32>(2 * wavetable::row_samples(band[l])));
				xs.set(l, x[l]);
				ys.set(l, y[l]);
			}
			const auto* base = reinterpret_cast<const std::byte*>(t64.view.samples);
			const Pack<f32, 4> got = wavetable::read_flat<Pack<f32, 4>>(base, off, bits, row,
			                                                              wavetable::stored_frames(t64.view.frames), xs, ys);
			for (std::size_t l = 0; l < 4; ++l) {
				expect(got.get(l)).to_equal(wavetable::read_view<f32>(t64.view, band[l], x[l], y[l]));
			}
		}
	});
	it("reads a cell from core-side strides as read_cell does, bit for bit", _ {
		std::mt19937 rng{13};
		std::uniform_real_distribution<float> dy{0.f, 1.f};
		const auto* base = reinterpret_cast<const std::byte*>(t64.view.samples);
		const uint32_t stored = wavetable::stored_frames(t64.view.frames);
		for (int i = 0; i < 10000; ++i) {
			U32Pack<4> off{};
			U32Pack<4> bits{};
			U32Pack<4> row{};
			Pack<f32, 4> row_f{};
			U32Pack<4> xs{};
			Pack<f32, 4> ys{};
			std::array<uint32_t, 4> core_row{};
			for (std::size_t l = 0; l < 4; ++l) {
				const std::size_t band = rng() % kSawBands;
				off.set(l, static_cast<uint32_t>(2 * wavetable::band_offset(t64.view.frames, band)));
				bits.set(l, band_bits(band));
				core_row[l] = static_cast<uint32_t>(2 * wavetable::row_samples(band));
				row.set(l, core_row[l]);
				row_f.set(l, static_cast<f32>(core_row[l]));
				xs.set(l, static_cast<uint32_t>(rng()));
				ys.set(l, i == 0 ? 0.f : (i == 1 ? 1.f : dy(rng)));
			}
			const wavetable::Frame<Pack<f32, 4>> frame = wavetable::frame_at<Pack<f32, 4>>(row_f, stored, ys);
			const U32Pack<4> n = xs >> (U32Pack<4>{uint32_t{32}} - bits);
			const U32Pack<4> at = off + frame.row_offset + (n << 1);
			const Pack<f32, 4> tx = to_unit(xs << bits);
			const Pack<f32, 4> got = wavetable::read_cell_at(base, at, core_row, tx, frame.ty);
			const Pack<f32, 4> want = wavetable::read_cell<Pack<f32, 4>>(base, off, bits, row, frame, xs);
			for (std::size_t l = 0; l < 4; ++l) {
				expect(std::bit_cast<uint32_t>(got.get(l))).to_equal(std::bit_cast<uint32_t>(want.get(l)));
			}
		}
	});
	it("reads a single cycle at every position", _ {
		const wavetable_tables::Table one = wavetable_tables::build(1, 6U);
		std::mt19937 rng{13};
		for (int i = 0; i < 100; ++i) {
			const uint32_t x = rng();
			const f32 at0 = wavetable::read_view<f32>(one.view, 0, x, 0.f);
			expect(wavetable::read_view<f32>(one.view, 0, x, 0.5f)).to_equal(at0);
			expect(wavetable::read_view<f32>(one.view, 0, x, 1.f)).to_equal(at0);
		}
	});
	it("reads the last frame at position 1", _ {
		const wavetable_tables::Table t8 = wavetable_tables::build(8, 7U);
		std::mt19937 rng{14};
		for (int i = 0; i < 100; ++i) {
			const uint32_t x = rng();
			const uint32_t n = x >> (32 - band_bits(0));
			const int16_t* last = t8.view.samples + (7 * wavetable::row_samples(0));
			const f32 tx = to_unit(x << band_bits(0));
			const f32 s0 = static_cast<f32>(last[n]) * 0x1p-15f;
			const f32 s1 = static_cast<f32>(last[n + 1]) * 0x1p-15f;
			// Frame 6 blended fully toward frame 7 (j = F − 2, ty = 1): the last frame, to the blend's rounding.
			const f32 got = wavetable::read_view<f32>(t8.view, 0, x, 1.f);
			expect(got).to_equal(reference(t8.view, 0, x, 1.f));
			expect(static_cast<double>(got)).to_be_within(1e-6).of(static_cast<double>(s0 + (tx * (s1 - s0))));
		}
	});
});
// clang-format on
DELUGE_SPEC(float_wavetable_read_spec, float_wavetable_read_spec_body)
