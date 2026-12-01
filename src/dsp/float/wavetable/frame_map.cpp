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

void frame_map(uint32_t in_frames, uint32_t out_frames, f32 cutoff_cycles, std::span<f32> weights) {
	assert(in_frames >= 2 && out_frames >= 2);
	assert(weights.size() >= static_cast<std::size_t>(in_frames) * out_frames);
	const auto cutoff = static_cast<double>(cutoff_cycles);
	const uint32_t rank = frame_rank(in_frames, cutoff_cycles);
	const uint32_t span_in = in_frames - 1;
	const uint32_t span_out = out_frames - 1;
	for (uint32_t r = 0; r < out_frames; ++r) {
		for (uint32_t j = 0; j < in_frames; ++j) {
			double sum = 0.0;
			for (uint32_t k = 0; k < rank; ++k) {
				sum += gain(k, in_frames, cutoff) * grid_cos(k, r, span_out) * grid_cos(k, j, span_in);
			}
			const double w_j = (j == 0 || j == span_in) ? 0.5 : 1.0;
			weights[(static_cast<std::size_t>(r) * in_frames) + j] = static_cast<f32>((2.0 / span_in) * w_j * sum);
		}
	}
}

void apply_frame_map(std::span<const f32> weights, uint32_t in_frames, uint32_t out_frames, std::span<const f32> in,
                     std::span<f32> out, std::size_t in_stride, std::size_t out_stride, std::size_t count) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using V = Argon<float>;
	const std::size_t whole = count & ~std::size_t{3};
	for (uint32_t r = 0; r < out_frames; ++r) {
		f32* row = out.data() + (r * out_stride);
		for (std::size_t x = 0; x < count; ++x) {
			row[x] = 0.f;
		}
		for (uint32_t j = 0; j < in_frames; ++j) {
			const f32 w = weights[(static_cast<std::size_t>(r) * in_frames) + j];
			if (w == 0.f) {
				continue;
			}
			const f32* src = in.data() + (j * in_stride);
			const V wv{w};
			for (std::size_t x = 0; x < whole; x += 4) {
				V::Load(row + x).Add(V::Load(src + x).Multiply(wv)).StoreTo(row + x);
			}
			for (std::size_t x = whole; x < count; ++x) {
				row[x] = row[x] + (src[x] * w);
			}
		}
	}
}

} // namespace deluge::dsp::fp::wavetable
