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

#include "dsp/float/wavetable/frame_map.h"

#include <algorithm>
#include <argon.hpp>
#include <cassert>
#include <cmath>
#include <numbers>

namespace deluge::dsp::fp::wavetable {

namespace {

/// @brief g(k) · c_k for DCT-I index @p k of @p in frames under @p cutoff.
[[nodiscard]] double gain(uint32_t k, uint32_t in, double cutoff) {
	const double c_k = (k == 0 || k == in - 1) ? 0.5 : 1.0;
	if (cutoff >= (in - 1) / 2.0) {
		return c_k;
	}
	const double f = k / 2.0;
	if (f <= 0.75 * cutoff) {
		return c_k;
	}
	if (f >= cutoff) {
		return 0.0;
	}
	return c_k * 0.5 * (1.0 + std::cos(std::numbers::pi * (f - (0.75 * cutoff)) / (0.25 * cutoff)));
}

/// @brief cos(πkj/@p span), the angle reduced to (k·j) mod 2·span first.
[[nodiscard]] double grid_cos(uint32_t k, uint32_t j, uint32_t span) {
	const uint64_t m = (static_cast<uint64_t>(k) * j) % (2 * static_cast<uint64_t>(span));
	return std::cos(std::numbers::pi * static_cast<double>(m) / static_cast<double>(span));
}

} // namespace

uint32_t frame_rank(uint32_t in_frames, f32 cutoff_cycles) {
	const auto cutoff = static_cast<double>(cutoff_cycles);
	if (cutoff >= (in_frames - 1) / 2.0) {
		return in_frames;
	}
	return std::min(in_frames, static_cast<uint32_t>(std::ceil(2.0 * cutoff)));
}

void frame_factors(uint32_t in_frames, uint32_t out_frames, f32 cutoff_cycles, std::span<f32> analysis,
                   std::span<f32> synthesis) {
	assert(in_frames >= 2 && out_frames >= 2);
	const uint32_t rank = frame_rank(in_frames, cutoff_cycles);
	assert(analysis.size() >= static_cast<std::size_t>(rank) * in_frames);
	assert(synthesis.size() >= static_cast<std::size_t>(out_frames) * rank);
	const auto cutoff = static_cast<double>(cutoff_cycles);
	const uint32_t span_in = in_frames - 1;
	const uint32_t span_out = out_frames - 1;
	for (uint32_t k = 0; k < rank; ++k) {
		for (uint32_t j = 0; j < in_frames; ++j) {
			const double w_j = (j == 0 || j == span_in) ? 0.5 : 1.0;
			analysis[(static_cast<std::size_t>(k) * in_frames) + j] = static_cast<f32>(w_j * grid_cos(k, j, span_in));
		}
	}
	for (uint32_t k = 0; k < rank; ++k) {
		const double scale = (2.0 / span_in) * gain(k, in_frames, cutoff);
		for (uint32_t r = 0; r < out_frames; ++r) {
			synthesis[(static_cast<std::size_t>(r) * rank) + k] = static_cast<f32>(scale * grid_cos(k, r, span_out));
		}
	}
}

namespace {

/// @brief Columns of a matrix in memory: row i at `base + i · stride`.
struct Columns {
	const f32* base;
	std::size_t stride;
};

/// @brief Columns written: row i at `base + i · stride`.
struct OutColumns {
	f32* base;
	std::size_t stride;
};

using Lanes = Argon<float>;

/// @brief A whole block's four accumulators.
struct Accumulators {
	Lanes a0;
	Lanes a1;
	Lanes a2;
	Lanes a3;
};

/// @brief Adds lane @p L of @p w times the 16 floats at @p in to @p acc.
template <int L>
[[gnu::always_inline]] inline void multiply_add_lane(Accumulators& acc, const f32* in, Lanes& w) {
	acc.a0 = acc.a0.MultiplyAdd(Lanes::Load(in), w.GetLane<L>());
	acc.a1 = acc.a1.MultiplyAdd(Lanes::Load(in + 4), w.GetLane<L>());
	acc.a2 = acc.a2.MultiplyAdd(Lanes::Load(in + 8), w.GetLane<L>());
	acc.a3 = acc.a3.MultiplyAdd(Lanes::Load(in + 12), w.GetLane<L>());
}

/// @brief `dst[i][x] = Σ_j matrix[i][j] · src[j][x]` for i < @p rows and x < @p width (≤ kFrameBlock), @p matrix
/// row-major `rows × inner`: a whole block in four accumulators, a partial one in scalar.
void block_product(const f32* matrix, uint32_t rows, uint32_t inner, Columns src, OutColumns dst, std::size_t width) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	for (uint32_t i = 0; i < rows; ++i) {
		const f32* m = matrix + (static_cast<std::size_t>(i) * inner);
		f32* out = dst.base + (i * dst.stride);
		if (width == kFrameBlock) {
			Accumulators acc{.a0 = Lanes{0.f}, .a1 = Lanes{0.f}, .a2 = Lanes{0.f}, .a3 = Lanes{0.f}};
			uint32_t j = 0;
			// Four weights a load, each multiplied by lane (vmla.f32 q, q, d[x]).
			for (; j + 4 <= inner; j += 4) {
				Lanes w = Lanes::Load(m + j);
				multiply_add_lane<0>(acc, src.base + (j * src.stride), w);
				multiply_add_lane<1>(acc, src.base + ((j + 1) * src.stride), w);
				multiply_add_lane<2>(acc, src.base + ((j + 2) * src.stride), w);
				multiply_add_lane<3>(acc, src.base + ((j + 3) * src.stride), w);
			}
			for (; j < inner; ++j) {
				const f32* in = src.base + (j * src.stride);
				const f32 w = m[j];
				acc.a0 = acc.a0.MultiplyAdd(Lanes::Load(in), w);
				acc.a1 = acc.a1.MultiplyAdd(Lanes::Load(in + 4), w);
				acc.a2 = acc.a2.MultiplyAdd(Lanes::Load(in + 8), w);
				acc.a3 = acc.a3.MultiplyAdd(Lanes::Load(in + 12), w);
			}
			acc.a0.StoreTo(out);
			acc.a1.StoreTo(out + 4);
			acc.a2.StoreTo(out + 8);
			acc.a3.StoreTo(out + 12);
			continue;
		}
		std::fill_n(out, width, 0.f);
		for (uint32_t j = 0; j < inner; ++j) {
			const f32* in = src.base + (j * src.stride);
			for (std::size_t x = 0; x < width; ++x) {
				out[x] = out[x] + (m[j] * in[x]);
			}
		}
	}
}

} // namespace

void apply_frame_factors(std::span<const f32> analysis, std::span<const f32> synthesis, uint32_t rank,
                         uint32_t in_frames, uint32_t out_frames, std::span<const f32> in, std::span<f32> out,
                         std::size_t in_stride, std::size_t out_stride, std::size_t count, std::span<f32> block) {
	assert(analysis.size() >= static_cast<std::size_t>(rank) * in_frames);
	assert(synthesis.size() >= static_cast<std::size_t>(out_frames) * rank);
	assert(block.size() >= frame_block_floats(rank, in_frames));
	f32* coefficients = block.data();                                           // rank × kFrameBlock
	f32* panel = coefficients + (static_cast<std::size_t>(rank) * kFrameBlock); // in_frames × kFrameBlock
	// Per column block: its source columns are copied once into a contiguous panel (frames a power-of-two stride
	// apart share a few cache sets, so read in place they would miss on every pass), stage 1 makes the rank
	// coefficients Σ_j A[k][j] · in[j] from the panel in L1, and stage 2 stores each output once.
	for (std::size_t x0 = 0; x0 < count; x0 += kFrameBlock) {
		const std::size_t width = std::min(kFrameBlock, count - x0);
		for (uint32_t j = 0; j < in_frames; ++j) {
			std::copy_n(in.data() + (j * in_stride) + x0, width, panel + (static_cast<std::size_t>(j) * kFrameBlock));
		}
		block_product(analysis.data(), rank, in_frames, {.base = panel, .stride = kFrameBlock},
		              {.base = coefficients, .stride = kFrameBlock}, width);
		block_product(synthesis.data(), out_frames, rank, {.base = coefficients, .stride = kFrameBlock},
		              {.base = out.data() + x0, .stride = out_stride}, width);
	}
}

} // namespace deluge::dsp::fp::wavetable
