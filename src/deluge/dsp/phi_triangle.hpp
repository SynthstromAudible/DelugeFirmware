/*
 * Copyright © 2024-2025 Owlet Records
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
 * --- Additional terms under GNU GPL version 3 section 7 ---
 * This file requires preservation of the above copyright notice and author attribution
 * in all copies or substantial portions of this file.
 */

#pragma once

#include <cstdint>
#include <numbers>

/// Golden-ratio (φ) power constants, used to drive several triangle oscillators at irrational frequency
/// ratios so that they never line up, giving quasi-periodic parameter movement with no exact repetition.
/// Only the powers used by the multiband compressor's Character and Vibe controls are kept here.
namespace deluge::dsp::phi {

constexpr float kPhi025 = 1.1271566f;                 // φ^0.25
constexpr float kPhi033 = 1.1746627f;                 // φ^0.33
constexpr float kPhi050 = 1.2720196f;                 // φ^0.5
constexpr float kPhi067 = 1.3871872f;                 // φ^0.67
constexpr float kPhi075 = 1.4352958f;                 // φ^0.75
constexpr float kPhi100 = std::numbers::phi_v<float>; // φ
constexpr float kPhi150 = 2.0581710f;                 // φ^1.5
constexpr float kPhi225 = 2.9603110f;                 // φ^2.25
constexpr float kPhi300 = 4.2360680f;                 // φ^3
constexpr float kPhi325 = 4.7742114f;                 // φ^3.25
constexpr float kPhi350 = 5.3884156f;                 // φ^3.5
constexpr float kPhi360 = 5.7067284f;                 // φ^3.6
constexpr float kPhi375 = 6.0409418f;                 // φ^3.75
constexpr float kPhi385 = 6.4408314f;                 // φ^3.85
constexpr float kPhi400 = 6.8541020f;                 // φ^4

/// Wrap a phase to [0, 1). Takes a double so large phase offsets keep their fractional precision.
[[gnu::always_inline]] inline float wrapPhase(double phase) {
	// Truncation rounds toward zero, so step negative non-integers down by one to get the floor
	auto truncated = static_cast<int64_t>(phase);
	double floored = (phase < 0.0 && phase != static_cast<double>(truncated)) ? static_cast<double>(truncated - 1)
	                                                                          : static_cast<double>(truncated);
	return static_cast<float>(phase - floored);
}

} // namespace deluge::dsp::phi
