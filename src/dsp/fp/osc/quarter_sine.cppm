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

/// @file
/// @brief The sine table the band-limited set builders sum from, made without a library function.
export module deluge.dsp.fp.osc:quarter_sine;

import std.compat;
import :saw_bands;

namespace deluge::dsp::fp::detail {

/// @brief A quarter of the band size: the sine table's last index.
inline constexpr std::size_t kQuarter = kSawBandSize / 4;

/// @brief cos and sin of 2π/kSawBandSize, as the nearest doubles.
inline constexpr double kStepCos = 0.9999952938095762;
/// @brief See @ref kStepCos.
inline constexpr double kStepSin = 0.003067956762965976;

/// @brief sin(2π k / kSawBandSize) for k = 0 … kSawBandSize / 4, from basic double arithmetic only.
/// @details Rotating (cos, sin) by the step angle k times accumulates a rounding error of about k · 1e-16, so every
/// entry is within 1e-13 of the true sine; the top entry is set to its exact value, 1. About 4 KB: a builder makes one
/// on its stack for its one build.
struct QuarterSine {
	std::array<double, kQuarter + 1> value{}; ///< The quarter cycle.

	constexpr QuarterSine() {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		double c = 1.0;
		double s = 0.0;
		for (std::size_t k = 1; k < kQuarter; ++k) {
			const double next_c = (c * kStepCos) - (s * kStepSin);
			const double next_s = (s * kStepCos) + (c * kStepSin);
			c = next_c;
			s = next_s;
			value[k] = s;
		}
		value[kQuarter] = 1.0;
	}

	/// @brief sin(2π k / kSawBandSize) for any k below kSawBandSize, by the sine's symmetries.
	[[nodiscard]] constexpr double at(std::size_t k) const {
		if (k >= kSawBandSize / 2) {
			return -at(k - (kSawBandSize / 2));
		}
		return value[k <= kQuarter ? k : (kSawBandSize / 2) - k];
	}
};

} // namespace deluge::dsp::fp::detail
