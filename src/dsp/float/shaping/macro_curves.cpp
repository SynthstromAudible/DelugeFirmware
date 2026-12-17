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

#include "dsp/float/shaping/macro_curves.h"

#include "board_config.h"
#include "dsp/core/sample.h"
#include "dsp/float/math/detail.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace deluge::dsp::fp {

namespace detail {
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables): written once, by build_macro_curves().
// All-zero until build_macro_curves() fills them at run time, so the zeroed .sdram_bss section is legal.
PLACE_SDRAM_BSS std::array<f32, kWsCurves * kWsCurveSize> ws_curve_storage;
PLACE_SDRAM_BSS std::array<f32, kFoldCurves * kFoldCurveSize> fold_curve_storage;
bool macro_curves_built = false;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)
} // namespace detail

namespace {

constexpr double kPi = std::numbers::pi;

/// sin(π·x) for x in [0, 0.5]: a 14-term Taylor series.
[[nodiscard]] double sin_pi_quarter(double x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const double y = kPi * x;
	const double y2 = y * y;
	double s = 1.0;
	for (int n = 14; n >= 1; --n) {
		s = 1.0 - ((s * y2) / static_cast<double>((2 * n) * (2 * n + 1)));
	}
	return s * y;
}

/// sin(π·x) for any finite x: reduced to [0, 2), then to [0, 0.5] by the sine's symmetries.
[[nodiscard]] double sin_pi(double x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if (x < 0.0) {
		return -sin_pi(-x);
	}
	x = x - (2.0 * static_cast<double>(static_cast<int64_t>(x / 2.0)));
	if (x >= 1.0) {
		return -sin_pi(x - 1.0);
	}
	return sin_pi_quarter(x > 0.5 ? 1.0 - x : x);
}

/// cos(π·x) for any finite x.
[[nodiscard]] double cos_pi(double x) {
	return sin_pi(x + 0.5);
}

/// atan(x) for x in [0, 1]: two half-angle reductions, x/(1 + √(1 + x²)), bring x below tan(π/16), where a 20-term
/// Taylor series is exact to double precision.
[[nodiscard]] double atan_unit(double x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	for (int k = 0; k < 2; ++k) {
		x = x / (1.0 + std::sqrt(1.0 + (x * x)));
	}
	const double x2 = x * x;
	double s = 0.0;
	for (int n = 20; n >= 0; --n) {
		s = (1.0 / static_cast<double>((2 * n) + 1)) - (x2 * s);
	}
	return 4.0 * x * s;
}

/// atan(x) for any finite x.
[[nodiscard]] double atan_any(double x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if (x < 0.0) {
		return -atan_any(-x);
	}
	return x <= 1.0 ? atan_unit(x) : (kPi / 2.0) - atan_unit(1.0 / x);
}

/// acos(u) for u in [−1, 1]: 2·atan(√((1 − u)/(1 + u))), π at −1.
[[nodiscard]] double acos_any(double u) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if (u <= -1.0) {
		return kPi;
	}
	return 2.0 * atan_any(std::sqrt((1.0 - u) / (1.0 + u)));
}

/// tan(y) for |y| ≤ 0.49π.
[[nodiscard]] double tan_any(double y) {
	if (y == 0.0) {
		return 0.0;
	}
	return y < 0.0 ? -fp::detail::tan_pi(-y / kPi) : fp::detail::tan_pi(y / kPi);
}

constexpr std::size_t kHalf = 128; ///< lookup_tables.py's WAVESHAPER_SIZE for the waveshaper.

/// Writes waveshaper curve @p c from @p formula over x = k/128, k = 0 … 128, as lookup_tables.py's flip(): its odd
/// extension, times 32767/32768.
template <class F>
void write_ws(std::size_t c, F formula) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	f32* out = detail::ws_curve_storage.data() + (c * kWsCurveSize);
	for (std::size_t k = 0; k <= kHalf; ++k) {
		const double v = formula(static_cast<double>(k) / static_cast<double>(kHalf)) * (32767.0 / 32768.0);
		out[kHalf - k] = static_cast<f32>(-v);
		out[kHalf + k] = static_cast<f32>(v);
	}
}

/// lookup_tables.py's deadband() of one value.
[[nodiscard]] double deadband(double v_in, double r_in, double r_load) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	constexpr double kFeedback = 150.0e3;
	constexpr double kSaturation = 10.47;
	double v_out = -kFeedback / r_in * v_in;
	v_out = v_out >= kSaturation ? kSaturation : v_out;
	v_out = v_out < -kSaturation ? -kSaturation : v_out;
	return ((v_in * kFeedback * r_load) + (v_out * r_in * r_load))
	       / ((kFeedback * r_load) + (r_in * r_load) + (r_in * kFeedback));
}

/// lookup_tables.py's fold_2 before its normalisation, at x.
[[nodiscard]] double fold_two_at(double x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const double v_in = x * 12.0;
	const double stage_1 = deadband(v_in, 10e3, 100e3);
	const double stage_2 = deadband(v_in, 49.9e3, 44.2e3);
	const double stage_3 = deadband(v_in, 91e3, 18e3);
	const double stage_4 = deadband(v_in, 30e3, 71.4e3);
	const double stage_5 = deadband(v_in, 68e3, 33.0e3);
	const double stage_45 = ((-33.0 / 71.4 * stage_4) - (33.0 / 33.0 * stage_5)) - (33.0 / 240.0 * v_in);
	const double sum = (((-150.0 / 100.0 * stage_1) - (150.0 / 44.2 * stage_2)) - (150.0 / 18.0 * stage_3))
	                   - (150.0 / 33.0 * stage_45);
	return 0.7 * sum / (0.3 + std::fabs(sum));
}

/// The wavefolder curves' x at point @p k: k/256 − 1, the last point repeating the one before it.
[[nodiscard]] double fold_x(std::size_t k) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const std::size_t at = std::min(k, kFoldCurveSize - 2);
	return (static_cast<double>(at) / 256.0) - 1.0;
}

/// lookup_tables.py's fold before its normalisation, at x: a sine fold windowed into an arctangent.
[[nodiscard]] double fold_at(double x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const double window = fp::detail::exp_negative(8.0 * x * x); // exp(−4x²)²
	return (sin_pi(8.0 * x) * window) + (atan_any(3.0 * x) * (1.0 - window));
}

} // namespace

void build_macro_curves() {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if (detail::macro_curves_built) {
		return;
	}
	// The waveshaper curves. Their scale is the largest of atan(8·cos(πx)) over the 129 points: its value at x = 0.
	double scale = 0.0;
	for (std::size_t k = 0; k <= kHalf; ++k) {
		scale = std::max(scale, atan_any(8.0 * cos_pi(static_cast<double>(k) / static_cast<double>(kHalf))));
	}
	write_ws(0, [scale](double x) { return acos_any(tan_any(scale * (1.0 - (2.0 * x))) / 8.0) / kPi; });
	write_ws(1, [](double x) { return acos_any(1.0 - (2.0 * x)) / kPi; });
	write_ws(2, [](double x) { return x; });
	write_ws(3, [](double x) {
		const double fade_crop = std::min(1.0, 4.0 - (4.0 * x));
		return (1.0 - cos_pi(x * 1.5)) * (1.0 - cos_pi(fade_crop)) / 4.5;
	});
	write_ws(4, [](double x) { return sin_pi(x * 1.5); });

	// The wavefolder curves, over x = k/256 − 1, the last point repeating the one before it: a pass for their peaks,
	// then one writing each point over its peak. The points are computed twice rather than kept, which would take
	// two kFoldCurveSize arrays of doubles (8 KB) of stack, past the placement check's frame limit.
	double fold_peak = 0.0;
	double fold_two_peak = 0.0;
	for (std::size_t k = 0; k < kFoldCurveSize; ++k) {
		const double x = fold_x(k);
		fold_peak = std::max(fold_peak, std::fabs(fold_at(x)));
		const double two = fold_two_at(x);
		fold_two_peak = k == 0 ? two : std::max(fold_two_peak, two);
	}
	for (std::size_t k = 0; k < kFoldCurveSize; ++k) {
		const double x = fold_x(k);
		detail::fold_curve_storage[k] = static_cast<f32>(fold_at(x) / fold_peak);
		detail::fold_curve_storage[kFoldCurveSize + k] = static_cast<f32>(fold_two_at(x) / fold_two_peak);
	}
	detail::macro_curves_built = true;
}

} // namespace deluge::dsp::fp
