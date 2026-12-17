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

#include "dsp/float/wavetable/quantise.h"
#include "dsp/core/sample.h"

#include <algorithm>
#include <argon.hpp>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::dsp::fp::wavetable {

namespace {

constexpr f32 kFullScale = 32767.f;
/// @brief 1.5 · 2^23: added and subtracted, it rounds any |x| < 2^22 to the nearest integer (ties to even).
constexpr f32 kRounder = 12582912.f;

/// @brief One sample's quantisation, as the vector lanes do it.
[[nodiscard]] int16_t quantise_one(f32 x, f32 scale) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32 clamped = std::clamp(x * scale, -kFullScale, kFullScale);
	const f32 rounded = (clamped + kRounder) - kRounder;
	return static_cast<int16_t>(rounded);
}

} // namespace

f32 peak_abs(std::span<const f32> samples) {
	using V = Argon<float>;
	const std::size_t whole = samples.size() & ~std::size_t{3};
	V acc{0.f};
	for (std::size_t n = 0; n < whole; n += 4) {
		acc = acc.Max(V::Load(samples.data() + n).Absolute());
	}
	std::array<f32, 4> lanes{};
	acc.StoreTo(lanes.data());
	f32 peak = std::max({lanes[0], lanes[1], lanes[2], lanes[3]});
	for (std::size_t n = whole; n < samples.size(); ++n) {
		peak = std::max(peak, std::fabs(samples[n]));
	}
	return peak;
}

void quantise(std::span<const f32> samples, f32 scale, std::span<int16_t> out) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using V = Argon<float>;
	assert(out.size() == samples.size());
	const std::size_t whole = samples.size() & ~std::size_t{3};
	const V low{-kFullScale};
	const V high{kFullScale};
	const V rounder{kRounder};
	for (std::size_t n = 0; n < whole; n += 4) {
		const V clamped = V::Load(samples.data() + n).Multiply(scale).Max(low).Min(high);
		const V rounded = clamped.Add(rounder).Subtract(rounder);
		rounded.ConvertTo<int32_t>().Narrow().StoreTo(out.data() + n);
	}
#pragma clang loop vectorize(disable) interleave(disable) // at most three samples
	for (std::size_t n = whole; n < samples.size(); ++n) {
		out[n] = quantise_one(samples[n], scale);
	}
}

} // namespace deluge::dsp::fp::wavetable
