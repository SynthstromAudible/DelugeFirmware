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

#include "dsp/core/sample.h"
#include "dsp/core/types.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <vector>

/// @file
/// @brief Spectra for the character checks: a Hann-windowed magnitude spectrum by a direct DFT in double, and the
/// harmonic and alias levels read from it.
/// @details The checks place their fundamentals on whole bins (f0 = k/n of the sample rate), so every harmonic sits on
/// a bin and the window's main lobe (± 2 bins) is all it leaks; what lies further from every harmonic is aliasing.
namespace deluge::dsp::test::spectrum {

/// @brief The magnitudes of bins 0 … n/2 of @p x under a Hann window, each scaled so a full-scale sine on a bin
/// reads 1.
/// @pre @p x has at most 8192 samples.
[[nodiscard]] inline std::vector<double> magnitude_spectrum(std::span<const f32> x) {
	const std::size_t n = x.size();
	assert(n > 0 && n <= 8192);
	std::vector<double> w(n);
	std::vector<double> cosine(n);
	std::vector<double> sine(n);
	for (std::size_t i = 0; i < n; ++i) {
		const double a = 2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n);
		w[i] = static_cast<double>(x[i]) * (0.5 - (0.5 * std::cos(a)));
		cosine[i] = std::cos(a);
		sine[i] = std::sin(a);
	}
	std::vector<double> m(n / 2 + 1);
	for (std::size_t k = 0; k < m.size(); ++k) {
		double re = 0.0;
		double im = 0.0;
		std::size_t index = 0;
		for (std::size_t i = 0; i < n; ++i) {
			re += w[i] * cosine[index];
			im -= w[i] * sine[index];
			index += k;
			if (index >= n) {
				index -= n;
			}
		}
		// The Hann window's coherent gain is 1/2, and a real sine puts half its amplitude in each half.
		m[k] = 4.0 * std::sqrt((re * re) + (im * im)) / static_cast<double>(n);
	}
	return m;
}

/// @brief The bin of the largest magnitude above DC.
[[nodiscard]] inline std::size_t peak_bin(const std::vector<double>& m) {
	return static_cast<std::size_t>(std::max_element(m.begin() + 1, m.end()) - m.begin());
}

/// @brief The frequency, in Hz at @p fs, of the largest peak, refined by a parabola through its bin and neighbours.
[[nodiscard]] inline double peak_hz(const std::vector<double>& m, double fs) {
	const std::size_t k = peak_bin(m);
	const double n = 2.0 * static_cast<double>(m.size() - 1);
	if (k == 0 || k + 1 >= m.size()) {
		return static_cast<double>(k) * fs / n;
	}
	const double a = std::log(m[k - 1] + 1e-300);
	const double b = std::log(m[k] + 1e-300);
	const double c = std::log(m[k + 1] + 1e-300);
	const double offset = 0.5 * (a - c) / (a - (2.0 * b) + c);
	return (static_cast<double>(k) + offset) * fs / n;
}

/// @brief The frequency, in Hz at @p fs, of the largest peak between @p lo_hz and @p hi_hz, refined by a parabola
/// through its bin and neighbours: a fundamental where the harmonics above it may be as loud (a ringing resonator).
[[nodiscard]] inline double peak_hz_between(const std::vector<double>& m, double fs, double lo_hz, double hi_hz) {
	const double n = 2.0 * static_cast<double>(m.size() - 1);
	const auto lo = std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(lo_hz * n / fs)));
	const auto hi = std::min(m.size() - 2, static_cast<std::size_t>(std::floor(hi_hz * n / fs)));
	std::size_t k = lo;
	for (std::size_t i = lo; i <= hi; ++i) {
		if (m[i] > m[k]) {
			k = i;
		}
	}
	const double a = std::log(m[k - 1] + 1e-300);
	const double b = std::log(m[k] + 1e-300);
	const double c = std::log(m[k + 1] + 1e-300);
	const double offset = 0.5 * (a - c) / (a - (2.0 * b) + c);
	return (static_cast<double>(k) + offset) * fs / n;
}

/// @brief The level, in dB re full scale, of harmonic @p h of a fundamental on bin @p f0_bins: the largest magnitude
/// within one bin of h·f0, 0 past Nyquist.
[[nodiscard]] inline double harmonic_db(const std::vector<double>& m, double f0_bins, std::size_t h) {
	const auto centre = static_cast<std::size_t>(std::llround(f0_bins * static_cast<double>(h)));
	double peak = 1e-300;
	for (std::size_t k = centre == 0 ? 0 : centre - 1; k <= centre + 1 && k < m.size(); ++k) {
		peak = std::max(peak, m[k]);
	}
	return 20.0 * std::log10(peak);
}

/// @brief The largest bin more than 3 bins from every harmonic of a fundamental on bin @p f0_bins (DC's neighbourhood
/// excluded), in dB relative to the fundamental: the alias floor.
[[nodiscard]] inline double alias_floor_db(const std::vector<double>& m, double f0_bins) {
	double worst = 1e-300;
	for (std::size_t k = 4; k < m.size(); ++k) {
		const double h = std::round(static_cast<double>(k) / f0_bins);
		if (h >= 1.0 && std::fabs(static_cast<double>(k) - (h * f0_bins)) <= 3.0) {
			continue;
		}
		worst = std::max(worst, m[k]);
	}
	return (20.0 * std::log10(worst)) - harmonic_db(m, f0_bins, 1);
}

/// @brief The level, in dB re full scale, of the band [@p lo_bin, @p hi_bin): the root of its summed powers.
[[nodiscard]] inline double band_db(const std::vector<double>& m, std::size_t lo_bin, std::size_t hi_bin) {
	double power = 1e-300;
	for (std::size_t k = lo_bin; k < hi_bin && k < m.size(); ++k) {
		power += m[k] * m[k];
	}
	return 10.0 * std::log10(power);
}

} // namespace deluge::dsp::test::spectrum
