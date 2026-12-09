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
 *
 * Heavily based on Mutable Instruments' code, copyright 2013 Emilie Gillet (MIT License):
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
 * documentation files (the "Software"), to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial portions of
 * the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
 * THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
 * TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <vector>

/// @file
/// @brief The tier-1 references of the analog drum kernels: MI's Excitation and Svf in exact (double) arithmetic,
/// in MI's order and MI units (32768 = full scale), with the coefficients from the formulas the kernels use
/// rather than MI's tables. A kernel within 2 LSB of these is MI's equations without MI's truncation; how far
/// that truncation moves the sound is the tier-2 checks' business (pitch, decay, spectrum against MI's code itself).
/// Also the measures those tier-2 checks take.
namespace deluge::dsp::test::analog_drum {

/// @brief MI's Excitation, untruncated.
struct ExactExcitation {
	uint32_t delay = 0;
	double ratio = 0.0;
	int32_t counter = 0;
	double state = 0.0;
	int32_t level = 0;
	void trigger(int32_t l) {
		level = l;
		counter = static_cast<int32_t>(delay) + 1;
	}
	double process() {
		state *= ratio;
		if (counter > 0) {
			--counter;
			if (counter == 0) {
				state += std::abs(level);
			}
		}
		return level < 0 ? -state : state;
	}
	[[nodiscard]] bool done() const { return counter == 0; }
};

/// @brief MI's Svf, untruncated, with the coefficients from cutoff and resonance by the formulas MI's tables
/// were generated from: f = 2 sin(π min(fc/fs, 1/8)), damp = min(2(1 − r^¼), 2, 2/f − f/2).
/// @details punch is MI's punch_ / 256; its f term is scaled by 48000/fs as the kernel scales it.
struct ExactSvf {
	enum Mode { LOW, BAND, HIGH };
	double f = 0.0;
	double damp = 0.0;
	double punch = 0.0;
	double lp = 0.0;
	double bp = 0.0;

	static ExactSvf make(double cutoff_hz, double resonance, double punch, double fs) {
		const double fc = std::min(cutoff_hz / fs, 1.0 / 8.0);
		const double f = 2.0 * std::sin(std::numbers::pi * fc);
		const double damp = std::min({2.0 * (1.0 - std::pow(resonance, 0.25)), 2.0, 2.0 / f - f * 0.5});
		return {.f = f, .damp = damp, .punch = punch * 48000.0 / fs};
	}

	/// @brief One pass on @p in (MI units); the tap of @p mode.
	double process(double in, Mode mode) {
		constexpr double kRail = 32767.0;
		double fp = f;
		double dp = damp;
		if (punch > 0.0) {
			const double s = lp > 4096.0 ? lp : 2048.0;
			fp += s * punch / 32.0 / 32768.0;
			dp += (s - 2048.0) / 8.0 / 32768.0;
		}
		const double notch = in - bp * dp;
		lp = std::clamp(lp + fp * bp, -kRail, kRail);
		const double hp = notch - lp;
		bp = std::clamp(bp + fp * hp, -kRail, kRail);
		return mode == BAND ? bp : (mode == HIGH ? hp : lp);
	}
};

/// @brief MI's pitch (1/128 semitone, MIDI note numbers) in Hz.
[[nodiscard]] inline double note_hz(double pitch_128) {
	return 440.0 * std::exp2((pitch_128 / 128.0 - 69.0) / 12.0);
}

/// @brief MI's resonance word as the r its damping table reads at: entry i of 257 is r = i/257, at index word >> 7.
[[nodiscard]] inline double resonance_of(int32_t resonance_word) {
	return static_cast<double>(resonance_word) / (128.0 * 257.0);
}

/// @brief The mean frequency of @p x over [from, to), from its rising zero crossings, interpolated; 0 if fewer than
/// two.
template <class T>
[[nodiscard]] double ring_hz(std::span<const T> x, std::size_t from, std::size_t to, double fs) {
	double first = -1.0;
	double last = -1.0;
	int count = 0;
	to = std::min(to, x.size());
	for (std::size_t i = std::max<std::size_t>(from, 1); i < to; ++i) {
		const auto a = static_cast<double>(x[i - 1]);
		const auto b = static_cast<double>(x[i]);
		if (a < 0.0 && b >= 0.0) {
			const double at = static_cast<double>(i - 1) + a / (a - b);
			if (first < 0.0) {
				first = at;
			}
			else {
				++count;
			}
			last = at;
		}
	}
	return count > 0 ? fs * count / (last - first) : 0.0;
}

/// @brief The first sample at which the energy still to come, Σ_{i ≥ t} x², has fallen @p db below the whole
/// signal's: Schroeder's backward integration, the room-acoustics decay measure. Unlike a level threshold it is
/// monotonic, so a beating envelope that grazes the threshold does not move it by a whole beat.
/// The constant the signal settles to (the mean of its last quarter) is taken off first: a truncating integer
/// resonator can stick at a constant (MI's snare body holds 19 LSB, −60 dB, for good), which is no part of its ring
/// but would carry the energy past −40 dB over a second. A high-pass would do it too, but turns a drum's early DC lump
/// into a tail whose length depends on the rate.
template <class T>
[[nodiscard]] std::size_t decay_point(std::span<const T> x, double db) {
	const std::size_t tail = x.size() - x.size() / 4;
	double settled = 0.0;
	for (std::size_t i = tail; i < x.size(); ++i) {
		settled += static_cast<double>(x[i]);
	}
	settled /= static_cast<double>(std::max<std::size_t>(x.size() - tail, 1));
	double total = 0.0;
	for (const T v : x) {
		const double d = static_cast<double>(v) - settled;
		total += d * d;
	}
	const double target = total * std::pow(10.0, -db / 10.0);
	double remaining = total;
	for (std::size_t i = 0; i < x.size(); ++i) {
		if (remaining <= target) {
			return i;
		}
		const double d = static_cast<double>(x[i]) - settled;
		remaining -= d * d;
	}
	return x.size();
}

/// @brief Whether @p point (from decay_point) lies early enough in a window of @p size samples to measure a decay: the
/// energy measure is normalised to the window, so on a ring much longer than the window every level's point crowds
/// against its end whatever the decay rate (a 20 % slower decay moves it 0.04 %). Past 70 % the window is too short.
[[nodiscard]] inline bool measurable(std::size_t point, std::size_t size) {
	return static_cast<double>(point) <= 0.7 * static_cast<double>(size);
}

/// @brief The power spectrum of @p x, zero-padded to the next power of two of at least @p min_size: |X[k]|² for
/// k = 0 … n/2, by an iterative radix-2 FFT.
template <class T>
[[nodiscard]] std::vector<double> power_spectrum(std::span<const T> x, std::size_t min_size = 0) {
	std::size_t n = 1;
	while (n < std::max(x.size(), min_size)) {
		n <<= 1U;
	}
	std::vector<std::complex<double>> a(n);
	for (std::size_t i = 0; i < x.size(); ++i) {
		a[i] = static_cast<double>(x[i]);
	}
	for (std::size_t i = 1, j = 0; i < n; ++i) {
		std::size_t bit = n >> 1U;
		for (; (j & bit) != 0U; bit >>= 1U) {
			j ^= bit;
		}
		j ^= bit;
		if (i < j) {
			std::swap(a[i], a[j]);
		}
	}
	for (std::size_t len = 2; len <= n; len <<= 1U) {
		const double angle = -2.0 * std::numbers::pi / static_cast<double>(len);
		const std::complex<double> w_len{std::cos(angle), std::sin(angle)};
		for (std::size_t i = 0; i < n; i += len) {
			std::complex<double> w{1.0, 0.0};
			for (std::size_t k = 0; k < len / 2; ++k) {
				const std::complex<double> u = a[i + k];
				const std::complex<double> v = a[i + k + len / 2] * w;
				a[i + k] = u + v;
				a[i + k + len / 2] = u - v;
				w *= w_len;
			}
		}
	}
	std::vector<double> power(n / 2 + 1);
	for (std::size_t k = 0; k <= n / 2; ++k) {
		power[k] = std::norm(a[k]);
	}
	return power;
}

/// @brief The energy of @p x in octave bands from @p lowest_hz up to fs/2, in dB.
template <class T>
[[nodiscard]] std::vector<double> octave_bands_db(std::span<const T> x, double fs, double lowest_hz) {
	const std::vector<double> power = power_spectrum(x);
	const auto n = static_cast<double>((power.size() - 1) * 2);
	std::vector<double> bands;
	for (int octave = 0; lowest_hz * std::exp2(octave + 1) <= fs / 2.0 + 1e-9; ++octave) {
		const double lo = lowest_hz * std::exp2(octave);
		double e = 1e-30;
		for (std::size_t k = 1; k < power.size(); ++k) {
			const double hz = fs * static_cast<double>(k) / n;
			if (hz >= lo && hz < lo * 2.0) {
				e += power[k];
			}
		}
		bands.push_back(10.0 * std::log10(e));
	}
	return bands;
}

/// @brief The frequency of @p x's strongest spectral peak above @p above_hz, zero-padded to 2^16 and refined by a
/// parabola through the peak bin and its neighbours.
template <class T>
[[nodiscard]] double peak_hz(std::span<const T> x, double fs, double above_hz = 20.0) {
	const std::vector<double> power = power_spectrum(x, std::size_t{1} << 16U);
	const auto n = static_cast<double>((power.size() - 1) * 2);
	std::size_t best = 1;
	for (std::size_t k = 1; k + 1 < power.size(); ++k) {
		if (fs * static_cast<double>(k) / n >= above_hz && power[k] > power[best]) {
			best = k;
		}
	}
	const double a = std::log(power[best - 1] + 1e-300);
	const double b = std::log(power[best] + 1e-300);
	const double c = std::log(power[best + 1] + 1e-300);
	const double shift = 0.5 * (a - c) / (a - 2.0 * b + c);
	return fs * (static_cast<double>(best) + shift) / n;
}

/// @brief The power-weighted mean frequency of @p x between @p lo_hz and @p hi_hz.
template <class T>
[[nodiscard]] double centroid_hz(std::span<const T> x, double fs, double lo_hz, double hi_hz) {
	const std::vector<double> power = power_spectrum(x);
	const auto n = static_cast<double>((power.size() - 1) * 2);
	double weighted = 0.0;
	double total = 0.0;
	for (std::size_t k = 1; k < power.size(); ++k) {
		const double hz = fs * static_cast<double>(k) / n;
		if (hz >= lo_hz && hz < hi_hz) {
			weighted += hz * power[k];
			total += power[k];
		}
	}
	return total > 0.0 ? weighted / total : 0.0;
}

} // namespace deluge::dsp::test::analog_drum
