/*
 * Copyright © 2026 Mark Adams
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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

/// A warble LFO saved without a version swung less than one does now, and less the faster it ran. Scaling its cables'
/// amounts down keeps an old sound's depth close to what it was.
namespace deluge::modulation::warble {

struct DepthScale {
	uint32_t phaseIncrement;
	double scale;
};

/// The old warble's swing over the new one's, measured at LFO speeds of about 0.54, 1.65, 5, 15, 46 and 139 Hz. Those
/// are rate knobs of about 21, 26, 31, 36, 41 and 46
constexpr std::array<DepthScale, 6> kDepthScales{{
    {52990, 1.00},
    {160636, 0.54},
    {486956, 0.30},
    {1476175, 0.19},
    {4474924, 0.13},
    {13565434, 0.09},
}};

/// How much to scale the depths of an old warble running at phaseIncrement by. Interpolates in log2 of the increment,
/// which the rate knob is linear in, and holds the end values outside the table.
inline double depthScale(uint32_t phaseIncrement) {
	if (phaseIncrement <= kDepthScales.front().phaseIncrement) {
		return kDepthScales.front().scale;
	}
	if (phaseIncrement >= kDepthScales.back().phaseIncrement) {
		return kDepthScales.back().scale;
	}
	auto above = std::upper_bound(kDepthScales.begin(), kDepthScales.end(), phaseIncrement,
	                              [](uint32_t i, DepthScale const& row) { return i < row.phaseIncrement; });
	auto below = above - 1;
	double fraction = std::log2(static_cast<double>(phaseIncrement) / below->phaseIncrement)
	                  / std::log2(static_cast<double>(above->phaseIncrement) / below->phaseIncrement);
	return below->scale + fraction * (above->scale - below->scale);
}

struct Rescaled {
	int32_t amount;
	/// How far to move the destination's knob to make up for the smaller offset a unipolar cable then adds
	int32_t knobShift;
};

/// A cable's amount with its effect scaled.
/// @param squared the amount is squared before use (pitch, delay rate)
inline Rescaled rescale(int32_t amount, double scale, bool squared, bool unipolar) {
	auto scaled = static_cast<int32_t>(std::lround(amount * (squared ? std::sqrt(scale) : scale)));
	if (!unipolar) {
		return {scaled, 0};
	}
	auto effect = [squared](double a) { return squared ? a * std::abs(a) / (uint32_t{1} << 31) : a; };
	// A unipolar cable's centre adds half its reach, and a full cable (2^30) reaches the knob's whole 2^32 span
	double shift = 2 * (effect(amount) - effect(scaled));
	return {scaled, static_cast<int32_t>(std::lround(std::clamp<double>(shift, std::numeric_limits<int32_t>::min(),
	                                                                    std::numeric_limits<int32_t>::max())))};
}

} // namespace deluge::modulation::warble
