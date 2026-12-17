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

#include "dsp/core/sample.h"
#include "dsp/float/wavetable/frame_map.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <random>
#include <utility>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fp;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

/// The factors' product, `out × in`, multiplied in double.
std::vector<double> dense(uint32_t in, uint32_t out, f32 cutoff) {
	const uint32_t rank = wavetable::frame_rank(in, cutoff);
	std::vector<f32> analysis(static_cast<std::size_t>(rank) * in);
	std::vector<f32> synthesis(static_cast<std::size_t>(out) * rank);
	wavetable::frame_factors(in, out, cutoff, analysis, synthesis);
	std::vector<double> w(static_cast<std::size_t>(in) * out, 0.0);
	for (uint32_t r = 0; r < out; ++r) {
		for (uint32_t k = 0; k < rank; ++k) {
			for (uint32_t j = 0; j < in; ++j) {
				w[(r * in) + j] += static_cast<double>(synthesis[(r * rank) + k]) * analysis[(k * in) + j];
			}
		}
	}
	return w;
}

/// The dense map's weights as a float matrix (the shape the map's checks read).
std::vector<f32> weights(uint32_t in, uint32_t out, f32 cutoff) {
	const std::vector<double> w = dense(in, out, cutoff);
	return {w.begin(), w.end()};
}

/// The T1 formula, a direct sum in double: W[r][j] = Σ_k g(k)·c_k·(2/(in−1))·w_j·cos(πkj/(in−1))·cos(πkr/(out−1)).
std::vector<double> reference_weights(uint32_t in, uint32_t out, f32 cutoff_cycles) {
	const auto cutoff = static_cast<double>(cutoff_cycles);
	const double span_in = in - 1.0;
	const double span_out = out - 1.0;
	std::vector<double> w(static_cast<std::size_t>(in) * out, 0.0);
	for (uint32_t k = 0; k < in; ++k) {
		const double c_k = (k == 0 || k == in - 1) ? 0.5 : 1.0;
		const double f = k / 2.0;
		double g = 1.0;
		if (cutoff < span_in / 2.0) {
			if (f >= cutoff) {
				g = 0.0;
			}
			else if (f > 0.75 * cutoff) {
				g = 0.5 * (1.0 + std::cos(std::numbers::pi * (f - (0.75 * cutoff)) / (0.25 * cutoff)));
			}
		}
		if (g == 0.0) {
			continue;
		}
		for (uint32_t r = 0; r < out; ++r) {
			const double cr = std::cos(std::numbers::pi * k * r / span_out);
			for (uint32_t j = 0; j < in; ++j) {
				const double w_j = (j == 0 || j == in - 1) ? 0.5 : 1.0;
				w[(r * in) + j] += g * c_k * (2.0 / span_in) * w_j * std::cos(std::numbers::pi * k * j / span_in) * cr;
			}
		}
	}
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

/// One application case: the map, the floats per frame, and the frames' strides.
struct ApplyCase {
	uint32_t in;
	uint32_t out;
	f32 cutoff;
	std::size_t count;
	std::size_t in_stride;
	std::size_t out_stride;
};

constexpr f32 kSentinel = 12345.f;

/// The largest |apply_frame_factors − reference| over @p c, and whether every float it should not write kept the
/// sentinel.
std::pair<double, bool> apply_error(const ApplyCase& c) {
	const uint32_t rank = wavetable::frame_rank(c.in, c.cutoff);
	std::vector<f32> analysis(static_cast<std::size_t>(rank) * c.in);
	std::vector<f32> synthesis(static_cast<std::size_t>(c.out) * rank);
	wavetable::frame_factors(c.in, c.out, c.cutoff, analysis, synthesis);
	std::mt19937 rng{static_cast<uint32_t>(c.in + c.count)};
	std::uniform_real_distribution<float> d{-1.f, 1.f};
	std::vector<f32> in(c.in * c.in_stride);
	for (f32& v : in) {
		v = d(rng);
	}
	std::vector<f32> out((c.out * c.out_stride) + 8, kSentinel);
	std::vector<f32> block(wavetable::frame_block_floats(rank, c.in));
	wavetable::apply_frame_factors(analysis, synthesis, rank, c.in, c.out, in, out, c.in_stride, c.out_stride, c.count,
	                               block);
	const std::vector<double> w = reference_weights(c.in, c.out, c.cutoff);
	double worst = 0.0;
	bool untouched = true;
	for (std::size_t i = 0; i < out.size(); ++i) {
		const std::size_t r = i / c.out_stride;
		const std::size_t x = i % c.out_stride;
		if (r >= c.out || x >= c.count) {
			untouched = untouched && out[i] == kSentinel;
			continue;
		}
		double want = 0.0;
		for (uint32_t j = 0; j < c.in; ++j) {
			want += w[(r * c.in) + j] * in[(j * c.in_stride) + x];
		}
		worst = std::max(worst, std::abs(out[i] - want));
	}
	return {worst, untouched};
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
	it("has the rank of its non-zero gains", _ {
		expect(wavetable::frame_rank(256, 32.f)).to_equal(64U);
		expect(wavetable::frame_rank(8, 4.f)).to_equal(8U); // no roll-off: every k
		expect(wavetable::frame_rank(300, 128.f)).to_equal(256U);
		expect(wavetable::frame_rank(64, 8.f)).to_equal(16U);
	});
	it("multiplies out to the dense map", _ {
		struct Case {
			uint32_t in;
			uint32_t out;
			f32 cutoff;
		};
		for (const Case c : {Case{.in = 256, .out = 256, .cutoff = 32.f}, Case{.in = 8, .out = 64, .cutoff = 4.f},
		                     Case{.in = 300, .out = 256, .cutoff = 128.f}, Case{.in = 64, .out = 64, .cutoff = 4.f}}) {
			const std::vector<double> got = dense(c.in, c.out, c.cutoff);
			const std::vector<double> want = reference_weights(c.in, c.out, c.cutoff);
			double worst = 0.0;
			for (std::size_t i = 0; i < got.size(); ++i) {
				worst = std::max(worst, std::abs(got[i] - want[i]));
			}
			expect(worst).to_be_less_than(1e-6);
		}
	});
	it("applies the factors as the dense map, across strides and a partial block", _ {
		for (const ApplyCase& c : {ApplyCase{.in = 256, .out = 256, .cutoff = 32.f, .count = 2048, .in_stride = 2048, .out_stride = 2048},
		                           ApplyCase{.in = 300, .out = 256, .cutoff = 128.f, .count = 64, .in_stride = 2048, .out_stride = 2048},
		                           ApplyCase{.in = 8, .out = 64, .cutoff = 4.f, .count = 34, .in_stride = 2048, .out_stride = 34},
		                           ApplyCase{.in = 64, .out = 64, .cutoff = 4.f, .count = 10, .in_stride = 2048, .out_stride = 10},
		                           ApplyCase{.in = 12, .out = 64, .cutoff = 3.f, .count = 37, .in_stride = 2048, .out_stride = 2048},
		                           ApplyCase{.in = 12, .out = 64, .cutoff = 3.f, .count = 50, .in_stride = 2048, .out_stride = 50}}) {
			const auto [worst, untouched] = apply_error(c);
			expect(worst).to_be_less_than(1e-5);
			expect(untouched).to_be_true();
		}
	});
});
// clang-format on
DELUGE_SPEC(float_wavetable_frame_map_spec, float_wavetable_frame_map_spec_body)
