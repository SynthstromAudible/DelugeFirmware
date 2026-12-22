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

#include "dsp/stereo_sample.h"
#include "util/fixedpoint.h"
#include <cstdint>
#include <span>

// Stereo width: a stateless mid/side balance, for any stereo buffer (a sound's, a kit's or an audio clip's output, or
// the song's).

namespace deluge::dsp {

/// The width setting runs from -kMaxStereoWidth (mono) through 0 (unchanged) to kMaxStereoWidth (side doubled).
constexpr int32_t kMaxStereoWidth{25};

/// Scales the side (L - R) of the buffer by 1 + width / kMaxStereoWidth, in place.
///
/// The mid (L + R) comes out exactly as it went in at every width, so the mono sum never changes. Widening anything
/// panned off centre puts an inverted share of it in the other channel, which is what a wider side is.
///
/// The channels must stay within +/- 2^29, so that their difference and the widened result fit in 32 bits. The render
/// buffers sit far below that.
[[gnu::always_inline]] inline void renderStereoWidth(std::span<StereoSample> buffer, int32_t width) {
	if (width == 0) {
		return;
	}
	// width / kMaxStereoWidth as a q31, which multiply_32x32_rshift32 halves: just the half-side to add to L and take
	// from R. The product at the ends is 2^31 - 23, so it never overflows.
	const q31_t amount = width * (ONE_Q31 / kMaxStereoWidth);
	for (StereoSample& sample : buffer) {
		const q31_t delta = multiply_32x32_rshift32(sample.l - sample.r, amount);
		sample.l += delta;
		sample.r -= delta;
	}
}

} // namespace deluge::dsp
