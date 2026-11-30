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
#pragma once

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/u32_pack.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <tuple>

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

/// @file
/// @brief The wavetable layout probe (T0 of the float warp wavetable design, §2.3): a synthetic int16 band set in each
/// candidate layout, for the rig to time. The table build (T1) replaces it with the layouts the probe chooses.
namespace deluge::dsp::fp::wt_probe {

/// @brief How a band's int16 samples are arranged. s[j][n] is frame j's sample n; a row is one frame's band.
enum class Layout : uint8_t {
	FRAME_MAJOR, ///< s[j][n], each row followed by its guard (sample 0 again).
	PHASE_PAIRS, ///< (s[j][n], s[j][n + 1]) as one 32-bit entry: a phase-axis pair per load.
	FRAME_PAIRS, ///< (s[j][n], s[j + 1][n]) as one 32-bit entry: a frame-axis pair per load.
	QUADS, ///< (s[j][n], s[j][n + 1], s[j + 1][n], s[j + 1][n + 1]) as one 64-bit entry: a bilinear cell per load.
	TILES, ///< s[j][n] in 4-frame × 4-sample tiles (one 32-byte line), tiles row-major, row-major inside.
};

/// @brief The frames a table of @p frames stores: a single cycle is stored twice, so a frame pair always exists.
[[nodiscard]] constexpr uint32_t stored_frames(uint32_t frames) {
	return std::max(frames, uint32_t{2});
}

/// @brief Bytes in one entry of @p layout.
[[nodiscard]] constexpr std::size_t entry_bytes(Layout layout) {
	switch (layout) {
	case Layout::PHASE_PAIRS:
	case Layout::FRAME_PAIRS:
		return 4;
	case Layout::QUADS:
		return 8;
	case Layout::FRAME_MAJOR:
	case Layout::TILES:
		break;
	}
	return 2;
}

/// @brief Samples in a TILES row of @p band, the guard included, padded to a whole tile.
[[nodiscard]] constexpr std::size_t tile_row_samples(std::size_t band) {
	return 4 * ((band_size(band) + 4) / 4);
}

/// @brief Entries in one row of @p band: a frame's row, or for TILES one tile row's samples (4 frames).
[[nodiscard]] constexpr std::size_t row_entries(Layout layout, std::size_t band) {
	switch (layout) {
	case Layout::PHASE_PAIRS:
	case Layout::QUADS:
		return band_size(band);
	case Layout::TILES:
		return 4 * tile_row_samples(band);
	case Layout::FRAME_MAJOR:
	case Layout::FRAME_PAIRS:
		break;
	}
	return band_size(band) + 1;
}

/// @brief Rows of a band of a table of @p frames: frames, frame pairs, or for TILES tile rows.
[[nodiscard]] constexpr std::size_t rows(Layout layout, uint32_t frames) {
	const std::size_t f = stored_frames(frames);
	switch (layout) {
	case Layout::FRAME_PAIRS:
	case Layout::QUADS:
		return f - 1;
	case Layout::TILES:
		return (f + 3) / 4;
	case Layout::FRAME_MAJOR:
	case Layout::PHASE_PAIRS:
		break;
	}
	return f;
}

/// @brief Band @p band's bytes, rounded up to 16.
[[nodiscard]] constexpr std::size_t band_bytes(Layout layout, uint32_t frames, std::size_t band) {
	const std::size_t raw = rows(layout, frames) * row_entries(layout, band) * entry_bytes(layout);
	return (raw + 15) & ~std::size_t{15};
}

/// @brief Band @p band's first byte in a table of @p frames in @p layout.
[[nodiscard]] constexpr std::size_t band_offset_bytes(Layout layout, uint32_t frames, std::size_t band) {
	std::size_t at = 0;
	for (std::size_t b = 0; b < band; ++b) {
		at += band_bytes(layout, frames, b);
	}
	return at;
}

/// @brief A whole table's bytes.
[[nodiscard]] constexpr std::size_t layout_bytes(Layout layout, uint32_t frames) {
	return band_offset_bytes(layout, frames, kSawBands);
}

/// @brief Frame @p frame's sample @p n of band @p band: a deterministic hash over the whole int16 range.
/// @param n In [0, band_size(band)]; band_size(band) is the guard, sample 0 again.
[[nodiscard]] inline int16_t probe_sample(uint32_t frame, std::size_t band, std::size_t n) {
	if (n == band_size(band)) {
		n = 0;
	}
	uint32_t h =
	    (frame * 0x9E3779B1U) ^ (static_cast<uint32_t>(band) * 0x85EBCA77U) ^ (static_cast<uint32_t>(n) * 0xC2B2AE3DU);
	h ^= h >> 16;
	h *= 0x85EBCA6BU;
	h ^= h >> 13;
	h *= 0xC2B2AE35U;
	h ^= h >> 16;
	return static_cast<int16_t>(h >> 16);
}

/// @brief Writes a table of @p frames in @p layout from probe_sample.
/// @pre `out.size() >= layout_bytes(layout, frames)`.
inline void write_layout(Layout layout, uint32_t frames, std::span<std::byte> out) {
	assert(out.size() >= layout_bytes(layout, frames));
	const uint32_t stored = stored_frames(frames);
	const auto s = [frames, stored](uint32_t j, std::size_t band, std::size_t n) {
		const uint32_t jj = std::min(j, stored - 1);
		return probe_sample(frames == 1 ? 0 : jj, band, n);
	};
	const auto put = [&out](std::size_t at, int16_t v) { std::memcpy(out.data() + at, &v, sizeof v); };
	for (std::size_t band = 0; band < kSawBands; ++band) {
		const std::size_t base = band_offset_bytes(layout, frames, band);
		const std::size_t size = band_size(band);
		std::memset(out.data() + base, 0, band_bytes(layout, frames, band));
		if (layout == Layout::TILES) {
			for (uint32_t j = 0; j < rows(layout, frames) * 4; ++j) {
				for (std::size_t n = 0; n <= size; ++n) {
					put(base + (j >> 2) * row_entries(layout, band) * 2 + (n >> 2) * 32 + (j & 3) * 8 + (n & 3) * 2,
					    s(j, band, n));
				}
			}
			continue;
		}
		const std::size_t entries = row_entries(layout, band);
		const std::size_t bytes = entry_bytes(layout);
		for (uint32_t j = 0; j < rows(layout, frames); ++j) {
			for (std::size_t n = 0; n < entries; ++n) {
				const std::size_t at = base + (j * entries + n) * bytes;
				switch (layout) {
				case Layout::FRAME_MAJOR:
					put(at, s(j, band, n));
					break;
				case Layout::PHASE_PAIRS:
					put(at, s(j, band, n));
					put(at + 2, s(j, band, n + 1));
					break;
				case Layout::FRAME_PAIRS:
					put(at, s(j, band, n));
					put(at + 2, s(j + 1, band, n));
					break;
				case Layout::QUADS:
					put(at, s(j, band, n));
					put(at + 2, s(j, band, n + 1));
					put(at + 4, s(j + 1, band, n));
					put(at + 6, s(j + 1, band, n + 1));
					break;
				case Layout::TILES:
					break;
				}
			}
		}
	}
}

/// @brief How a read gets each lane's samples into a vector.
enum class Gather : uint8_t {
	STAGED, ///< Scalar loads per lane into a stack array, then one vector load (as U32Pack::gather_at).
	LANES,  ///< NEON lane loads (vld1/vld2/vld4 .16 to a lane) straight from each lane's address; STAGED elsewhere.
};

/// @brief A written table: its bytes, layout and frame count.
struct View {
	const std::byte* base; ///< The table's first byte.
	Layout layout;         ///< How it was written.
	uint32_t frames;       ///< The source's frames (a single cycle is stored twice).
};

/// @brief Bytes from one row of @p band to the next: a frame's row, or for TILES a tile row.
[[nodiscard]] constexpr std::size_t row_bytes(Layout layout, std::size_t band) {
	return row_entries(layout, band) * entry_bytes(layout);
}

/// @brief One band's place in a table, over V: each lane may read its own band.
template <class V>
struct BandT {
	U32Of<V> offset_bytes{uint32_t{0}}; ///< The band's first byte.
	U32Of<V> bits{uint32_t{11}};        ///< log2 of the band's size: a phase's top bits are the sample index.
	V row_bytes{0.f};                   ///< row_bytes() as f32, so a row offset is an f32 product (no vmul.i32).
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields = std::tuple{&BandT::offset_bytes, &BandT::bits, &BandT::row_bytes};
};

/// @brief Band @p band of @p t, for one lane.
[[nodiscard]] inline BandT<f32> band_of(const View& t, std::size_t band) {
	return {.offset_bytes = static_cast<uint32_t>(band_offset_bytes(t.layout, t.frames, band)),
	        .bits = band_bits(band),
	        .row_bytes = static_cast<f32>(row_bytes(t.layout, band))};
}

/// @brief @p y reflected into [0, 1]: 1 − |1 − |y||, for y in [−1, 2].
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V mirror_unit(V y) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return V{1.f} - abs(V{1.f} - abs(y));
}

namespace detail {

/// @brief @p x (non-negative, below 2^31) as u32, truncated.
[[nodiscard]] [[gnu::always_inline]] inline uint32_t to_u32(f32 x) {
	return static_cast<uint32_t>(static_cast<int32_t>(x));
}
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline U32Pack<N> to_u32(Pack<f32, N> x) {
	const auto ints = __builtin_convertvector(x.v, dsp::detail::I32Lanes<N>);
	return U32Pack<N>{std::bit_cast<dsp::detail::U32Lanes<N>>(ints)};
}

[[nodiscard]] [[gnu::always_inline]] inline f32 lower(f32 a, f32 b) {
	return std::min(a, b);
}
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, N> lower(Pack<f32, N> a, Pack<f32, N> b) {
	return min(a, b);
}

/// @brief @p a where lane < @p limit, else @p b.
[[nodiscard]] [[gnu::always_inline]] inline uint32_t below_or(uint32_t v, uint32_t limit, uint32_t a, uint32_t b) {
	return v < limit ? a : b;
}
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline U32Pack<N> below_or(U32Pack<N> v, uint32_t limit, U32Pack<N> a,
                                                                U32Pack<N> b) {
	return select(v < U32Pack<N>{limit}, a, b);
}

[[nodiscard]] [[gnu::always_inline]] inline uint32_t lane_of(uint32_t x, std::size_t /*i*/) {
	return x;
}
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline uint32_t lane_of(U32Pack<N> x, std::size_t i) {
	return x.get(i);
}

[[nodiscard]] [[gnu::always_inline]] inline int32_t load16(const std::byte* p) {
	int16_t v = 0;
	std::memcpy(&v, p, sizeof v);
	return v;
}

/// @brief N int16 values (held as int32) as Q15 f32.
[[nodiscard]] [[gnu::always_inline]] inline f32 from_q15(const std::array<int32_t, 1>& a) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return static_cast<f32>(a[0]) * 0x1p-15f;
}
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, N> from_q15(const std::array<int32_t, N>& a) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	dsp::detail::I32Lanes<N> ints;
	std::memcpy(&ints, a.data(), sizeof ints);
	return Pack<f32, N>{__builtin_convertvector(ints, dsp::detail::F32Lanes<N>)} * Pack<f32, N>{0x1p-15f};
}

/// @brief A bilinear cell's four samples, as Q15 f32.
template <class V>
struct Cell {
	V s00; ///< Frame j, sample n.
	V s01; ///< Frame j, sample n + 1.
	V s10; ///< Frame j + 1, sample n.
	V s11; ///< Frame j + 1, sample n + 1.
};

/// @brief Byte offsets of a cell's four samples (or entries) in the table, per lane.
template <class P>
struct CellOffsets {
	P at;  ///< The cell's first entry (s00, or the entry holding it).
	P d01; ///< s01 minus at (FRAME_MAJOR, TILES).
	P d10; ///< s10 (or its entry) minus at.
	P d11; ///< s11 minus at (TILES).
};

/// @brief The cell's samples by scalar loads per lane, staged through arrays.
template <Layout L, class V>
[[nodiscard]] [[gnu::always_inline]] inline Cell<V> load_staged(const std::byte* base, const CellOffsets<U32Of<V>>& o) {
	constexpr std::size_t kN = kLanesOf<V>;
	std::array<int32_t, kN> a00{};
	std::array<int32_t, kN> a01{};
	std::array<int32_t, kN> a10{};
	std::array<int32_t, kN> a11{};
	for (std::size_t i = 0; i < kN; ++i) {
		const std::byte* p = base + lane_of(o.at, i);
		const std::byte* q = base + lane_of(o.at, i) + lane_of(o.d10, i);
		if constexpr (L == Layout::FRAME_MAJOR || L == Layout::PHASE_PAIRS) {
			a00[i] = load16(p);
			a01[i] = load16(p + 2);
			a10[i] = load16(q);
			a11[i] = load16(q + 2);
		}
		else if constexpr (L == Layout::FRAME_PAIRS) {
			a00[i] = load16(p);
			a10[i] = load16(p + 2);
			a01[i] = load16(p + 4);
			a11[i] = load16(p + 6);
		}
		else if constexpr (L == Layout::QUADS) {
			a00[i] = load16(p);
			a01[i] = load16(p + 2);
			a10[i] = load16(p + 4);
			a11[i] = load16(p + 6);
		}
		else {
			a00[i] = load16(p);
			a01[i] = load16(p + lane_of(o.d01, i));
			a10[i] = load16(q);
			a11[i] = load16(p + lane_of(o.d11, i));
		}
	}
	return {.s00 = from_q15(a00), .s01 = from_q15(a01), .s10 = from_q15(a10), .s11 = from_q15(a11)};
}

#ifdef __ARM_NEON
/// @brief Four int16 lanes as Q15 f32: each zipped into the top half of an int32 lane (a lane move, not a widening
/// arithmetic op), then the fixed-point convert with 31 fraction bits. s · 2^16 · 2^−31 = s · 2^−15, exactly.
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, 4> q15x4(int16x4_t v) {
	const int16x4x2_t z = vzip_s16(vdup_n_s16(0), v);
	const int32x4_t top = vreinterpretq_s32_s16(vcombine_s16(z.val[0], z.val[1]));
	return Pack<f32, 4>{std::bit_cast<dsp::detail::F32Lanes<4>>(vcvtq_n_f32_s32(top, 31))};
}

/// @brief The cell's samples by NEON lane loads, four lanes.
template <Layout L>
[[nodiscard]] [[gnu::always_inline]] inline Cell<Pack<f32, 4>> load_lanes(const std::byte* base,
                                                                          const CellOffsets<U32Pack<4>>& o) {
	const int16x4_t z = vdup_n_s16(0);
	const auto at = [&](std::size_t i, uint32_t d) { return reinterpret_cast<const int16_t*>(base + o.at.get(i) + d); };
	if constexpr (L == Layout::QUADS) {
		int16x4x4_t c{{z, z, z, z}};
		c = vld4_lane_s16(at(0, 0), c, 0);
		c = vld4_lane_s16(at(1, 0), c, 1);
		c = vld4_lane_s16(at(2, 0), c, 2);
		c = vld4_lane_s16(at(3, 0), c, 3);
		return {.s00 = q15x4(c.val[0]), .s01 = q15x4(c.val[1]), .s10 = q15x4(c.val[2]), .s11 = q15x4(c.val[3])};
	}
	else if constexpr (L == Layout::TILES) {
		int16x4_t s00 = z;
		int16x4_t s01 = z;
		int16x4_t s10 = z;
		int16x4_t s11 = z;
		s00 = vld1_lane_s16(at(0, 0), s00, 0);
		s01 = vld1_lane_s16(at(0, o.d01.get(0)), s01, 0);
		s10 = vld1_lane_s16(at(0, o.d10.get(0)), s10, 0);
		s11 = vld1_lane_s16(at(0, o.d11.get(0)), s11, 0);
		s00 = vld1_lane_s16(at(1, 0), s00, 1);
		s01 = vld1_lane_s16(at(1, o.d01.get(1)), s01, 1);
		s10 = vld1_lane_s16(at(1, o.d10.get(1)), s10, 1);
		s11 = vld1_lane_s16(at(1, o.d11.get(1)), s11, 1);
		s00 = vld1_lane_s16(at(2, 0), s00, 2);
		s01 = vld1_lane_s16(at(2, o.d01.get(2)), s01, 2);
		s10 = vld1_lane_s16(at(2, o.d10.get(2)), s10, 2);
		s11 = vld1_lane_s16(at(2, o.d11.get(2)), s11, 2);
		s00 = vld1_lane_s16(at(3, 0), s00, 3);
		s01 = vld1_lane_s16(at(3, o.d01.get(3)), s01, 3);
		s10 = vld1_lane_s16(at(3, o.d10.get(3)), s10, 3);
		s11 = vld1_lane_s16(at(3, o.d11.get(3)), s11, 3);
		return {.s00 = q15x4(s00), .s01 = q15x4(s01), .s10 = q15x4(s10), .s11 = q15x4(s11)};
	}
	else {
		// Two adjacent int16 per load: (s00, s01) and (s10, s11), or for FRAME_PAIRS (s00, s10) and (s01, s11).
		const uint32_t second = L == Layout::FRAME_PAIRS ? 4U : 0U;
		int16x4x2_t lo{{z, z}};
		int16x4x2_t hi{{z, z}};
		lo = vld2_lane_s16(at(0, 0), lo, 0);
		hi = vld2_lane_s16(at(0, second != 0 ? second : o.d10.get(0)), hi, 0);
		lo = vld2_lane_s16(at(1, 0), lo, 1);
		hi = vld2_lane_s16(at(1, second != 0 ? second : o.d10.get(1)), hi, 1);
		lo = vld2_lane_s16(at(2, 0), lo, 2);
		hi = vld2_lane_s16(at(2, second != 0 ? second : o.d10.get(2)), hi, 2);
		lo = vld2_lane_s16(at(3, 0), lo, 3);
		hi = vld2_lane_s16(at(3, second != 0 ? second : o.d10.get(3)), hi, 3);
		if constexpr (L == Layout::FRAME_PAIRS) {
			return {.s00 = q15x4(lo.val[0]), .s01 = q15x4(hi.val[0]), .s10 = q15x4(lo.val[1]), .s11 = q15x4(hi.val[1])};
		}
		else {
			return {.s00 = q15x4(lo.val[0]), .s01 = q15x4(lo.val[1]), .s10 = q15x4(hi.val[0]), .s11 = q15x4(hi.val[1])};
		}
	}
}
#endif

} // namespace detail

/// @brief The bilinear read of @p t at phase @p x and frame position @p y in [0, 1].
/// @details The sample index is x's top `bits` bits and its fraction the rest, as read_band; the frame is
/// `min(trunc(y · (F′ − 1)), F′ − 2)` and its fraction the rest. Row offsets are f32 products, converted.
template <Layout L, Gather G, class V>
[[nodiscard]] [[gnu::always_inline]] inline V read_bilinear(const View& t, const BandT<V>& band, U32Of<V> x, V y) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using P = U32Of<V>;
	const P n = x >> (P{uint32_t{32}} - band.bits);
	const V tx = to_unit(x << band.bits);
	const f32 top = static_cast<f32>(stored_frames(t.frames) - 1);
	const V fy = y * V{top};
	const V jf = detail::lower(trunc_nonnegative(fy), V{top - 1.f});
	const V ty = fy - jf;
	const P rb = detail::to_u32(band.row_bytes);
	detail::CellOffsets<P> o{.at = band.offset_bytes, .d01 = P{uint32_t{2}}, .d10 = rb, .d11 = rb + P{uint32_t{2}}};
	if constexpr (L == Layout::TILES) {
		const P j = detail::to_u32(jf);
		const P tile_row = j >> 2;
		const P jr = j - (tile_row << 2);
		const P nt = n >> 2;
		const P nr = n - (nt << 2);
		o.at = o.at + detail::to_u32(trunc_nonnegative(jf * V{0.25f}) * band.row_bytes) + (nt << 5) + (jr << 3)
		       + (nr << 1);
		o.d01 = detail::below_or(nr, 3U, P{uint32_t{2}}, P{uint32_t{26}});
		o.d10 = detail::below_or(jr, 3U, P{uint32_t{8}}, rb - P{uint32_t{24}});
		o.d11 = o.d01 + o.d10;
	}
	else {
		constexpr int kShift = std::countr_zero(entry_bytes(L));
		o.at = o.at + detail::to_u32(jf * band.row_bytes) + (n << kShift);
	}
	detail::Cell<V> c;
#ifdef __ARM_NEON
	if constexpr (G == Gather::LANES && std::same_as<V, Pack<f32, 4>>) {
		c = detail::load_lanes<L>(t.base, o);
	}
	else {
		c = detail::load_staged<L, V>(t.base, o);
	}
#else
	c = detail::load_staged<L, V>(t.base, o);
#endif
	const V a = mul_add(c.s00, tx, c.s01 - c.s00);
	const V b = mul_add(c.s10, tx, c.s11 - c.s10);
	return mul_add(a, ty, b - a);
}

} // namespace deluge::dsp::fp::wt_probe
