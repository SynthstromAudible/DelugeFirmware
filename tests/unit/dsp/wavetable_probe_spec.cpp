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

// The wavetable probe (spec 2026-11-30 §2.3, T0): every layout stores the same samples, and reads them the same.

#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/wavetable_probe.h"

#include <array>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

using namespace deluge::dsp;
using namespace deluge::dsp::fp;
using namespace deluge::dsp::fp::wt_probe;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

constexpr std::array<Layout, 5> kLayouts{Layout::FRAME_MAJOR, Layout::PHASE_PAIRS, Layout::FRAME_PAIRS, Layout::QUADS,
                                         Layout::TILES};

/// A table of @p frames frames written in @p layout.
std::vector<std::byte> written(Layout layout, uint32_t frames) {
	std::vector<std::byte> out(layout_bytes(layout, frames));
	write_layout(layout, frames, out);
	return out;
}

/// The int16 at byte @p at of @p bytes.
int16_t i16_at(const std::vector<std::byte>& bytes, std::size_t at) {
	int16_t v = 0;
	std::memcpy(&v, bytes.data() + at, sizeof v);
	return v;
}

/// The source sample a stored frame @p j stands for: a one-frame table stores its frame twice.
int16_t source(uint32_t frames, uint32_t j, std::size_t band, std::size_t n) {
	return probe_sample(frames == 1 ? 0 : j, band, n);
}

/// Every entry of @p band in @p layout holds the samples the layout's table says it does.
bool stores_band(Layout layout, uint32_t frames, std::size_t band) {
	const std::vector<std::byte> t = written(layout, frames);
	const std::size_t base = band_offset_bytes(layout, frames, band);
	const std::size_t size = band_size(band);
	const uint32_t stored = stored_frames(frames);
	if (layout == Layout::TILES) {
		const std::size_t padded = 4 * ((size + 4) / 4); // the row (size + 1 samples) padded to a multiple of 4
		const std::size_t tile_rows = (stored + 3) / 4;
		for (uint32_t j = 0; j < tile_rows * 4; ++j) {
			for (std::size_t n = 0; n < padded; ++n) {
				const std::size_t at =
				    base + (j >> 2) * (16 * (padded / 4)) * 2 + (n >> 2) * 32 + (j & 3) * 8 + (n & 3) * 2;
				const uint32_t jj = j < stored ? j : stored - 1;
				const int16_t want = n <= size ? source(frames, jj, band, n) : int16_t{0};
				if (i16_at(t, at) != want) {
					return false;
				}
			}
		}
		return true;
	}
	const std::size_t entries = row_entries(layout, band);
	const std::size_t bytes = entry_bytes(layout);
	for (uint32_t j = 0; j < rows(layout, frames); ++j) {
		for (std::size_t n = 0; n < entries; ++n) {
			const std::size_t at = base + (j * entries + n) * bytes;
			std::array<int16_t, 4> want{};
			switch (layout) {
			case Layout::FRAME_MAJOR:
				want = {source(frames, j, band, n)};
				break;
			case Layout::PHASE_PAIRS:
				want = {source(frames, j, band, n), source(frames, j, band, n + 1)};
				break;
			case Layout::FRAME_PAIRS:
				want = {source(frames, j, band, n), source(frames, j + 1, band, n)};
				break;
			case Layout::QUADS:
				want = {source(frames, j, band, n), source(frames, j, band, n + 1), source(frames, j + 1, band, n),
				        source(frames, j + 1, band, n + 1)};
				break;
			case Layout::TILES:
				break;
			}
			for (std::size_t k = 0; k < bytes / 2; ++k) {
				if (i16_at(t, at + 2 * k) != want[k]) {
					return false;
				}
			}
		}
	}
	return true;
}

} // namespace

// clang-format off
describe wavetable_probe_spec_body("wavetable probe", ${
	context("layouts", _ {
		it("sizes each layout", _ {
			const std::size_t frame_major = 256 * 9739 * 2;
			to_be_at_least(expect(layout_bytes(Layout::FRAME_MAJOR, 256)), frame_major);
			expect(layout_bytes(Layout::FRAME_MAJOR, 256)).to_be_less_than(frame_major + 11 * 16);
			const std::size_t quads = 63 * 9728 * 8;
			to_be_at_least(expect(layout_bytes(Layout::QUADS, 64)), quads);
			expect(layout_bytes(Layout::QUADS, 64)).to_be_less_than(quads + 11 * 16);
			expect(layout_bytes(Layout::FRAME_MAJOR, 1)).to_equal(layout_bytes(Layout::FRAME_MAJOR, 2));
		});
		it("stores every entry from probe_sample", _ {
			for (Layout layout : kLayouts) {
				for (uint32_t frames : {uint32_t{1}, uint32_t{6}, uint32_t{256}}) {
					for (std::size_t band : {std::size_t{0}, std::size_t{4}, std::size_t{10}}) {
						expect(stores_band(layout, frames, band)).to_be_true();
					}
				}
			}
		});
		it("pads tiles with the last frame", _ {
			expect(stores_band(Layout::TILES, 6, 0)).to_be_true();
			expect(rows(Layout::TILES, 6)).to_equal(std::size_t{2});
		});
		it("reaches both ends of the int16 range", _ {
			bool low = false;
			bool high = false;
			for (std::size_t n = 0; n < 4096 && !(low && high); ++n) {
				for (uint32_t j = 0; j < 256; ++j) {
					const int16_t s = probe_sample(j, n % 11, n % 512);
					low = low || s < -32000;
					high = high || s > 32000;
				}
			}
			expect(low).to_be_true();
			expect(high).to_be_true();
		});
	});
});
// clang-format on
DELUGE_SPEC(wavetable_probe_spec, wavetable_probe_spec_body)
