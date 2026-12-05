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
#include "dsp/float/wavetable/table.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>

#include <argon.hpp>

/// @file
/// @brief The flat wavetable read (the wavetable design §2.2, T0's choice in §2.3): a frame-major int16 table read
/// bilinearly at a phase and a frame position, one voice with scalar loads or four with `vld2.16` lane loads, each
/// int16 widened to Q15 f32 by a zip and the fixed-point convert.
namespace deluge::dsp::fp::wavetable {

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

/// @brief A bilinear cell's four samples, as Q15 f32.
template <class V>
struct Cell {
	V s00; ///< Frame j, sample n.
	V s01; ///< Frame j, sample n + 1.
	V s10; ///< Frame j + 1, sample n.
	V s11; ///< Frame j + 1, sample n + 1.
};

/// @brief The int16 at @p p, which is 2-byte aligned (one ldrsh: a memcpy from a byte pointer would be two byte loads
/// under the device's -mno-unaligned-access).
[[nodiscard]] [[gnu::always_inline]] inline f32 load_q15(const std::byte* p) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return static_cast<f32>(*static_cast<const int16_t*>(__builtin_assume_aligned(p, 2))) * 0x1p-15f;
}

/// @brief One voice's cell at byte @p at: four scalar loads (a voice has no lane form).
[[nodiscard]] [[gnu::always_inline]] inline Cell<f32> load_cell(const std::byte* base, uint32_t at, uint32_t row) {
	const std::byte* p = base + at;
	return {.s00 = load_q15(p), .s01 = load_q15(p + 2), .s10 = load_q15(p + row), .s11 = load_q15(p + row + 2)};
}

/// @brief Four int16 lanes as Q15 f32: each zipped into the top half of an int32 lane (a lane move, not a widening
/// arithmetic op), then the fixed-point convert with 31 fraction bits. s · 2^16 · 2^−31 = s · 2^−15, exactly.
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, 4> q15x4(ArgonHalf<int16_t> v) {
	const std::array<ArgonHalf<int16_t>, 2> z = ArgonHalf<int16_t>{int16_t{0}}.ZipWith(v);
	const Argon<int32_t> top = Argon<int16_t>::Combine(z[0], z[1]).As<int32_t>();
	return Pack<f32, 4>{std::bit_cast<dsp::detail::F32Lanes<4>>(top.ConvertTo<float, 31>().vec())};
}

/// @brief Four voices' cells at bytes @p at: per lane, two `vld2.16` to the lane (a sample and its neighbour each, in
/// frame j's row and frame j + 1's). Argon's whole-vector gathers take offsets at the data's width (u16 for int16),
/// too narrow for a table of megabytes, so each lane loads from its own pointer.
[[nodiscard]] [[gnu::always_inline]] inline Cell<Pack<f32, 4>> load_cell(const std::byte* base, U32Pack<4> at,
                                                                         U32Pack<4> row) {
	using H = ArgonHalf<int16_t>;
	std::array<H, 2> lo{H{int16_t{0}}, H{int16_t{0}}};
	std::array<H, 2> hi{H{int16_t{0}}, H{int16_t{0}}};
	[&]<std::size_t... I>(std::index_sequence<I...>) __attribute__((always_inline)) {
		((lo = H::template LoadToLaneInterleaved<I, 2>(lo, reinterpret_cast<const int16_t*>(base + at.get(I))),
		  hi = H::template LoadToLaneInterleaved<I, 2>(
		      hi, reinterpret_cast<const int16_t*>(base + at.get(I) + row.get(I)))),
		 ...);
	}(std::make_index_sequence<4>{});
	return {.s00 = q15x4(lo[0]), .s01 = q15x4(lo[1]), .s10 = q15x4(hi[0]), .s11 = q15x4(hi[1])};
}

/// @brief Four voices' cells at bytes @p at (each lane's whole offset: band, frame row and sample), each frame row
/// @p row bytes apart: as load_cell, but the offsets leave NEON once, two lanes per transfer (a 64-bit half to two core
/// registers), and the strides are the core's already (a block's values, never moved out of a NEON register).
[[nodiscard]] [[gnu::always_inline]] inline Cell<Pack<f32, 4>> load_cell_at(const std::byte* base, U32Pack<4> at,
                                                                            const std::array<uint32_t, 4>& row) {
	using H = ArgonHalf<int16_t>;
	const auto halves = std::bit_cast<std::array<uint64_t, 2>>(at.v);
	const std::array<uint32_t, 4> off{static_cast<uint32_t>(halves[0]), static_cast<uint32_t>(halves[0] >> 32U),
	                                  static_cast<uint32_t>(halves[1]), static_cast<uint32_t>(halves[1] >> 32U)};
	std::array<H, 2> lo{H{int16_t{0}}, H{int16_t{0}}};
	std::array<H, 2> hi{H{int16_t{0}}, H{int16_t{0}}};
	[&]<std::size_t... I>(std::index_sequence<I...>) __attribute__((always_inline)) {
		((lo = H::template LoadToLaneInterleaved<I, 2>(lo, reinterpret_cast<const int16_t*>(base + off[I])),
		  hi = H::template LoadToLaneInterleaved<I, 2>(hi, reinterpret_cast<const int16_t*>(base + off[I] + row[I]))),
		 ...);
	}(std::make_index_sequence<4>{});
	return {.s00 = q15x4(lo[0]), .s01 = q15x4(lo[1]), .s10 = q15x4(hi[0]), .s11 = q15x4(hi[1])};
}

/// @brief A pack of other than four voices' cells: each lane's four scalar loads (no lane-load form is tuned for them).
template <std::size_t N>
requires(N != 4)
[[nodiscard]] [[gnu::always_inline]] inline Cell<Pack<f32, N>> load_cell(const std::byte* base, U32Pack<N> at,
                                                                         U32Pack<N> row) {
	Cell<Pack<f32, N>> c{};
	for (std::size_t l = 0; l < N; ++l) {
		const Cell<f32> one = load_cell(base, at.get(l), row.get(l));
		c.s00.set(l, one.s00);
		c.s01.set(l, one.s01);
		c.s10.set(l, one.s10);
		c.s11.set(l, one.s11);
	}
	return c;
}
} // namespace detail

/// @brief A frame position resolved to its rows: the lower frame's byte offset within the band and the fraction toward
/// the next.
template <class V>
struct Frame {
	U32Of<V> row_offset; ///< `j · row_bytes`, j = min(trunc(y · (stored − 1)), stored − 2).
	V ty;                ///< y · (stored − 1) − j.
};

/// @brief Frame position @p y in [0, 1] of a table of @p stored_frames, rows @p row_bytes apart (as f32: the offset is
/// an f32 product, converted, never an integer multiply).
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline Frame<V> frame_at(V row_bytes, uint32_t stored_frames, V y) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32 top = static_cast<f32>(stored_frames - 1);
	const V fy = y * V{top};
	const V jf = detail::lower(trunc_nonnegative(fy), V{top - 1.f});
	return {.row_offset = detail::to_u32(jf * row_bytes), .ty = fy - jf};
}

/// @brief The bilinear read at phase @p x of @p frame in the band at @p band_byte_offset bytes into the table at
/// @p base, rows @p row_bytes apart, unscaled (Q15 as f32). The sample index is x's top @p bits bits and its fraction
/// the rest, as read_band.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V read_cell(const std::byte* base, U32Of<V> band_byte_offset, U32Of<V> bits,
                                                        U32Of<V> row_bytes, const Frame<V>& frame, U32Of<V> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using P = U32Of<V>;
	const P n = x >> (P{uint32_t{32}} - bits);
	const P at = band_byte_offset + frame.row_offset + (n << 1);
	const detail::Cell<V> c = detail::load_cell(base, at, row_bytes);
	const V tx = to_unit(x << bits);
	const V a = mul_add(c.s00, tx, c.s01 - c.s00);
	const V b = mul_add(c.s10, tx, c.s11 - c.s10);
	return mul_add(a, frame.ty, b - a);
}

/// @brief Four voices' bilinear reads from their cells at bytes @p at (band + frame row + 2 · sample index, formed in
/// NEON by the caller), frame rows @p row bytes apart (held on the core), at phase fraction @p tx and frame fraction
/// @p ty: read_cell's arithmetic in read_cell's order, unscaled (Q15 as f32).
[[nodiscard]] [[gnu::always_inline]] inline Pack<f32, 4> read_cell_at(const std::byte* base, U32Pack<4> at,
                                                                      const std::array<uint32_t, 4>& row,
                                                                      Pack<f32, 4> tx, Pack<f32, 4> ty) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const detail::Cell<Pack<f32, 4>> c = detail::load_cell_at(base, at, row);
	const Pack<f32, 4> a = mul_add(c.s00, tx, c.s01 - c.s00);
	const Pack<f32, 4> b = mul_add(c.s10, tx, c.s11 - c.s10);
	return mul_add(a, ty, b - a);
}

/// @brief The bilinear read at phase @p x and frame position @p y in [0, 1] of the band at @p band_byte_offset bytes
/// into the table at @p base, unscaled (Q15 as f32): frame_at, then read_cell.
/// @pre y in [0, 1] (a negative y would wrap the row offset).
/// @tparam V f32 (scalar loads) or Pack<f32, 4> (lane loads); other packs load per lane.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V read_flat(const std::byte* base, U32Of<V> band_byte_offset, U32Of<V> bits,
                                                        V row_bytes, uint32_t stored_frames, U32Of<V> x, V y) {
	return read_cell<V>(base, band_byte_offset, bits, detail::to_u32(row_bytes),
	                    frame_at<V>(row_bytes, stored_frames, y), x);
}

/// @brief read_flat over @p t's band @p band, for one lane.
template <class V>
[[nodiscard]] inline V read_view(const View& t, std::size_t band, U32Of<V> x, V y) {
	return read_flat<V>(reinterpret_cast<const std::byte*>(t.samples),
	                    U32Of<V>{static_cast<uint32_t>(2 * band_offset(t.frames, band))}, U32Of<V>{band_bits(band)},
	                    V{static_cast<f32>(2 * row_samples(band))}, stored_frames(t.frames), x, y);
}

} // namespace deluge::dsp::fp::wavetable
