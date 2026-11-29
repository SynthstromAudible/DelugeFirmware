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

// Spectral helpers the warp specs share, in double.

#include "dsp/core/sample.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>

namespace warp_spec {

/// Magnitude of the DFT bin at @p freq (cycles per sample) over @p x, normalised so a unit-amplitude sine reads 1.
[[nodiscard]] inline double bin(std::span<const deluge::dsp::f32> x, double freq) {
	double re = 0.0;
	double im = 0.0;
	for (std::size_t i = 0; i < x.size(); ++i) {
		const double w = 2.0 * std::numbers::pi * freq * static_cast<double>(i);
		re += static_cast<double>(x[i]) * std::cos(w);
		im -= static_cast<double>(x[i]) * std::sin(w);
	}
	return 2.0 * std::hypot(re, im) / static_cast<double>(x.size());
}

/// The share of @p x's energy (DC removed) outside the harmonics of bin @p fundamental_bin, in dB. @p x must hold
/// whole cycles of every harmonic (x.size() a multiple of the period), so harmonics sit on bins and the rest is alias.
[[nodiscard]] inline double alias_db(std::span<const deluge::dsp::f32> x, std::size_t fundamental_bin) {
	const auto n = static_cast<double>(x.size());
	double total = 0.0;
	double mean = 0.0;
	for (deluge::dsp::f32 v : x) {
		total += static_cast<double>(v) * static_cast<double>(v);
		mean += static_cast<double>(v);
	}
	mean /= n;
	total -= n * mean * mean;
	double harmonic = 0.0;
	for (std::size_t k = fundamental_bin; 2 * k < x.size(); k += fundamental_bin) {
		const double a = bin(x, static_cast<double>(k) / n); // amplitude of a real sinusoid
		harmonic += 0.5 * a * a * n;                         // its energy over n samples
	}
	const double alias = std::max(total - harmonic, 1e-30);
	return 10.0 * std::log10(alias / total);
}

} // namespace warp_spec
