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

#include "dsp/core/sample.h"
#include "dsp/fixed/fft/twiddles.h"
#include "dsp/float/fft/complex.h"
#include "dsp/float/fft/radix.h"
#include "dsp/float/fft/real_dft.h"
#include "dsp/float/fft/real_fft.h"
#include "dsp/float/fft/twiddles.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <random>
#include <utility>
#include <vector>

#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"
#include <cppspec.hpp>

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

/// @p n seeded real values in [−1, 1).
std::vector<f32> random_real(std::size_t n, uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<float> d{-1.f, 1.f};
	std::vector<f32> out(n);
	for (f32& v : out) {
		v = d(rng);
	}
	return out;
}

/// Bin @p k of the unscaled forward DFT of the real @p x, in double.
std::pair<double, double> real_dft_bin(const std::vector<f32>& x, std::size_t k) {
	const std::size_t n = x.size();
	double re = 0.0;
	double im = 0.0;
	for (std::size_t j = 0; j < n; ++j) {
		const double a = -2.0 * std::numbers::pi * static_cast<double>((k * j) % n) / static_cast<double>(n);
		re += x[j] * std::cos(a);
		im += x[j] * std::sin(a);
	}
	return {re, im};
}

/// A real transform over owned tables.
struct Real {
	Tables tables;
	ff::RealFft fft;
	explicit Real(int32_t m) : tables{m}, fft{tables.layout.twiddles, tables.layout.scratch} {}
};

/// The largest |forward(x) − DFT(x)| over the checked bins of a 2^@p m-point real transform.
double real_forward_error(int32_t m) {
	const Real t{m};
	const std::size_t n = std::size_t{1} << m;
	const std::vector<f32> x = random_real(n, static_cast<uint32_t>(m) + 200U);
	std::vector<ff::Complex> out((n / 2) + 1);
	t.fft.forward(x, out);
	double worst = 0.0;
	std::vector<std::size_t> bins = bins_to_check((n / 2) + 1);
	for (std::size_t k : bins) {
		const auto [re, im] = real_dft_bin(x, k);
		worst = std::max({worst, std::abs(out[k].r - re), std::abs(out[k].i - im)});
	}
	return worst;
}

/// The largest |inverse(forward(x)) − N·x| of a 2^@p m-point real transform.
double real_round_trip_error(int32_t m) {
	const Real t{m};
	const std::size_t n = std::size_t{1} << m;
	const std::vector<f32> x = random_real(n, static_cast<uint32_t>(m) + 300U);
	std::vector<ff::Complex> spectrum((n / 2) + 1);
	std::vector<f32> back(n);
	t.fft.forward(x, spectrum);
	t.fft.inverse(spectrum, back);
	double worst = 0.0;
	for (std::size_t j = 0; j < n; ++j) {
		worst = std::max(worst, std::abs(back[j] - n * static_cast<double>(x[j])));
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
	context("real transform", _ {
		it("transforms real input as the DFT does", _ {
			for (int32_t m = ff::kMinMagnitude; m <= ff::kMaxMagnitude; ++m) {
				expect(real_forward_error(m)).to_be_less_than(1e-5 * std::ldexp(1.0, m));
			}
		});
		it("round-trips scaled by N", _ {
			for (int32_t m = ff::kMinMagnitude; m <= ff::kMaxMagnitude; ++m) {
				expect(real_round_trip_error(m)).to_be_less_than(1e-5 * std::ldexp(1.0, m));
			}
		});
		it("puts a cosine at its bin", _ {
			const Real t{11};
			std::vector<f32> x(2048);
			for (std::size_t j = 0; j < x.size(); ++j) {
				x[j] = static_cast<f32>(std::cos(2.0 * std::numbers::pi * 5.0 * static_cast<double>(j) / 2048.0));
			}
			std::vector<ff::Complex> out(1025);
			t.fft.forward(x, out);
			expect(static_cast<double>(out[5].r)).to_be_within(1e-3).of(1024.0);
			expect(static_cast<double>(out[5].i)).to_be_within(1e-3).of(0.0);
			for (std::size_t k = 0; k < out.size(); ++k) {
				if (k != 5) {
					expect(std::hypot(static_cast<double>(out[k].r), static_cast<double>(out[k].i))).to_be_less_than(1e-3);
				}
			}
		});
		it("matches the FFT with the DFT on a power of two, and the double DFT on any length", _ {
			const Real t{11};
			const std::vector<f32> x = random_real(2048, 7U);
			std::vector<ff::Complex> fft_bins(1025);
			std::vector<ff::Complex> dft_bins(1025);
			t.fft.forward(x, fft_bins);
			ff::real_dft(x, dft_bins);
			for (std::size_t k = 0; k < 1025; ++k) {
				expect(static_cast<double>(dft_bins[k].r)).to_be_within(1e-5 * 2048).of(fft_bins[k].r);
				expect(static_cast<double>(dft_bins[k].i)).to_be_within(1e-5 * 2048).of(fft_bins[k].i);
			}
			const std::vector<f32> y = random_real(600, 8U);
			std::vector<ff::Complex> odd(301);
			ff::real_dft(y, odd);
			for (std::size_t k = 0; k < odd.size(); ++k) {
				const auto [re, im] = real_dft_bin(y, k);
				expect(static_cast<double>(odd[k].r)).to_be_within(1e-6 * 600).of(re);
				expect(static_cast<double>(odd[k].i)).to_be_within(1e-6 * 600).of(im);
			}
		});
	});
});
// clang-format on
DELUGE_SPEC(float_fft_spec, float_fft_spec_body)
