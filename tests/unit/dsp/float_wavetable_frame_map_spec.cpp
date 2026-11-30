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

// The wavetable's frame-axis map: a mirrored DCT-I that interpolates through the input frames, keeps a constant, and
// cuts frame-axis content above its cutoff with a raised cosine.

#include "dsp/float/wavetable/frame_map.h"

#include <algorithm>
#include <cmath>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <random>
#include <vector>

#include "support/spec_main.h"

using namespace deluge::dsp;
using namespace deluge::dsp::fp;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

std::vector<f32> weights(uint32_t in, uint32_t out, f32 cutoff) {
	std::vector<f32> w(static_cast<std::size_t>(in) * out);
	wavetable::frame_map(in, out, cutoff, w);
	return w;
}

/// The largest |W − I|.
double identity_error(const std::vector<f32>& w, uint32_t n) {
	double worst = 0.0;
	for (uint32_t r = 0; r < n; ++r) {
		for (uint32_t c = 0; c < n; ++c) {
			worst = std::max(worst, std::abs(w[(r * n) + c] - (r == c ? 1.0 : 0.0)));
		}
	}
	return worst;
}

/// The largest |row sum − 1|.
double row_sum_error(const std::vector<f32>& w, uint32_t in, uint32_t out) {
	double worst = 0.0;
	for (uint32_t r = 0; r < out; ++r) {
		double sum = 0.0;
		for (uint32_t c = 0; c < in; ++c) {
			sum += w[(r * in) + c];
		}
		worst = std::max(worst, std::abs(sum - 1.0));
	}
	return worst;
}

/// The RMS of W applied to the frame-axis cosine of DCT-I index @p k, less @p keep times that cosine.
double cosine_residual(const std::vector<f32>& w, uint32_t n, uint32_t k, double keep) {
	double sum = 0.0;
	for (uint32_t r = 0; r < n; ++r) {
		double y = 0.0;
		for (uint32_t c = 0; c < n; ++c) {
			y += w[(r * n) + c] * std::cos(std::numbers::pi * k * c / (n - 1.0));
		}
		const double want = keep * std::cos(std::numbers::pi * k * r / (n - 1.0));
		sum += (y - want) * (y - want);
	}
	return std::sqrt(sum / n);
}

} // namespace

// clang-format off
describe float_wavetable_frame_map_spec_body("float wavetable frame map", ${
	it("is the identity at equal counts without smoothing", _ {
		expect(identity_error(weights(64, 64, 32.f), 64)).to_be_less_than(1e-6);
	});
	it("interpolates through the input frames", _ {
		const std::vector<f32> w = weights(8, 64, 4.f);
		double worst = 0.0;
		for (uint32_t j = 0; j < 8; ++j) {
			for (uint32_t c = 0; c < 8; ++c) {
				worst = std::max(worst, std::abs(w[(9 * j * 8) + c] - (j == c ? 1.0 : 0.0)));
			}
		}
		expect(worst).to_be_less_than(1e-6);
	});
	it("keeps a constant", _ {
		expect(row_sum_error(weights(8, 64, 4.f), 8, 64)).to_be_less_than(1e-6);
		expect(row_sum_error(weights(64, 64, 8.f), 64, 64)).to_be_less_than(1e-6);
		expect(row_sum_error(weights(300, 256, 128.f), 300, 256)).to_be_less_than(1e-6);
	});
	it("removes frame-axis content above the cutoff and keeps it below", _ {
		const std::vector<f32> w = weights(256, 256, 32.f);
		expect(cosine_residual(w, 256, 80, 0.0)).to_be_less_than(1e-4);
		expect(cosine_residual(w, 256, 40, 1.0)).to_be_less_than(1e-4);
	});
	it("applies the map across a strided spectrum", _ {
		constexpr uint32_t kIn = 12;
		constexpr uint32_t kOut = 64;
		constexpr std::size_t kStride = 2048;
		constexpr std::size_t kCount = 37;
		const std::vector<f32> w = weights(kIn, kOut, 3.f);
		std::mt19937 rng{5};
		std::uniform_real_distribution<float> d{-1.f, 1.f};
		std::vector<f32> in(kIn * kStride);
		for (f32& v : in) {
			v = d(rng);
		}
		std::vector<f32> out(kOut * kStride, 0.f);
		wavetable::apply_frame_map(w, kIn, kOut, in, out, kStride, kStride, kCount);
		double worst = 0.0;
		for (uint32_t r = 0; r < kOut; ++r) {
			for (std::size_t x = 0; x < kCount; ++x) {
				double want = 0.0;
				for (uint32_t c = 0; c < kIn; ++c) {
					want += static_cast<double>(w[(r * kIn) + c]) * in[(c * kStride) + x];
				}
				worst = std::max(worst, std::abs(out[(r * kStride) + x] - want));
			}
		}
		expect(worst).to_be_less_than(1e-5);
	});
});
// clang-format on
DELUGE_SPEC(float_wavetable_frame_map_spec, float_wavetable_frame_map_spec_body)
