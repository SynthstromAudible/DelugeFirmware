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

#include "dsp/core/fixed_point.h"
#include "dsp/core/stereo_sample.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

/// @file
/// @brief A return rendered on its own, added into the mix, with the largest magnitude it held: how the engine runs the
/// reverb for as long as its own output is audible (main #5385).
namespace deluge::dsp::fixed {

/// @brief Adds @p source into @p dest frame by frame, wrapping as the reverbs' own adds do, so rendering a return on
/// its own and adding it gives what rendering it straight into @p dest would; returns the largest magnitude in
/// @p source.
/// @details A magnitude saturates, so Q31's minimum reads as its maximum. The loop is plain per-sample arithmetic the
/// compiler vectorizes.
/// @param source The return, Q31 frames.
/// @param dest The mix, added to in place; at least as long as @p source.
/// @return The largest magnitude in @p source, 0 for none.
[[nodiscard]] inline Q<31> mix_in_peak(std::span<const StereoSample> source, std::span<StereoSample> dest) {
	const auto magnitude = [](Q<31> sample) { return sample < Q<31>{} ? neg_sat(sample) : sample; };
	Q<31> peak{};
	const std::size_t n = std::min(source.size(), dest.size());
	for (std::size_t i = 0; i < n; ++i) {
		dest[i] += source[i];
		peak = std::max({peak, magnitude(source[i].l), magnitude(source[i].r)});
	}
	return peak;
}

} // namespace deluge::dsp::fixed
