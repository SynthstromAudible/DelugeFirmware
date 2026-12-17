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

#include "dsp/float/physical/voicing.h"

#include "dsp/core/sample.h"
#include "dsp/float/math/detail.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace deluge::dsp::fp::voicing {

namespace {

constexpr std::size_t kTableSize = 257;
using Table = std::array<f32, kTableSize>;

/// e^x for x >= 0, libm-free.
[[nodiscard]] double exp_positive(double x) {
	return 1.0 / fp::detail::exp_negative(x);
}

/// cos(π·x) for x in [0, 1], libm-free: a 14-term Taylor series in π·x on [0, π/2], the upper half by symmetry.
[[nodiscard]] double cos_pi(double x) {
	if (x > 0.5) {
		return -cos_pi(1.0 - x);
	}
	const double y = std::numbers::pi * x;
	const double y2 = y * y;
	double c = 1.0;
	for (int n = 14; n >= 1; --n) {
		c = 1.0 - ((c * y2) / static_cast<double>((2 * n - 1) * (2 * n)));
	}
	return c;
}

/// sin(π·x) for x in [0, 0.5], libm-free: a 14-term Taylor series.
[[nodiscard]] double sin_pi(double x) {
	const double y = std::numbers::pi * x;
	const double y2 = y * y;
	double s = 1.0;
	for (int n = 14; n >= 1; --n) {
		s = 1.0 - ((s * y2) / static_cast<double>((2 * n) * (2 * n + 1)));
	}
	return s * y;
}

/// atan(x) for x in [0, 1], libm-free: two half-angle reductions, x/(1 + √(1 + x²)), bring x below tan(π/16), where a
/// 20-term Taylor series is exact to double precision. (√ is correctly rounded everywhere.)
[[nodiscard]] double atan_unit(double x) {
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

/// MI's resources/lookup_tables.py's stiffness table.
[[nodiscard]] Table make_stiffness() {
	Table t{};
	for (std::size_t i = 0; i < kTableSize; ++i) {
		double g = static_cast<double>(i) / 256.0;
		double v = 0.0;
		if (g < 0.25) {
			v = -(0.25 - g) * 0.25;
		}
		else if (g < 0.3) {
			v = 0.0;
		}
		else if (g < 0.9) {
			g = (g - 0.3) / 0.6;
			v = (0.01 * exp_positive(g * 2.005 * std::numbers::ln10)) - 0.01;
		}
		else {
			g = (g - 0.9) / 0.1;
			v = 1.5 - (cos_pi(g * g) / 2.0);
		}
		t[i] = static_cast<f32>(v);
	}
	t[kTableSize - 1] = 2.f;
	t[kTableSize - 2] = 2.f;
	return t;
}

/// MI's resources/lookup_tables.py's 4_decades table: 10^(4i/256).
[[nodiscard]] Table make_four_decades() {
	Table t{};
	for (std::size_t i = 0; i < kTableSize; ++i) {
		t[i] = static_cast<f32>(exp_positive(4.0 * (static_cast<double>(i) / 256.0) * std::numbers::ln10));
	}
	return t;
}

/// MI's resources/lookup_tables.py's svf_shift table: 2·atan(1/ratio)/(2π), ratio = 2^(i/12).
[[nodiscard]] Table make_svf_shift() {
	Table t{};
	for (std::size_t i = 0; i < kTableSize; ++i) {
		const double ratio = exp_positive((static_cast<double>(i) / 12.0) * std::numbers::ln2);
		t[i] = static_cast<f32>(atan_unit(1.0 / ratio) / std::numbers::pi);
	}
	return t;
}

// Built by build_tables(), at boot and off the audio tier, as the saw bands are; read-only after.
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
Table stiffness_table{};
Table four_decades_table{};
Table svf_shift_table{};
bool tables_built = false;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

/// MI's Interpolate: the table at @p index · @p size, linearly; clamped to the table (NaN takes its start).
[[nodiscard]] f32 interpolate(const Table& table, f32 index, f32 size) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32 position = std::min(index >= 0.f ? index : 0.f, 1.f) * size;
	const auto integral = static_cast<std::size_t>(position);
	if (integral >= kTableSize - 1) {
		return table[kTableSize - 1];
	}
	const f32 fractional = position - static_cast<f32>(integral);
	return table[integral] + ((table[integral + 1] - table[integral]) * fractional);
}

} // namespace

void build_tables() {
	if (tables_built) {
		return;
	}
	stiffness_table = make_stiffness();
	four_decades_table = make_four_decades();
	svf_shift_table = make_svf_shift();
	tables_built = true;
}

f32 stiffness_curve(f32 structure) {
	assert(tables_built);
	return interpolate(stiffness_table, structure, 256.f);
}

f32 four_decades(f32 x) {
	assert(tables_built);
	return interpolate(four_decades_table, x, 256.f);
}

f32 svf_shift(f32 cutoff_semitones) {
	assert(tables_built);
	return interpolate(svf_shift_table, cutoff_semitones / 256.f, 256.f);
}

f32 semitones_to_ratio(f32 semitones) {
	// NaN takes 0 semitones, a ratio of 1.
	const double x = !std::isnan(semitones) ? static_cast<double>(semitones) * (std::numbers::ln2 / 12.0) : 0.0;
	return static_cast<f32>(x >= 0.0 ? exp_positive(x) : fp::detail::exp_negative(-x));
}

SpreadGains spread_gains(f32 spread) {
	const auto s = static_cast<double>(detail::unit(spread));
	// θ = (1 − s)·π/4 = π·u with u = (1 − s)/4 in [0, 1/4].
	const double u = (1.0 - s) / 4.0;
	const auto near = static_cast<f32>(cos_pi(u));
	// At the centre the two sides are one value, so a centred mode is exactly mono.
	const auto far = s == 0.0 ? near : static_cast<f32>(sin_pi(u));
	return {.near = near, .far = far};
}

} // namespace deluge::dsp::fp::voicing
