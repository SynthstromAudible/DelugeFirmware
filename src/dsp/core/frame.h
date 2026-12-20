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

import std.compat;

/// @file
/// @brief Frame: one sample from each of N independent streams, interleaved.
namespace deluge::dsp {

/// @brief N samples, one per lane: a block of frames is N independent streams interleaved, lane 0 first in each frame.
/// @details A trivially copyable aggregate whose layout is N @p T's in lane order, so `Frame<Q<31>, 2>` has a stereo
/// frame's layout, left in lane 0 (stereo_frame.h converts the two).
/// @tparam T The sample type: q31 for the fixed-point core.
/// @tparam N The number of lanes. At least 1.
template <class T, std::size_t N>
requires(N >= 1)
struct Frame {
	// A built-in array, not std::array: the layout is the N samples alone, as an interleaved block requires.
	// NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays)
	T lane[N]; ///< The samples, lane 0 first.

	/// @brief Lane @p i's sample. @p i is less than N.
	[[nodiscard]] [[gnu::always_inline]] constexpr T& operator[](std::size_t i) { return lane[i]; }
	/// @brief Lane @p i's sample. @p i is less than N.
	[[nodiscard]] [[gnu::always_inline]] constexpr const T& operator[](std::size_t i) const { return lane[i]; }
};

} // namespace deluge::dsp
