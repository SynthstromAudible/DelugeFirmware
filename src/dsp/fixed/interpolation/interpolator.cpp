/*
 * Copyright © 2020-2026 Synthstrom Audible Limited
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
#include "dsp/fixed/interpolation/interpolator.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/fixed/interpolation/limits.h"
#include "dsp/fixed/interpolation/sinc_interpolation.h"   // SincWindow, blend_sinc_kernel, windowed_sinc_dot
#include "dsp/fixed/interpolation/windowed_sinc_kernel.h" // kWindowedSincKernel
#include <argon.hpp>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace deluge::dsp::fixed {

namespace {
/// Load one tap window (a @ref Interpolator channel buffer) into the int16 argon vectors @ref windowed_sinc_dot wants.
[[gnu::always_inline]] inline SincWindow load_window(const int16_t* buffer) {
	SincWindow window;
	for (size_t i = 0; i < kSincWindowVectors; ++i) {
		window[i] = Q16Vec<15>::from_raw(Argon<int16_t>::Load(&buffer[i * Argon<int16_t>::lanes]));
	}
	return window;
}
} // namespace

StereoSample Interpolator::interpolate(std::size_t channels, int32_t which_kernel, uint32_t osc_pos) const {
	constexpr size_t kNumBitsInTableSize = 8;
	constexpr size_t kRshiftAmount = ((24 + kInterpolationMaxNumSamplesMagnitude) - 16 - kNumBitsInTableSize + 1);

	uint32_t rshifted;
	if constexpr (kRshiftAmount >= 0) {
		rshifted = osc_pos >> kRshiftAmount;
	}
	else {
		rshifted = osc_pos << (-kRshiftAmount);
	}

	int16_t strength2 = rshifted & std::numeric_limits<int16_t>::max();
	const auto progress_small =
	    static_cast<int32_t>(osc_pos >> (24 + kInterpolationMaxNumSamplesMagnitude - kNumBitsInTableSize));

	// Position the (shared) kernel to sub-sample accuracy once, then weight each channel's window with it.
	const int16_t* kernel_row = kWindowedSincKernel.variant(which_kernel) + progress_small * kSincKernelTaps;
	SincWindow kernel = blend_sinc_kernel(kernel_row, strength2);

	// Each window's Q30 dot product, its word read as the Q31 sample.
	StereoSample output;
	output.l = reinterpret_bits<Q<31>>(windowed_sinc_dot(kernel, load_window(buffer_l_.data())));
	if (channels == 2) {
		output.r = reinterpret_bits<Q<31>>(windowed_sinc_dot(kernel, load_window(buffer_r_.data())));
	}
	return output;
}

StereoSample Interpolator::interpolate_linear(std::size_t channels, uint32_t phase) const {
	StereoSample output;
	int16_t strength2 = phase >> 9;
	int16_t strength1 = std::numeric_limits<int16_t>::max() - strength2; // inverse

	// The 16-bit samples times their Q15 strengths, summed: integer products, read as the Q31 sample.
	output.l = Q<31>::from_raw((buffer_l_[1] * strength1) + (buffer_l_[0] * strength2));
	if (channels == 2) {
		output.r = Q<31>::from_raw((buffer_r_[1] * strength1) + (buffer_r_[0] * strength2));
	}
	return output;
}

} // namespace deluge::dsp::fixed
