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
/// @brief Frame: one sample from each of N independent streams, interleaved; and a stereo frame and a two-lane Frame of
/// Q31, which share a layout, converted by bit cast.
export module deluge.dsp.core:frame;

import std.compat;
import :fixed_point;
import :stereo_pair;

export namespace deluge::dsp {

/// @brief N samples, one per lane: a block of frames is N independent streams interleaved, lane 0 first in each frame.
/// @details A trivially copyable aggregate whose layout is N @p T's in lane order, so `Frame<Q<31>, 2>` has a stereo
/// frame's layout, left in lane 0 (@ref to_frame and @ref to_stereo convert the two).
/// @tparam T The sample type: `Q<31>` for the fixed-point core.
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

export namespace deluge::dsp {

static_assert(sizeof(Frame<Q<31>, 2>) == sizeof(StereoSample) && alignof(Frame<Q<31>, 2>) == alignof(StereoSample)
                  && std::is_trivially_copyable_v<Frame<Q<31>, 2>>,
              "a two-lane frame of Q31 has a stereo frame's layout, so the two convert by bit cast");

/// @brief A stereo frame as two lanes: left in lane 0, right in lane 1, Q31 unchanged.
[[nodiscard]] [[gnu::always_inline]] constexpr Frame<Q<31>, 2> to_frame(StereoSample s) {
	return __builtin_bit_cast(Frame<Q<31>, 2>, s);
}

/// @brief Two lanes as a stereo frame: lane 0 to left, lane 1 to right, Q31 unchanged.
[[nodiscard]] [[gnu::always_inline]] constexpr StereoSample to_stereo(Frame<Q<31>, 2> f) {
	return __builtin_bit_cast(StereoSample, f);
}

} // namespace deluge::dsp
