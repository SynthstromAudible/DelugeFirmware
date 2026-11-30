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
#include "dsp/float/math/sine.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/u32_pack.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>

#include <argon.hpp>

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
	STAGED, ///< Argon's gathers with 32-bit offsets (LoadGatherOffsetBytes[Widen]) at the layout's entry width: on NEON
	        ///< a scalar load per lane, assembled into the vector; scalar loads for one lane.
	LANES,  ///< Argon lane loads (vld1/vld2/vld4 .16 to a lane) from each lane's address; Pack<f32, 4> only.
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

/// @brief The int16 at @p p, which is 2-byte aligned (one ldrsh: a memcpy from a byte pointer would be two byte loads
/// under the device's -mno-unaligned-access).
[[nodiscard]] [[gnu::always_inline]] inline int32_t load16(const std::byte* p) {
	return *static_cast<const int16_t*>(__builtin_assume_aligned(p, 2));
}

/// @brief The two int16 of the 4-byte-aligned entry at @p p (one ldr), first and second.
[[nodiscard]] [[gnu::always_inline]] inline std::pair<int32_t, int32_t> load16x2(const std::byte* p) {
	const uint32_t w = *static_cast<const uint32_t*>(__builtin_assume_aligned(p, 4));
	return {static_cast<int16_t>(w & 0xFFFFU), static_cast<int16_t>(w >> 16)};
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

/// @brief The cell's samples by scalar loads per lane at each layout's entry width (16 bits, or 32 for a pair or
/// half a quad), staged through arrays.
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
		if constexpr (L == Layout::FRAME_MAJOR) {
			a00[i] = load16(p);
			a01[i] = load16(p + 2);
			a10[i] = load16(q);
			a11[i] = load16(q + 2);
		}
		else if constexpr (L == Layout::PHASE_PAIRS) {
			std::tie(a00[i], a01[i]) = load16x2(p);
			std::tie(a10[i], a11[i]) = load16x2(q);
		}
		else if constexpr (L == Layout::FRAME_PAIRS) {
			std::tie(a00[i], a10[i]) = load16x2(p);
			std::tie(a01[i], a11[i]) = load16x2(p + 4);
		}
		else if constexpr (L == Layout::QUADS) {
			std::tie(a00[i], a01[i]) = load16x2(p);
			std::tie(a10[i], a11[i]) = load16x2(p + 4);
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

/// @brief Four int16 samples, one per lane at a byte offset from @p base, as Q15 f32: Argon's widening gather with
/// 32-bit offsets (on NEON a scalar load per lane, assembled into the vector; on MVE vldrh), then the fixed-point
/// convert.
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, 4> gather_q15(const std::byte* base, U32Pack<4> offsets) {
	const Argon<uint32_t> offs{std::bit_cast<Argon<uint32_t>::vector_type>(offsets.v)};
	const Argon<int32_t> v =
	    Argon<int32_t>::LoadGatherOffsetBytesWiden<int16_t>(reinterpret_cast<const int16_t*>(base), offs);
	return Pack<f32, 4>{std::bit_cast<dsp::detail::F32Lanes<4>>(v.ConvertTo<float, 15>().vec())};
}

/// @brief Four 32-bit entries holding two int16 each, one per lane at a byte offset from @p base: a 32-bit gather,
/// then each half as Q15 f32. The first int16 (the low half) is shifted to the top and converted with 31
/// fraction bits; the second is shifted down and converted with 15. Both exact.
[[nodiscard]] [[gnu::always_inline]] inline std::pair<Pack<f32, 4>, Pack<f32, 4>> gather_pair_q15(const std::byte* base,
                                                                                                  U32Pack<4> offsets) {
	// Argon's LoadGatherOffsetBytes would do; its NEON path steps the lanes with utility::constexpr_for, which the
	// app's -fno-inline-functions leaves an out-of-line call. This is its widening gather's NEON shape, which inlines.
	std::array<int32_t, 4> words{};
	for (std::size_t i = 0; i < 4; ++i) {
		words[i] = *static_cast<const int32_t*>(__builtin_assume_aligned(base + offsets.get(i), 4));
	}
	const Argon<int32_t> w = Argon<int32_t>::Load(words.data());
	const auto as_pack = [](Argon<float> f) __attribute__((always_inline)) {
		return Pack<f32, 4>{std::bit_cast<dsp::detail::F32Lanes<4>>(f.vec())};
	};
	return {as_pack((w << 16).ConvertTo<float, 31>()), as_pack((w >> 16).ConvertTo<float, 15>())};
}

/// @brief The cell's samples over four lanes by Argon's gathers (Gather::STAGED), at each layout's entry width:
/// a widening 16-bit gather per sample (FRAME_MAJOR, TILES), or a 32-bit gather per pair (PHASE_PAIRS, FRAME_PAIRS,
/// and QUADS' two halves).
template <Layout L>
[[nodiscard]] [[gnu::always_inline]] inline Cell<Pack<f32, 4>> load_staged_x4(const std::byte* base,
                                                                              const CellOffsets<U32Pack<4>>& o) {
	using P = U32Pack<4>;
	if constexpr (L == Layout::FRAME_MAJOR || L == Layout::TILES) {
		const P d11 = L == Layout::TILES ? o.d11 : o.d10 + P{uint32_t{2}};
		return {.s00 = gather_q15(base, o.at),
		        .s01 = gather_q15(base, o.at + o.d01),
		        .s10 = gather_q15(base, o.at + o.d10),
		        .s11 = gather_q15(base, o.at + d11)};
	}
	else if constexpr (L == Layout::PHASE_PAIRS) {
		const auto [s00, s01] = gather_pair_q15(base, o.at);
		const auto [s10, s11] = gather_pair_q15(base, o.at + o.d10);
		return {.s00 = s00, .s01 = s01, .s10 = s10, .s11 = s11};
	}
	else if constexpr (L == Layout::FRAME_PAIRS) {
		const auto [s00, s10] = gather_pair_q15(base, o.at);
		const auto [s01, s11] = gather_pair_q15(base, o.at + P{uint32_t{4}});
		return {.s00 = s00, .s01 = s01, .s10 = s10, .s11 = s11};
	}
	else {
		const auto [s00, s01] = gather_pair_q15(base, o.at);
		const auto [s10, s11] = gather_pair_q15(base, o.at + P{uint32_t{4}});
		return {.s00 = s00, .s01 = s01, .s10 = s10, .s11 = s11};
	}
}

/// @brief Four int16 lanes as Q15 f32: each zipped into the top half of an int32 lane (a lane move, not a widening
/// arithmetic op), then the fixed-point convert with 31 fraction bits. s · 2^16 · 2^−31 = s · 2^−15, exactly.
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, 4> q15x4(ArgonHalf<int16_t> v) {
	const std::array<ArgonHalf<int16_t>, 2> z = ArgonHalf<int16_t>{int16_t{0}}.ZipWith(v);
	const Argon<int32_t> top = Argon<int16_t>::Combine(z[0], z[1]).As<int32_t>();
	return Pack<f32, 4>{std::bit_cast<dsp::detail::F32Lanes<4>>(top.ConvertTo<float, 31>().vec())};
}

/// @brief The cell's samples by Argon lane loads (vld1/vld2/vld4 .16 to a lane), four lanes. Argon's whole-vector
/// gathers take offsets at the data's width (u16 for int16), too narrow for a table of megabytes, so each lane loads
/// from its own pointer.
template <Layout L>
[[nodiscard]] [[gnu::always_inline]] inline Cell<Pack<f32, 4>> load_lanes(const std::byte* base,
                                                                          const CellOffsets<U32Pack<4>>& o) {
	using H = ArgonHalf<int16_t>;
	const auto at = [&](std::size_t i, uint32_t d) __attribute__((always_inline)) {
		return reinterpret_cast<const int16_t*>(base + o.at.get(i) + d);
	};
	const auto each_lane = [](auto&& load) __attribute__((always_inline)) {
		[&]<std::size_t... I>(std::index_sequence<I...>) __attribute__((always_inline)) {
			(load(std::integral_constant<std::size_t, I>{}), ...);
		}(std::make_index_sequence<4>{});
	};
	if constexpr (L == Layout::QUADS) {
		std::array<H, 4> c{H{int16_t{0}}, H{int16_t{0}}, H{int16_t{0}}, H{int16_t{0}}};
		each_lane([&](auto i) __attribute__((always_inline)) {
			c = H::template LoadToLaneInterleaved<i.value, 4>(c, at(i.value, 0));
		});
		return {.s00 = q15x4(c[0]), .s01 = q15x4(c[1]), .s10 = q15x4(c[2]), .s11 = q15x4(c[3])};
	}
	else if constexpr (L == Layout::TILES) {
		H s00{int16_t{0}};
		H s01{int16_t{0}};
		H s10{int16_t{0}};
		H s11{int16_t{0}};
		each_lane([&](auto i) __attribute__((always_inline)) {
			constexpr std::size_t kI = decltype(i)::value;
			s00 = s00.template LoadToLane<kI>(at(kI, 0));
			s01 = s01.template LoadToLane<kI>(at(kI, o.d01.get(kI)));
			s10 = s10.template LoadToLane<kI>(at(kI, o.d10.get(kI)));
			s11 = s11.template LoadToLane<kI>(at(kI, o.d11.get(kI)));
		});
		return {.s00 = q15x4(s00), .s01 = q15x4(s01), .s10 = q15x4(s10), .s11 = q15x4(s11)};
	}
	else {
		// Two adjacent int16 per load: (s00, s01) and (s10, s11), or for FRAME_PAIRS (s00, s10) and (s01, s11).
		std::array<H, 2> lo{H{int16_t{0}}, H{int16_t{0}}};
		std::array<H, 2> hi{H{int16_t{0}}, H{int16_t{0}}};
		each_lane([&](auto i) __attribute__((always_inline)) {
			constexpr std::size_t kI = decltype(i)::value;
			const uint32_t second = L == Layout::FRAME_PAIRS ? 4U : o.d10.get(kI);
			lo = H::template LoadToLaneInterleaved<kI, 2>(lo, at(kI, 0));
			hi = H::template LoadToLaneInterleaved<kI, 2>(hi, at(kI, second));
		});
		if constexpr (L == Layout::FRAME_PAIRS) {
			return {.s00 = q15x4(lo[0]), .s01 = q15x4(hi[0]), .s10 = q15x4(lo[1]), .s11 = q15x4(hi[1])};
		}
		else {
			return {.s00 = q15x4(lo[0]), .s01 = q15x4(lo[1]), .s10 = q15x4(hi[0]), .s11 = q15x4(hi[1])};
		}
	}
}

} // namespace detail

/// @brief @p y reflected into [0, 1], for y in [−1, 2]: min(|y|, 2 − |y|). Exact everywhere (2 − |y| by Sterbenz on
/// [1, 2]), so y in [0, 1] comes back bit for bit and a rotated read at θ = 0 is the flat read.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V mirror_unit(V y) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V a = abs(y);
	return detail::lower(a, V{2.f} - a);
}

namespace detail {

/// @brief Where a read lands: the cell's byte offsets and the fractions within it.
template <class V>
struct Located {
	CellOffsets<U32Of<V>> o; ///< The cell's samples.
	V tx;                    ///< The fraction along the phase.
	V ty;                    ///< The fraction toward the next frame.
};

/// @brief The cell of @p t at phase @p x and frame position @p y in [0, 1], per lane.
/// @details The sample index is x's top `bits` bits and its fraction the rest, as read_band; the frame is
/// `min(trunc(y · (F′ − 1)), F′ − 2)` and its fraction the rest. Row offsets are f32 products, converted.
template <Layout L, class V>
[[nodiscard]] [[gnu::always_inline]] inline Located<V> locate(const View& t, const BandT<V>& band, U32Of<V> x, V y) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using P = U32Of<V>;
	const P n = x >> (P{uint32_t{32}} - band.bits);
	const f32 top = static_cast<f32>(stored_frames(t.frames) - 1);
	const V fy = y * V{top};
	const V jf = lower(trunc_nonnegative(fy), V{top - 1.f});
	const P rb = to_u32(band.row_bytes);
	CellOffsets<P> o{.at = band.offset_bytes, .d01 = P{uint32_t{2}}, .d10 = rb, .d11 = rb + P{uint32_t{2}}};
	if constexpr (L == Layout::TILES) {
		const P j = to_u32(jf);
		const P tile_row = j >> 2;
		const P jr = j - (tile_row << 2);
		const P nt = n >> 2;
		const P nr = n - (nt << 2);
		o.at = o.at + to_u32(trunc_nonnegative(jf * V{0.25f}) * band.row_bytes) + (nt << 5) + (jr << 3) + (nr << 1);
		o.d01 = below_or(nr, 3U, P{uint32_t{2}}, P{uint32_t{26}});
		o.d10 = below_or(jr, 3U, P{uint32_t{8}}, rb - P{uint32_t{24}});
		o.d11 = o.d01 + o.d10;
	}
	else {
		constexpr int kShift = std::countr_zero(entry_bytes(L));
		o.at = o.at + to_u32(jf * band.row_bytes) + (n << kShift);
	}
	return {.o = o, .tx = to_unit(x << band.bits), .ty = fy - jf};
}

} // namespace detail

/// @brief The bilinear read of @p t at phase @p x and frame position @p y in [0, 1] (detail::locate's rule).
template <Layout L, Gather G, class V>
[[nodiscard]] [[gnu::always_inline]] inline V read_bilinear(const View& t, const BandT<V>& band, U32Of<V> x, V y) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const detail::Located<V> at = detail::locate<L, V>(t, band, x, y);
	detail::Cell<V> c;
	if constexpr (G == Gather::LANES && std::same_as<V, Pack<f32, 4>>) {
		c = detail::load_lanes<L>(t.base, at.o);
	}
	else if constexpr (std::same_as<V, Pack<f32, 4>>) {
		c = detail::load_staged_x4<L>(t.base, at.o);
	}
	else {
		c = detail::load_staged<L, V>(t.base, at.o);
	}
	const V a = mul_add(c.s00, at.tx, c.s01 - c.s00);
	const V b = mul_add(c.s10, at.tx, c.s11 - c.s10);
	return mul_add(a, at.ty, b - a);
}

/// @brief A render's block values over V: one pitch, band, position and angle per lane.
template <class V>
struct BlockT {
	U32Of<V> inc{uint32_t{0}}; ///< The phase increment.
	BandT<V> band{};           ///< The band read.
	V position{0.f};           ///< The frame position in [0, 1].
	V cos_minus_1{0.f};        ///< cos θ − 1: exactly 0 at θ = 0, so the rotated x is then the phase.
	V sin{0.f};                ///< sin θ.
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields =
	    std::tuple{&BlockT::inc, &BlockT::band, &BlockT::position, &BlockT::cos_minus_1, &BlockT::sin};
};

/// @brief A render's carried state over V.
template <class V>
struct StateT {
	U32Of<V> phase{uint32_t{0}}; ///< The phasor.
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields = std::tuple{&StateT::phase};
};

/// @brief One lane's block values: @p frequency (f0/fs) at @p position and @p angle_degrees, the band chosen by
/// `saw_band_for(frequency · (|cos θ| + |sin θ|))` (the design's band rule for rotation).
[[nodiscard]] inline BlockT<f32> block_of(const View& t, f32 frequency, f32 position, f32 angle_degrees) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32 turn = angle_degrees / 360.f;
	const f32 s = sine_unit(turn);
	const f32 c = sine_unit(turn + 0.25f);
	const f32 half = sine_unit(turn * 0.5f);
	const std::size_t band = saw_band_for(frequency * (std::fabs(c) + std::fabs(s)));
	return {.inc = increment_of(frequency),
	        .band = band_of(t, band),
	        .position = position,
	        .cos_minus_1 = -2.f * (half * half),
	        .sin = s};
}

/// @brief The flat read (WAVETABLE): per sample, the phase steps, then the read at (phase, position).
template <Layout L, Gather G, class V>
void render_flat(const View& t, const BlockT<V>& c, StateT<V>& st, std::span<V> out) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	for (V& o : out) {
		st.phase = st.phase + c.inc;
		o = read_bilinear<L, G, V>(t, c.band, st.phase, c.position);
	}
}

/// @brief The rotated read (WAVETABLE_2D): per sample, the phase steps, then u = phase − ½,
/// x = phase + phase_of(u · (cos θ − 1)), y = mirror(position + u · sin θ), and the read at (x, y).
/// @tparam kPrefetch Whether each sample also prefetches every lane's cell eight samples ahead: its first entry, and
/// its second row where that is another entry.
template <Layout L, Gather G, bool kPrefetch, class V>
void render_rotated(const View& t, const BlockT<V>& c, StateT<V>& st, std::span<V> out) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using P = U32Of<V>;
	const auto at = [&c](P p) __attribute__((always_inline)) {
		const V u = to_unit(p) - V{0.5f};
		return std::pair{p + phase_of(u * c.cos_minus_1), mirror_unit(mul_add(c.position, u, c.sin))};
	};
	const P ahead = c.inc << 3;
	for (V& o : out) {
		st.phase = st.phase + c.inc;
		const auto [x, y] = at(st.phase);
		if constexpr (kPrefetch) {
			const auto [x8, y8] = at(st.phase + ahead);
			const detail::Located<V> next = detail::locate<L, V>(t, c.band, x8, y8);
			for (std::size_t i = 0; i < kLanesOf<V>; ++i) {
				__builtin_prefetch(t.base + detail::lane_of(next.o.at, i));
				if constexpr (L == Layout::FRAME_MAJOR || L == Layout::PHASE_PAIRS || L == Layout::TILES) {
					// The cell's second row: another line (FRAME_MAJOR, PHASE_PAIRS; TILES at a tile row's edge).
					__builtin_prefetch(t.base + detail::lane_of(next.o.at + next.o.d10, i));
				}
			}
		}
		o = read_bilinear<L, G, V>(t, c.band, x, y);
	}
}

} // namespace deluge::dsp::fp::wt_probe
