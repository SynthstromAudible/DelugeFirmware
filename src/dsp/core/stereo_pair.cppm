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
module;

#include <cstddef>

/// @file
/// @brief StereoPair<T>: a left/right pair, the one stereo shape of the DSP core.
export module deluge.dsp.core:stereo_pair;

import std.compat;
import :fixed_point;

export namespace deluge::dsp {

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

export namespace deluge::dsp {

/// @brief One interleaved stereo audio frame: a left/right pair of Q31 samples.
using StereoSample = StereoPair<Q<31>>;

static_assert(std::is_standard_layout_v<StereoSample> && sizeof(StereoSample) == 2 * sizeof(std::int32_t)
                  && offsetof(StereoSample, l) == 0 && offsetof(StereoSample, r) == sizeof(std::int32_t),
              "a block of StereoSample frames is an interleaved array of q31, left first");

/// @brief A mono sample panned to a stereo frame: each channel is @p mono scaled by its amplitude.
/// @details Q31 × Q30 is Q29 (`smmul`), reformatted to Q31 by `<< 2`, wrapping. Accumulate with `+=`.
/// @param mono the sample.
/// @param amp_l the left channel's amplitude: unity is 1.0.
/// @param amp_r the right channel's amplitude: unity is 1.0.
[[nodiscard, gnu::always_inline]] inline StereoSample panned_mono(Q<31> mono, Q<30> amp_l, Q<30> amp_r) {
	return {.l = mul_as_wrap<Q<31>>(mono, amp_l), .r = mul_as_wrap<Q<31>>(mono, amp_r)};
}

/// @brief A stereo sample with each channel scaled by its amplitude, as @ref panned_mono. Accumulate with `+=`.
/// @param left the left channel.
/// @param right the right channel.
/// @param amp_l the left channel's amplitude: unity is 1.0.
/// @param amp_r the right channel's amplitude: unity is 1.0.
[[nodiscard, gnu::always_inline]] inline StereoSample panned_stereo(Q<31> left, Q<31> right, Q<30> amp_l, Q<30> amp_r) {
	return {.l = mul_as_wrap<Q<31>>(left, amp_l), .r = mul_as_wrap<Q<31>>(right, amp_r)};
}

} // namespace deluge::dsp
