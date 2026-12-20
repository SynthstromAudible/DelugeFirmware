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

#include "dsp/core/fixed_point_names.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

/// @file
/// @brief What the analog drum kernels' specs share: an output digest, the conversions to MI's 16-bit units (one
/// MI LSB is 2^-15 of full scale: raw 4096 at Q27, 65536 at Q31), and the gaps the sample-close checks measure.
namespace deluge::dsp::test::analog_drum {

/// One MI LSB at Q27.
inline constexpr int32_t kLsbQ27 = 1 << 12;
/// One MI LSB at Q31.
inline constexpr int32_t kLsbQ31 = 1 << 16;

/// @brief FNV-1a over the output words.
[[nodiscard]] inline uint32_t digest(std::span<const int32_t> out) {
	uint32_t h = 2166136261U;
	for (const int32_t x : out) {
		h = (h ^ static_cast<uint32_t>(x)) * 16777619U;
	}
	return h;
}

/// @brief The raw words of @p v.
template <int F>
[[nodiscard]] std::vector<int32_t> raws(std::span<const Q<F>> v) {
	std::vector<int32_t> out(v.size());
	std::ranges::transform(v, out.begin(), [](Q<F> x) { return x.raw(); });
	return out;
}

/// @brief A Q27 sample in MI units, as a real number (no rounding).
[[nodiscard]] inline double mi_units(Q<27> x) {
	return static_cast<double>(x.raw()) / kLsbQ27;
}
/// @brief A Q31 sample in MI units, as a real number (no rounding).
[[nodiscard]] inline double mi_units(Q<31> x) {
	return static_cast<double>(x.raw()) / kLsbQ31;
}

/// @brief A level in MI units as Q27.
[[nodiscard]] inline Q<27> from_mi(int32_t v) {
	return Q<27>::from_raw(v * kLsbQ27);
}

/// @brief The largest |a[i] − b[i]|, in MI LSBs, over the shorter of the two.
template <class A, class B>
[[nodiscard]] double max_gap(std::span<const A> a, std::span<const B> b) {
	double worst = 0.0;
	const std::size_t n = std::min(a.size(), b.size());
	for (std::size_t i = 0; i < n; ++i) {
		worst = std::max(worst, std::fabs(static_cast<double>(a[i]) - static_cast<double>(b[i])));
	}
	return worst;
}

/// @brief The first index after @p from at which |x| stays below @p threshold for good (x.size() if never).
template <class T>
[[nodiscard]] std::size_t settles_below(std::span<const T> x, double threshold, std::size_t from = 0) {
	std::size_t last_above = from;
	for (std::size_t i = from; i < x.size(); ++i) {
		if (std::fabs(static_cast<double>(x[i])) >= threshold) {
			last_above = i + 1;
		}
	}
	return last_above;
}

} // namespace deluge::dsp::test::analog_drum
