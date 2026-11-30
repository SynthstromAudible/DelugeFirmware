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

#include "dsp/core/pack_f32.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/osc/wavetable_probe.h"

#include <algorithm>
#include <array>
#include <cmath>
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

/// The reference bilinear read: frame-major source samples, the probe's index rule, in the probe's operation order.
f32 reference_read(uint32_t frames, std::size_t band, uint32_t x, f32 y) {
	const uint32_t bits = band_bits(band);
	const std::size_t n = x >> (32 - bits);
	const f32 tx = to_unit(x << bits);
	const uint32_t stored = stored_frames(frames);
	const f32 fy = y * static_cast<f32>(stored - 1);
	const f32 jf = std::min(trunc_nonnegative(fy), static_cast<f32>(stored - 2));
	const auto j = static_cast<uint32_t>(jf);
	const f32 ty = fy - jf;
	const auto q = [](int16_t v) { return static_cast<f32>(v) * 0x1p-15f; };
	const f32 s00 = q(source(frames, j, band, n));
	const f32 s01 = q(source(frames, j, band, n + 1));
	const f32 s10 = q(source(frames, j + 1, band, n));
	const f32 s11 = q(source(frames, j + 1, band, n + 1));
	const f32 a = mul_add(s00, tx, s01 - s00);
	const f32 b = mul_add(s10, tx, s11 - s10);
	return mul_add(a, ty, b - a);
}

/// The phases the reads are checked at: the cycle's ends and middle, then a fixed pseudo-random walk.
std::vector<uint32_t> test_phases() {
	std::vector<uint32_t> out{0U, 0xFFFFFFFFU, 0x80000000U};
	uint32_t r = 12345U;
	while (out.size() < 257) {
		r = r * 1664525U + 1013904223U;
		out.push_back(r);
	}
	return out;
}

constexpr std::array<f32, 4> kYs{0.f, 0.37f, 0.5f, 1.f};

/// Every scalar read of @p layout in gather form @p G matches the reference.
template <Layout L, Gather G>
bool scalar_reads_match(uint32_t frames) {
	const std::vector<std::byte> t = written(L, frames);
	const View view{t.data(), L, frames};
	for (std::size_t band : {std::size_t{0}, std::size_t{4}, std::size_t{10}}) {
		const BandT<f32> b = band_of(view, band);
		for (uint32_t x : test_phases()) {
			for (f32 y : kYs) {
				if (read_bilinear<L, G, f32>(view, b, x, y) != reference_read(frames, band, x, y)) {
					return false;
				}
			}
		}
	}
	return true;
}

/// Each lane of a Pack<f32, 4> read of @p layout, four bands, phases and positions at once, matches the reference.
template <Layout L, Gather G>
bool pack_reads_match(uint32_t frames) {
	using P4 = Pack<f32, 4>;
	const std::vector<std::byte> t = written(L, frames);
	const View view{t.data(), L, frames};
	constexpr std::array<std::size_t, 4> kBands{0, 4, 10, 2};
	BandT<P4> bands{};
	for (std::size_t i = 0; i < 4; ++i) {
		set_lane(bands, i, band_of(view, kBands[i]));
	}
	const std::vector<uint32_t> phases = test_phases();
	for (std::size_t k = 0; k + 4 <= phases.size(); ++k) {
		U32Pack<4> x;
		P4 y;
		for (std::size_t i = 0; i < 4; ++i) {
			x.set(i, phases[k + i]);
			y.set(i, kYs[(k + i) % 4]);
		}
		const P4 got = read_bilinear<L, G, P4>(view, bands, x, y);
		for (std::size_t i = 0; i < 4; ++i) {
			if (got.get(i) != reference_read(frames, kBands[i], phases[k + i], kYs[(k + i) % 4])) {
				return false;
			}
		}
	}
	return true;
}

template <Layout L>
bool every_form_matches() {
	return scalar_reads_match<L, Gather::STAGED>(1) && pack_reads_match<L, Gather::STAGED>(1)
	       && pack_reads_match<L, Gather::LANES>(1) && scalar_reads_match<L, Gather::STAGED>(6)
	       && scalar_reads_match<L, Gather::LANES>(64) && pack_reads_match<L, Gather::STAGED>(6)
	       && pack_reads_match<L, Gather::LANES>(6) && pack_reads_match<L, Gather::STAGED>(64)
	       && pack_reads_match<L, Gather::LANES>(64);
}

/// f0/fs of lane @p lane at 44.1 kHz: 110 Hz · 1.5^lane, as the bench's lanes play.
f32 lane_frequency(std::size_t lane) {
	f32 f = 110.f / 44100.f;
	for (std::size_t i = 0; i < lane; ++i) {
		f = f * 1.5f;
	}
	return f;
}

constexpr std::size_t kRender = 256;

template <Layout L, Gather G>
std::vector<f32> flat_render(const View& view, const BlockT<f32>& block, uint32_t phase) {
	StateT<f32> st{.phase = phase};
	std::vector<f32> out(kRender);
	render_flat<L, G, f32>(view, block, st, out);
	return out;
}

template <Layout L, Gather G, bool kPrefetch>
std::vector<f32> rotated_render(const View& view, const BlockT<f32>& block, uint32_t phase) {
	StateT<f32> st{.phase = phase};
	std::vector<f32> out(kRender);
	render_rotated<L, G, kPrefetch, f32>(view, block, st, out);
	return out;
}

/// At angle 0 the rotated loop renders the flat loop's samples exactly.
template <Layout L>
bool rotation_zero_is_flat() {
	const std::vector<std::byte> t = written(L, 64);
	const View view{t.data(), L, 64};
	for (f32 position : {0.f, 0.1f, 0.3f, 0.71f, 1.f}) {
		const BlockT<f32> block = block_of(view, 0.013f, position, 0.f);
		if (rotated_render<L, Gather::STAGED, false>(view, block, 0x12345678U)
		    != flat_render<L, Gather::STAGED>(view, block, 0x12345678U)) {
			return false;
		}
	}
	return true;
}

/// Each lane of a Pack<f32, 4> render equals the scalar render of that lane's block.
template <Layout L, Gather G, bool kRotated, bool kPrefetch>
bool lanes_render_as_scalars(uint32_t frames) {
	using P4 = Pack<f32, 4>;
	const std::vector<std::byte> t = written(L, frames);
	const View view{t.data(), L, frames};
	constexpr std::array<f32, 4> kPositions{0.f, 0.3f, 0.7f, 1.f};
	constexpr std::array<f32, 4> kAngles{0.f, 20.f, 45.f, 90.f};
	BlockT<P4> block{};
	StateT<P4> st{};
	std::array<BlockT<f32>, 4> scalar{};
	for (std::size_t i = 0; i < 4; ++i) {
		scalar[i] = block_of(view, lane_frequency(i), kPositions[i], kRotated ? kAngles[i] : 0.f);
		set_lane(block, i, scalar[i]);
		st.phase.set(i, 0x01000000U * static_cast<uint32_t>(i + 1));
	}
	std::vector<P4> out(kRender);
	if constexpr (kRotated) {
		render_rotated<L, G, kPrefetch, P4>(view, block, st, out);
	}
	else {
		render_flat<L, G, P4>(view, block, st, out);
	}
	for (std::size_t i = 0; i < 4; ++i) {
		const uint32_t phase = 0x01000000U * static_cast<uint32_t>(i + 1);
		const std::vector<f32> want = kRotated ? rotated_render<L, Gather::STAGED, false>(view, scalar[i], phase)
		                                       : flat_render<L, Gather::STAGED>(view, scalar[i], phase);
		for (std::size_t k = 0; k < kRender; ++k) {
			if (out[k].get(i) != want[k]) {
				return false;
			}
		}
	}
	return true;
}

template <Layout L>
bool every_render_matches() {
	return lanes_render_as_scalars<L, Gather::STAGED, false, false>(64)
	       && lanes_render_as_scalars<L, Gather::LANES, false, false>(64)
	       && lanes_render_as_scalars<L, Gather::STAGED, true, false>(64)
	       && lanes_render_as_scalars<L, Gather::LANES, true, false>(64)
	       && lanes_render_as_scalars<L, Gather::LANES, true, true>(64)
	       && lanes_render_as_scalars<L, Gather::LANES, true, true>(6);
}

/// The rotated read evaluated in double: the spec's coordinates, bilinear over probe_sample.
double reference_rotated(uint32_t frames, std::size_t band, uint32_t phase, double position, double degrees) {
	const double theta = degrees * 3.14159265358979323846 / 180.0;
	const double u = static_cast<double>(phase) / 4294967296.0 - 0.5;
	double x = static_cast<double>(phase) / 4294967296.0 + u * (std::cos(theta) - 1.0);
	x -= std::floor(x);
	double y = position + u * std::sin(theta);
	y = y < 0.0 ? -y : (y > 1.0 ? 2.0 - y : y);
	const std::size_t size = band_size(band);
	const uint32_t stored = stored_frames(frames);
	const double fx = x * static_cast<double>(size);
	const double fy = y * static_cast<double>(stored - 1);
	const std::size_t n = std::min(static_cast<std::size_t>(fx), size - 1);
	const auto j = std::min(static_cast<uint32_t>(fy), stored - 2);
	const double tx = fx - static_cast<double>(n);
	const double ty = fy - static_cast<double>(j);
	const auto q = [](int16_t v) { return static_cast<double>(v) / 32768.0; };
	const double a = q(source(frames, j, band, n)) * (1.0 - tx) + q(source(frames, j, band, n + 1)) * tx;
	const double b = q(source(frames, j + 1, band, n)) * (1.0 - tx) + q(source(frames, j + 1, band, n + 1)) * tx;
	return a * (1.0 - ty) + b * ty;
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
	context("reads", _ {
		it("reads frame-major the same as the reference, in both gather forms", _ {
			expect(every_form_matches<Layout::FRAME_MAJOR>()).to_be_true();
		});
		it("reads phase pairs the same as the reference", _ {
			expect(every_form_matches<Layout::PHASE_PAIRS>()).to_be_true();
		});
		it("reads frame pairs the same as the reference", _ {
			expect(every_form_matches<Layout::FRAME_PAIRS>()).to_be_true();
		});
		it("reads quads the same as the reference", _ {
			expect(every_form_matches<Layout::QUADS>()).to_be_true();
		});
		it("reads tiles the same as the reference", _ {
			expect(every_form_matches<Layout::TILES>()).to_be_true();
		});
		it("converts Q15 extremes exactly", _ {
			std::vector<std::byte> t(layout_bytes(Layout::FRAME_MAJOR, 2));
			const std::size_t size = band_size(0);
			for (std::size_t j = 0; j < 2; ++j) {
				for (std::size_t n = 0; n <= size; ++n) {
					const int16_t v = (n % 2 == 0) ? int16_t{-32768} : int16_t{32767};
					std::memcpy(t.data() + (j * (size + 1) + n) * 2, &v, sizeof v);
				}
			}
			const View view{t.data(), Layout::FRAME_MAJOR, 2};
			const BandT<f32> b = band_of(view, 0);
			const uint32_t at0 = 0U;
			const uint32_t at1 = uint32_t{1} << (32 - band_bits(0));
			expect(read_bilinear<Layout::FRAME_MAJOR, Gather::STAGED, f32>(view, b, at0, 0.f)).to_equal(-1.f);
			expect(read_bilinear<Layout::FRAME_MAJOR, Gather::STAGED, f32>(view, b, at1, 0.f)).to_equal(32767.f * 0x1p-15f);
			BandT<Pack<f32, 4>> bands{};
			for (std::size_t i = 0; i < 4; ++i) {
				set_lane(bands, i, b);
			}
			const Pack<f32, 4> high_lanes =
			    read_bilinear<Layout::FRAME_MAJOR, Gather::LANES, Pack<f32, 4>>(view, bands, U32Pack<4>{at1}, Pack<f32, 4>{0.f});
			const Pack<f32, 4> low_lanes =
			    read_bilinear<Layout::FRAME_MAJOR, Gather::LANES, Pack<f32, 4>>(view, bands, U32Pack<4>{at0}, Pack<f32, 4>{0.f});
			const Pack<f32, 4> high_staged =
			    read_bilinear<Layout::FRAME_MAJOR, Gather::STAGED, Pack<f32, 4>>(view, bands, U32Pack<4>{at1}, Pack<f32, 4>{0.f});
			const Pack<f32, 4> low_staged =
			    read_bilinear<Layout::FRAME_MAJOR, Gather::STAGED, Pack<f32, 4>>(view, bands, U32Pack<4>{at0}, Pack<f32, 4>{0.f});
			for (std::size_t i = 0; i < 4; ++i) {
				expect(high_lanes.get(i)).to_equal(32767.f * 0x1p-15f);
				expect(low_lanes.get(i)).to_equal(-1.f);
				expect(high_staged.get(i)).to_equal(32767.f * 0x1p-15f);
				expect(low_staged.get(i)).to_equal(-1.f);
			}
		});
		it("mirrors into the unit interval", _ {
			expect(mirror_unit(-0.5f)).to_equal(0.5f);
			expect(mirror_unit(1.5f)).to_equal(0.5f);
			expect(mirror_unit(-1.f)).to_equal(1.f);
			expect(mirror_unit(2.f)).to_equal(0.f);
			expect(mirror_unit(0.25f)).to_equal(0.25f);
			expect(mirror_unit(1.f)).to_equal(1.f);
			const Pack<f32, 4> m = mirror_unit(Pack<f32, 4>{-0.5f});
			expect(m.get(3)).to_equal(0.5f);
		});
	});
	context("renders", _ {
		it("rotates to the flat read at angle 0", _ {
			expect(rotation_zero_is_flat<Layout::FRAME_MAJOR>()).to_be_true();
			expect(rotation_zero_is_flat<Layout::PHASE_PAIRS>()).to_be_true();
			expect(rotation_zero_is_flat<Layout::FRAME_PAIRS>()).to_be_true();
			expect(rotation_zero_is_flat<Layout::QUADS>()).to_be_true();
			expect(rotation_zero_is_flat<Layout::TILES>()).to_be_true();
		});
		it("renders each lane as its scalar, flat and rotated, in every layout and gather form", _ {
			expect(every_render_matches<Layout::FRAME_MAJOR>()).to_be_true();
			expect(every_render_matches<Layout::PHASE_PAIRS>()).to_be_true();
			expect(every_render_matches<Layout::FRAME_PAIRS>()).to_be_true();
			expect(every_render_matches<Layout::QUADS>()).to_be_true();
			expect(every_render_matches<Layout::TILES>()).to_be_true();
		});
		it("follows the reference rotation", _ {
			const std::vector<std::byte> t = written(Layout::FRAME_MAJOR, 64);
			const View view{t.data(), Layout::FRAME_MAJOR, 64};
			const BlockT<f32> block = block_of(view, 0.013f, 0.4f, 45.f);
			const std::size_t band = saw_band_for(0.013f * (std::cos(0.785398163f) + std::sin(0.785398163f)));
			StateT<f32> st{.phase = 0x12345678U};
			uint32_t phase = 0x12345678U;
			std::vector<f32> out(kRender);
			render_rotated<Layout::FRAME_MAJOR, Gather::STAGED, false, f32>(view, block, st, out);
			for (std::size_t k = 0; k < kRender; ++k) {
				phase += block.inc;
				expect(static_cast<double>(out[k])).to_be_within(1e-3).of(reference_rotated(64, band, phase, 0.4, 45.0));
			}
		});
	});
});
// clang-format on
DELUGE_SPEC(wavetable_probe_spec, wavetable_probe_spec_body)
