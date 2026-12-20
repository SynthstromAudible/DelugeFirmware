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

/// @file
/// @brief StereoPair<T>: a left/right pair, the one stereo shape of the DSP core.
namespace deluge::dsp {

/// @brief A left/right pair of @p T: one stereo frame (StereoSample, of Q<31>), a vector of frames per channel
/// (StereoVector, of QVec<31>), or the two outputs a stereo-output kernel's step returns.
/// @details A trivial aggregate of two @p T, left first. It carries only value semantics: a named mono constructor
/// and the pair's addition, which wraps per channel where @p T's `add_wrap` does; everything that operates on frames
/// (panning, VCA, mixing) is a free function or a component, so the data stays decoupled from the DSP.
/// @tparam T The channel type.
template <class T>
struct StereoPair {
	T l; ///< The left channel (or a stereo kernel's first output).
	T r; ///< The right channel (or its second output).

	/// @brief A pair with both channels set to @p mono.
	[[nodiscard]] static constexpr StereoPair from_mono(T mono) { return {.l = mono, .r = mono}; }

	/// @brief @p a + @p b in each channel: add_wrap per channel, a frame's mix.
	/// @param a The first pair.
	/// @param b The second.
	/// @return Their sum.
	[[nodiscard]] friend constexpr StereoPair operator+(StereoPair a, StereoPair b)
	requires requires(T x) { add_wrap(x, x); }
	{
		return {.l = add_wrap(a.l, b.l), .r = add_wrap(a.r, b.r)};
	}

	/// @brief Adds @p rhs in each channel: add_wrap per channel.
	/// @param rhs The pair to add.
	/// @return This pair.
	constexpr StereoPair& operator+=(StereoPair rhs)
	requires requires(T x) { add_wrap(x, x); }
	{
		l = add_wrap(l, rhs.l);
		r = add_wrap(r, rhs.r);
		return *this;
	}
};

} // namespace deluge::dsp
