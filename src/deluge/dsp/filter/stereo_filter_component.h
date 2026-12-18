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

#include <argon.hpp>
#include <array>
#include <cstdint>

namespace deluge::dsp::filter {

/// BasicFilterComponent (ladder_components.h) for a stereo pair, left and right in the two lanes of a NEON vector.
/// moveability is tan(f) / (1 + tan(f)), as there.
struct StereoFilterComponent {
	std::array<int32_t, 2> memory_{};

	void reset() { memory_ = {}; }

	/// First-order allpass
	[[gnu::always_inline]] int32x2_t doAPF(int32x2_t input, int32_t moveability) {
		int32x2_t memory = vld1_s32(memory_.data());
		int32x2_t diff = vsub_s32(input, memory);
		int32x2_t a = vqrdmulh_s32(diff, vdup_n_s32(moveability));
		int32x2_t b = vadd_s32(a, memory);
		vst1_s32(memory_.data(), vadd_s32(a, b));
		return vsub_s32(vshl_n_s32(b, 1), input);
	}

	/// First-order lowpass
	[[gnu::always_inline]] int32x2_t doFilter(int32x2_t input, int32_t moveability) {
		int32x2_t memory = vld1_s32(memory_.data());
		int32x2_t diff = vsub_s32(input, memory);
		int32x2_t a = vqrdmulh_s32(diff, vdup_n_s32(moveability));
		int32x2_t b = vadd_s32(a, memory);
		vst1_s32(memory_.data(), vadd_s32(b, a));
		return b;
	}
};

} // namespace deluge::dsp::filter
