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

#include <argon.hpp>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <numbers>

namespace deluge::dsp::fp::wavetable {

namespace {

constexpr uint32_t kMaxSquare = 256; // the largest in = out map: a table's frames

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

/// @brief Σ_k gain(k) · cos(πk·a) · cos(πk·b) over k < @p in, by two Chebyshev recurrences.
[[nodiscard]] double kernel_pair(uint32_t in, double cutoff, double a, double b) {
	const double ca = std::cos(std::numbers::pi * a);
	const double cb = std::cos(std::numbers::pi * b);
	double a0 = 1.0;
	double a1 = ca;
	double b0 = 1.0;
	double b1 = cb;
	double sum = gain(0, in, cutoff);
	for (uint32_t k = 1; k < in; ++k) {
		sum += gain(k, in, cutoff) * a1 * b1;
		const double a2 = (2.0 * ca * a1) - a0;
		const double b2 = (2.0 * cb * b1) - b0;
		a0 = a1;
		a1 = a2;
		b0 = b1;
		b1 = b2;
	}
	return sum;
}

} // namespace

void frame_map(uint32_t in_frames, uint32_t out_frames, f32 cutoff_cycles, std::span<f32> weights) {
	assert(in_frames >= 2 && out_frames >= 2);
	assert(weights.size() >= static_cast<std::size_t>(in_frames) * out_frames);
	const auto cutoff = static_cast<double>(cutoff_cycles);
	const double span_in = in_frames - 1.0;
	const auto end_weight = [in_frames](uint32_t j) { return (j == 0 || j == in_frames - 1) ? 0.5 : 1.0; };
	if (in_frames == out_frames) {
		// On one grid, cos(πkj/n) cos(πkj′/n) = ½[cos(πk(j − j′)/n) + cos(πk(j + j′)/n)]: a kernel of the integer j ±
		// j′.
		assert(in_frames <= kMaxSquare);
		std::array<double, (2 * kMaxSquare) - 1> kernel{};
		const uint32_t points = (2 * in_frames) - 1;
		for (uint32_t m = 0; m < points; ++m) {
			kernel[m] = kernel_pair(in_frames, cutoff, m / span_in, 0.0);
		}
		for (uint32_t r = 0; r < out_frames; ++r) {
			for (uint32_t j = 0; j < in_frames; ++j) {
				const double k =
				    0.5 * (kernel[std::abs(static_cast<int32_t>(j) - static_cast<int32_t>(r))] + kernel[j + r]);
				weights[(static_cast<std::size_t>(r) * in_frames) + j] =
				    static_cast<f32>((2.0 / span_in) * end_weight(j) * k);
			}
		}
		return;
	}
	const double span_out = out_frames - 1.0;
	for (uint32_t r = 0; r < out_frames; ++r) {
		for (uint32_t j = 0; j < in_frames; ++j) {
			const double k = kernel_pair(in_frames, cutoff, j / span_in, r / span_out);
			weights[(static_cast<std::size_t>(r) * in_frames) + j] =
			    static_cast<f32>((2.0 / span_in) * end_weight(j) * k);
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
