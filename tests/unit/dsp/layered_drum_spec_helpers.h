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

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/mono.h"
#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/poly.h"

#include "dsp/core/sample.h"
#include "dsp/core/types.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <random>
#include <span>
#include <vector>

#include "macro_spec_helpers.h"

#include "cppspec.hpp"

/// @file
/// @brief What the layered-drum slice's kernel specs share beyond the Macro helpers: noise and impulses, and the lanes
/// of a processor with owner-held Memory against Monos over their own.
namespace deluge::dsp::test::layered_drum {

using macro::digest;
using macro::process;

/// @brief @p n samples of uniform noise in [−1, 1) from seed @p seed.
[[nodiscard]] inline std::vector<f32> noise(std::size_t n, uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	std::vector<f32> v(n);
	for (f32& x : v) {
		x = d(rng);
	}
	return v;
}

/// @brief @p n samples: 1, then zeros.
[[nodiscard]] inline std::vector<f32> impulse(std::size_t n) {
	std::vector<f32> x(n, 0.f);
	x[0] = 1.f;
	return x;
}

/// @brief The bits of @p x.
[[nodiscard]] inline uint32_t bits(f32 x) {
	return std::bit_cast<uint32_t>(x);
}

/// @brief |DFT| of @p y under a Hann window from @p start, @p window long, at @p f cycles per sample.
[[nodiscard]] inline double magnitude_at(std::span<const f32> y, double f, std::size_t start, std::size_t window) {
	double re = 0.0;
	double im = 0.0;
	for (std::size_t i = 0; i < window; ++i) {
		const double w = 0.5 - (0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / window));
		const double a = 2.0 * std::numbers::pi * f * static_cast<double>(i);
		re += w * static_cast<double>(y[start + i]) * std::cos(a);
		im -= w * static_cast<double>(y[start + i]) * std::sin(a);
	}
	return std::sqrt((re * re) + (im * im));
}

/// @brief The strongest spectral peak of @p y within ±@p width (a fraction) of @p around (cycles per sample): a scan
/// in 0.1 % steps over the window from @p start, @p window long, so a resonator's fundamental is found even where its
/// harmonics are louder.
[[nodiscard]] inline double peak_near(std::span<const f32> y, double around, double width, std::size_t start,
                                      std::size_t window) {
	double best = around;
	double best_m = -1.0;
	for (double f = around * (1.0 - width); f <= around * (1.0 + width); f *= 1.001) {
		const double m = magnitude_at(y, f, start, window);
		if (m > best_m) {
			best_m = m;
			best = f;
		}
	}
	return best;
}

/// @brief The level in dB of the strongest peak of @p y within ±1 % of @p f (cycles per sample).
[[nodiscard]] inline double level_db_near(std::span<const f32> y, double f, std::size_t start, std::size_t window) {
	double best = 1e-300;
	for (double g = f * 0.99; g <= f * 1.01; g *= 1.0005) {
		best = std::max(best, magnitude_at(y, g, start, window));
	}
	return 20.0 * std::log10(best);
}

/// @brief The time, in samples, for @p y's level to fall 60 dB: a least-squares line through the dB levels of its
/// @p frame-sample RMS frames, from the loudest frame on, over the frames within 60 dB of it; 1e12 if it doesn't fall.
/// @details A regression over frames rather than a Schroeder integral, which a near-sustained signal cut off at its
/// end bends down, so it reads the slow decays (T60 well past the signal's length) a high DECAY gives.
/// @p from skips that many samples first (a transient before the decay being measured).
[[nodiscard]] inline double t60_samples(std::span<const f32> y, std::size_t frame = 480, std::size_t from = 0) {
	y = y.subspan(std::min(from, y.size()));
	std::vector<double> db;
	for (std::size_t i = 0; i + frame <= y.size(); i += frame) {
		double e = 0.0;
		for (std::size_t k = 0; k < frame; ++k) {
			e += static_cast<double>(y[i + k]) * static_cast<double>(y[i + k]);
		}
		db.push_back(10.0 * std::log10((e / static_cast<double>(frame)) + 1e-30));
	}
	const auto loudest = static_cast<std::size_t>(std::max_element(db.begin(), db.end()) - db.begin());
	double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0, count = 0.0;
	for (std::size_t i = loudest; i < db.size() && db[i] > db[loudest] - 60.0; ++i) {
		const auto x = static_cast<double>(i);
		sx += x;
		sy += db[i];
		sxx += x * x;
		sxy += x * db[i];
		count += 1.0;
	}
	const double slope = ((count * sxy) - (sx * sy)) / std::max(1e-30, (count * sxx) - (sx * sx)); // dB per frame
	return slope < 0.0 ? -60.0 / slope * static_cast<double>(frame) : 1e12;
}

/// @brief The power spectrum |X[k]|², k = 0 … N/2, of @p x under a Hann window, zero-padded to N, the next power of
/// two: an iterative radix-2 FFT in double, for the character checks' band levels over seconds of audio.
[[nodiscard]] inline std::vector<double> power_spectrum(std::span<const f32> x) {
	std::size_t n = 1;
	while (n < x.size()) {
		n <<= 1U;
	}
	std::vector<std::complex<double>> a(n);
	for (std::size_t i = 0; i < x.size(); ++i) {
		const double w = 0.5 - (0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / x.size()));
		a[i] = w * static_cast<double>(x[i]);
	}
	for (std::size_t i = 1, j = 0; i < n; ++i) {
		std::size_t bit = n >> 1U;
		for (; (j & bit) != 0; bit >>= 1U) {
			j ^= bit;
		}
		j ^= bit;
		if (i < j) {
			std::swap(a[i], a[j]);
		}
	}
	for (std::size_t len = 2; len <= n; len <<= 1U) {
		const std::complex<double> turn = std::polar(1.0, -2.0 * std::numbers::pi / static_cast<double>(len));
		for (std::size_t i = 0; i < n; i += len) {
			std::complex<double> w{1.0, 0.0};
			for (std::size_t k = 0; k < len / 2; ++k) {
				const std::complex<double> u = a[i + k];
				const std::complex<double> v = a[i + k + (len / 2)] * w;
				a[i + k] = u + v;
				a[i + k + (len / 2)] = u - v;
				w *= turn;
			}
		}
	}
	std::vector<double> p(n / 2 + 1);
	for (std::size_t k = 0; k < p.size(); ++k) {
		p[k] = std::norm(a[k]);
	}
	return p;
}

/// @brief The levels in dB of @p x's 1/3-octave bands centred on 50·2^{k/3} Hz up to @p highest Hz, at rate @p fs.
[[nodiscard]] inline std::vector<double> third_octave_db(std::span<const f32> x, double fs, double highest = 12000.0) {
	const std::vector<double> p = power_spectrum(x);
	const double bin = fs / (2.0 * static_cast<double>(p.size() - 1));
	std::vector<double> bands;
	for (double centre = 50.0; centre <= highest * 1.0001; centre *= std::pow(2.0, 1.0 / 3.0)) {
		const double lo = centre / std::pow(2.0, 1.0 / 6.0);
		const double hi = centre * std::pow(2.0, 1.0 / 6.0);
		double e = 1e-30;
		for (auto k = static_cast<std::size_t>(std::ceil(lo / bin));
		     k <= static_cast<std::size_t>(hi / bin) && k < p.size(); ++k) {
			e += p[k];
		}
		bands.push_back(10.0 * std::log10(e));
	}
	return bands;
}

/// @brief N lanes of the processor K over one shared Memory against N Monos over their own, lane l configured with
/// @p settings_for(l, block) and fed @p input_for(l, i): every sample and the final states equal bit for bit.
/// @p Storage<V> owns the lines for V's lanes and hands out `memory()`.
template <class K, std::size_t N, template <class> class Storage, class SettingsFor, class InputFor>
void expect_memory_lanes_equal_mono(auto& self, SettingsFor settings_for, InputFor input_for, std::size_t block,
                                    std::size_t blocks = 4) {
	fp::FlushToZero ftz;
	Poly<K, N> poly;
	Storage<Pack<f32, N>> shared;
	poly.set_memory(shared.memory());
	std::array<Storage<f32>, N> own{};
	std::array<Mono<K>, N> mono{};
	std::array<std::vector<f32>, N> in{}, out{}, ref{};
	for (std::size_t l = 0; l < N; ++l) {
		mono[l].set_memory(own[l].memory());
		in[l].resize(block * blocks);
		for (std::size_t i = 0; i < in[l].size(); ++i) {
			in[l][i] = input_for(l, i);
		}
		out[l].resize(block * blocks);
		ref[l].resize(block * blocks);
	}
	for (std::size_t b = 0; b < blocks; ++b) {
		std::array<fp::Signal, N> is{};
		std::array<fp::Buffer, N> os{};
		for (std::size_t l = 0; l < N; ++l) {
			poly.configure(l, settings_for(l, b));
			mono[l].configure(settings_for(l, b));
			is[l] = fp::Signal{in[l]}.subspan(b * block, block);
			os[l] = fp::Buffer{out[l]}.subspan(b * block, block);
			mono[l].render_block(is[l], fp::Buffer{ref[l]}.subspan(b * block, block));
		}
		poly.render_block(is, os);
	}
	for (std::size_t l = 0; l < N; ++l) {
		bool same = true;
		for (std::size_t i = 0; i < out[l].size(); ++i) {
			same = same && bits(out[l][i]) == bits(ref[l][i]);
		}
		expect(same).to_be_true();
		const auto ps = poly.state(l);
		const auto ms = mono[l].state();
		expect(std::bit_cast<std::array<uint8_t, sizeof(ps)>>(ps))
		    .to_equal(std::bit_cast<std::array<uint8_t, sizeof(ms)>>(ms));
	}
}

/// @brief A Poly<K, 4> lane driven loud for a while, parked and reconfigured, then fed silence: it must be silent,
/// never replaying the old note from its lines. Returns the largest |sample| the reused lane gave.
template <class K, template <class> class Storage>
[[nodiscard]] f32 reused_lane_peak(const typename K::Settings& before, const typename K::Settings& after) {
	fp::FlushToZero ftz;
	Poly<K, 4> poly;
	Storage<Pack<f32, 4>> lines;
	poly.set_memory(lines.memory());
	const std::vector<f32> loud = noise(128, 3);
	const std::vector<f32> silence(128, 0.f);
	std::array<std::vector<f32>, 4> o{};
	std::array<fp::Signal, 4> xs{};
	std::array<fp::Buffer, 4> os{};
	for (std::size_t l = 0; l < 4; ++l) {
		poly.configure(l, before);
		o[l].resize(128);
		xs[l] = fp::Signal{loud};
		os[l] = fp::Buffer{o[l]};
	}
	for (int b = 0; b < 16; ++b) {
		poly.render_block(xs, os);
	}
	poly.park(1);
	poly.configure(1, after);
	xs[1] = fp::Signal{silence};
	f32 peak = 0.f;
	for (int b = 0; b < 32; ++b) {
		poly.render_block(xs, os);
		for (f32 y : o[1]) {
			peak = std::max(peak, std::fabs(y));
		}
	}
	return peak;
}

} // namespace deluge::dsp::test::layered_drum
