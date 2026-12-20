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

#include "dsp/core/fast_math.h"
#include "dsp/core/neon_estimates.h"
#include <argon.hpp>

namespace deluge::dsp::fixed::physical {

/// The least stretch that moves a resonator's pitch: a cent sharp. Anything under it is left at pitch
/// (part.cpp's stretched_increment()).
inline constexpr float kStretchFloor = 0.000578f;

/// 2^x for one value, in NEON so it doesn't wait on the VFP's flags
[[gnu::always_inline]] inline float exp2_lane(float x) {
	Argon<float> result = fast_exp2(Argon<float>{x});
	return result.GetLane<0>();
}

/// @p x held to @p low .. @p high, by NEON's max then min, so it doesn't wait on a VFP compare as std::clamp would
[[gnu::always_inline]] inline float clamp_lane(float x, float low, float high) {
	return Argon<float>{x}.Max(Argon<float>{low}).Min(Argon<float>{high}).GetLane<0>();
}

/// 1 / @p x, by NEON's estimate and two Newton steps, so it doesn't hold the A9 up as a VFP divide would
[[gnu::always_inline]] inline float reciprocal_lane(float x) {
	return neon::reciprocal<2>(Argon<float>{x}).GetLane<0>();
}

/// A resonator's damping (its colour: 0 to 1 across its menu, a square law, as a level's) as log2(1000) / (T60 in
/// samples). Undamped it rings for 8 s, fully damped for 0.5 s: an octave shorter every 50 / 4 of the menu
[[gnu::always_inline]] inline float decay_rate(float damping) {
	constexpr float kLongest = 9.96578428f / (8.f * 44100.f); // log2(1000) over 8 s
	const Argon<float> level = Argon<float>{damping}.Max(Argon<float>{1e-12f}).Min(Argon<float>{1.f});
	const Argon<float> menu = level * neon::reciprocal_sqrt<1>(level); // the square law undone: the menu, 0 to 1
	Argon<float> rate = fast_exp2(menu * 4.f) * kLongest;
	return rate.GetLane<0>();
}

} // namespace deluge::dsp::fixed::physical