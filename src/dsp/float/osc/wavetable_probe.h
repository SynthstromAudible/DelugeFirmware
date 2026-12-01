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
#include "dsp/float/wavetable/read.h"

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
/// @brief The wavetable read the layout probe chose (T0 of the float warp wavetable design, §2.3; figures in
/// docs/dev/a9_dsp_performance.md, "Float wavetable"): a synthetic int16 band set stored frame-major, read bilinearly
/// with Argon lane loads by a flat loop (WAVETABLE) and a rotated loop (WAVETABLE_2D). The table build (T1) and the
/// read loops (T2, T3) replace it.
namespace deluge::dsp::fp::wt_probe {

/// @brief The frames a table of @p frames stores: a single cycle is stored twice, so a frame pair always exists.
[[nodiscard]] constexpr uint32_t stored_frames(uint32_t frames) {
	return std::max(frames, uint32_t{2});
}

/// @brief Bytes from one frame's row of @p band to the next: the band's samples and its guard (sample 0 again).
[[nodiscard]] constexpr std::size_t row_bytes(std::size_t band) {
	return (band_size(band) + 1) * sizeof(int16_t);
}

/// @brief Band @p band's bytes in a table of @p frames, rounded up to 16.
[[nodiscard]] constexpr std::size_t band_bytes(uint32_t frames, std::size_t band) {
	const std::size_t raw = stored_frames(frames) * row_bytes(band);
	return (raw + 15) & ~std::size_t{15};
}

/// @brief Band @p band's first byte in a table of @p frames.
[[nodiscard]] constexpr std::size_t band_offset_bytes(uint32_t frames, std::size_t band) {
	std::size_t at = 0;
	for (std::size_t b = 0; b < band; ++b) {
		at += band_bytes(frames, b);
	}
	return at;
}

/// @brief A whole table's bytes.
[[nodiscard]] constexpr std::size_t table_bytes(uint32_t frames) {
	return band_offset_bytes(frames, kSawBands);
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

/// @brief Writes a table of @p frames from probe_sample: per band, each stored frame's row (a single cycle twice).
/// @pre `out.size() >= table_bytes(frames)`.
inline void write_table(uint32_t frames, std::span<std::byte> out) {
	assert(out.size() >= table_bytes(frames));
	for (std::size_t band = 0; band < kSawBands; ++band) {
		const std::size_t base = band_offset_bytes(frames, band);
		std::memset(out.data() + base, 0, band_bytes(frames, band));
		for (uint32_t j = 0; j < stored_frames(frames); ++j) {
			for (std::size_t n = 0; n <= band_size(band); ++n) {
				const int16_t v = probe_sample(frames == 1 ? 0 : j, band, n);
				std::memcpy(out.data() + base + j * row_bytes(band) + n * sizeof(int16_t), &v, sizeof v);
			}
		}
	}
}

/// @brief A written table: its bytes and frame count.
struct View {
	const std::byte* base; ///< The table's first byte.
	uint32_t frames;       ///< The source's frames (a single cycle is stored twice).
};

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
	return {.offset_bytes = static_cast<uint32_t>(band_offset_bytes(t.frames, band)),
	        .bits = band_bits(band),
	        .row_bytes = static_cast<f32>(row_bytes(band))};
}

/// @brief @p y reflected into [0, 1], for y in [−1, 2]: min(|y|, 2 − |y|). Exact everywhere (2 − |y| by Sterbenz on
/// [1, 2]), so y in [0, 1] comes back bit for bit and a rotated read at θ = 0 is the flat read.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V mirror_unit(V y) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V a = abs(y);
	return wavetable::detail::lower(a, V{2.f} - a);
}

/// @brief The bilinear read of @p t at phase @p x and frame position @p y in [0, 1].
/// @details The sample index is x's top `bits` bits and its fraction the rest, as read_band; the frame is
/// `min(trunc(y · (F′ − 1)), F′ − 2)` and its fraction the rest. The row offset is an f32 product, converted.
/// @tparam V f32 (scalar loads) or Pack<f32, 4> (lane loads).
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V read_bilinear(const View& t, const BandT<V>& band, U32Of<V> x, V y) {
	return wavetable::read_flat<V>(t.base, band.offset_bytes, band.bits, band.row_bytes, stored_frames(t.frames), x, y);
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
template <class V>
void render_flat(const View& t, const BlockT<V>& c, StateT<V>& st, std::span<V> out) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	for (V& o : out) {
		st.phase = st.phase + c.inc;
		o = read_bilinear<V>(t, c.band, st.phase, c.position);
	}
}

/// @brief The rotated read (WAVETABLE_2D): per sample, the phase steps, then u = phase − ½,
/// x = phase + phase_of(u · (cos θ − 1)), y = mirror(position + u · sin θ), and the read at (x, y).
template <class V>
void render_rotated(const View& t, const BlockT<V>& c, StateT<V>& st, std::span<V> out) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	for (V& o : out) {
		st.phase = st.phase + c.inc;
		const V u = to_unit(st.phase) - V{0.5f};
		const U32Of<V> x = st.phase + phase_of(u * c.cos_minus_1);
		const V y = mirror_unit(mul_add(c.position, u, c.sin));
		o = read_bilinear<V>(t, c.band, x, y);
	}
}

} // namespace deluge::dsp::fp::wt_probe
