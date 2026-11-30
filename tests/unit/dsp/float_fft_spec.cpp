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

// The float FFT against a double-precision DFT: its factors (the fixed transform's), its complex half-length stages,
// and their round trip.

#include "dsp/fixed/fft/twiddles.h"
#include "dsp/float/fft/radix.h"
#include "dsp/float/fft/twiddles.h"

#include <algorithm>
#include <cmath>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <random>
#include <vector>

#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

using namespace deluge::dsp;
namespace ff = deluge::dsp::fp::fft;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

/// A transform's tables, built, over storage it owns.
struct Tables {
	std::vector<std::byte> storage;
	ff::Layout layout;

	explicit Tables(int32_t magnitude) : storage(ff::storage_bytes(magnitude)) {
		layout = ff::lay_out(storage, magnitude);
		ff::factor(layout.twiddles);
		ff::generate_stage_twiddles(layout.twiddles);
		ff::generate_super_twiddles(layout.twiddles);
	}
};

/// @p n seeded complex values in [−1, 1).
std::vector<ff::Complex> random_complex(std::size_t n, uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<float> d{-1.f, 1.f};
	std::vector<ff::Complex> out(n);
	for (ff::Complex& c : out) {
		c = {d(rng), d(rng)};
	}
	return out;
}

/// Bin @p k of the unscaled complex DFT of @p x, sign −1 (forward) or +1 (inverse), in double.
std::pair<double, double> dft_bin(const std::vector<ff::Complex>& x, std::size_t k, int sign) {
	const std::size_t n = x.size();
	double re = 0.0;
	double im = 0.0;
	for (std::size_t j = 0; j < n; ++j) {
		const double a = sign * 2.0 * std::numbers::pi * static_cast<double>((k * j) % n) / static_cast<double>(n);
		re += x[j].r * std::cos(a) - x[j].i * std::sin(a);
		im += x[j].r * std::sin(a) + x[j].i * std::cos(a);
	}
	return {re, im};
}

/// The bins a check visits: all of them up to 8192, else 64 seeded ones (and the ends).
std::vector<std::size_t> bins_to_check(std::size_t n) {
	std::vector<std::size_t> bins;
	if (n <= 8192) {
		for (std::size_t k = 0; k < n; ++k) {
			bins.push_back(k);
		}
		return bins;
	}
	std::mt19937 rng{n};
	bins = {0, 1, n / 2, n - 1};
	while (bins.size() < 64) {
		bins.push_back(rng() % n);
	}
	return bins;
}

/// The largest |forward(x) − DFT(x)| over the checked bins, at magnitude @p m (a half-length of 2^(m−1)).
double complex_forward_error(int32_t m) {
	const Tables t{m};
	const std::size_t n = std::size_t{1} << (m - 1);
	const std::vector<ff::Complex> x = random_complex(n, static_cast<uint32_t>(m));
	std::vector<ff::Complex> out(n);
	std::vector<ff::Complex> buffer(n);
	ff::detail::complex_forward(out.data(), x.data(), t.layout.twiddles, buffer.data());
	double worst = 0.0;
	for (std::size_t k : bins_to_check(n)) {
		const auto [re, im] = dft_bin(x, k, -1);
		worst = std::max({worst, std::abs(out[k].r - re), std::abs(out[k].i - im)});
	}
	return worst;
}

/// The largest |inverse(forward(x)) − n·x|, at magnitude @p m.
double complex_round_trip_error(int32_t m) {
	const Tables t{m};
	const std::size_t n = std::size_t{1} << (m - 1);
	const std::vector<ff::Complex> x = random_complex(n, static_cast<uint32_t>(m) + 100U);
	std::vector<ff::Complex> spectrum(n);
	std::vector<ff::Complex> back(n);
	std::vector<ff::Complex> buffer(n);
	ff::detail::complex_forward(spectrum.data(), x.data(), t.layout.twiddles, buffer.data());
	ff::detail::complex_inverse(back.data(), spectrum.data(), t.layout.twiddles, buffer.data());
	double worst = 0.0;
	for (std::size_t j = 0; j < n; ++j) {
		worst = std::max({worst, std::abs(back[j].r - n * static_cast<double>(x[j].r)),
		                  std::abs(back[j].i - n * static_cast<double>(x[j].i))});
	}
	return worst;
}

} // namespace

// clang-format off
describe float_fft_spec_body("float fft", ${
	context("tables", _ {
		it("factors as the fixed transform does", _ {
			for (int32_t m = 4; m <= 13; ++m) {
				const Tables t{m};
				std::vector<std::byte> fixed_storage(fixed::fft::storage_bytes(m));
				fixed::fft::Layout fixed_layout = fixed::fft::lay_out(fixed_storage, m);
				fixed::fft::factor(fixed_layout.twiddles);
				const int32_t words = 2 * (t.layout.twiddles.factors[0] + 2);
				for (int32_t w = 0; w < words; ++w) {
					expect(t.layout.twiddles.factors[w]).to_equal(fixed_layout.twiddles.factors[w]);
				}
			}
		});
	});
	context("complex stages", _ {
		it("transforms as the DFT does, at every magnitude", _ {
			for (int32_t m = ff::kMinMagnitude; m <= ff::kMaxMagnitude; ++m) {
				const double n = std::ldexp(1.0, m - 1);
				expect(complex_forward_error(m)).to_be_less_than(1e-5 * std::sqrt(n));
			}
		});
		it("inverts its forward, scaled by its length", _ {
			for (int32_t m = ff::kMinMagnitude; m <= ff::kMaxMagnitude; ++m) {
				const double n = std::ldexp(1.0, m - 1);
				expect(complex_round_trip_error(m)).to_be_less_than(1e-5 * n);
			}
		});
	});
});
// clang-format on
DELUGE_SPEC(float_fft_spec, float_fft_spec_body)
