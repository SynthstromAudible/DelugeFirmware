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
#pragma once

#include "dsp/core/fixed_point.h"
#include "dsp/core/fixed_point_neon.h"
#include "dsp/fixed/interpolation/limits.h" // kInterpolationMaxNumSamples
#include <argon.hpp>
#include <array>
#include <cstddef>
#include <cstdint>

namespace deluge::dsp::fixed {

/// Number of 8-lane int16 vectors that hold one interpolation window (kInterpolationMaxNumSamples taps).
inline constexpr std::size_t kSincWindowVectors = kInterpolationMaxNumSamples / Argon<int16_t>::lanes;

/// @brief One interpolation window: the @ref kInterpolationMaxNumSamples Q15 samples or kernel taps to weight, as
/// int16 vectors.
/// @details Built by aggregate initialisation, vector 0 first.
struct SincWindow {
	std::array<Q16Vec<15>, kSincWindowVectors> vectors; ///< The vectors, vector 0 first.

	/// @brief Vector @p i, less than @ref kSincWindowVectors.
	[[nodiscard, gnu::always_inline]] Q16Vec<15>& operator[](std::size_t i) { return vectors[i]; }
	/// @brief Vector @p i, less than @ref kSincWindowVectors.
	[[nodiscard, gnu::always_inline]] const Q16Vec<15>& operator[](std::size_t i) const { return vectors[i]; }
};

/// @brief Position a windowed-sinc kernel to sub-sample accuracy (argon).
///
/// @param kernel_row the first of two adjacent kernel rows — each @ref kInterpolationMaxNumSamples
/// Q15 taps, the next row one window later in memory. The kernel table is discretised into a fixed
/// number of sub-sample rows; this picks the lower one.
/// @param row_blend the Q15 fraction (`[0, 0x7FFF]`) to interpolate from @p kernel_row toward the
/// next row — i.e. the sub-sample position between the two table rows (`a + (b - a) · row_blend`).
/// @returns the blended kernel, ready to weight a sample window with @ref windowed_sinc_dot.
///
/// The difference wraps, its product with the blend saturates (`vqdmulh` by scalar), and the sum wraps.
[[gnu::always_inline]] inline SincWindow blend_sinc_kernel(const int16_t* kernel_row, int16_t row_blend) {
	const auto blend = Q16<15>::from_raw(row_blend);
	SincWindow kernel;
	for (std::size_t i = 0; i < kSincWindowVectors; ++i) {
		const auto row = Q16Vec<15>::from_raw(Argon<int16_t>::Load(kernel_row + i * Argon<int16_t>::lanes));
		const auto next_row = Q16Vec<15>::from_raw(
		    Argon<int16_t>::Load(kernel_row + kInterpolationMaxNumSamples + i * Argon<int16_t>::lanes));
		kernel[i] = add_wrap(row, mul_doubling_sat(sub_wrap(next_row, row), blend));
	}
	return kernel;
}

/// @brief Weight a sample window by a (already sub-sample-positioned) kernel (argon).
///
/// @param kernel a kernel from @ref blend_sinc_kernel.
/// @param samples the window to weight.
/// @returns the interpolated sample, Q30 of the window's Q15 samples: the dot product of @p kernel with @p samples,
/// each Q15 × Q15 product widened and summed wrapping (`vmlal.s16`), then the four lanes added (`sum_wrap`).
///
/// Split from @ref blend_sinc_kernel so a stereo consumer can blend the kernel once and apply it to
/// both channels (as the sample-playback Interpolator does).
[[gnu::always_inline]] inline Q<30> windowed_sinc_dot(const SincWindow& kernel, const SincWindow& samples) {
	auto accumulated = QVec<30>::splat(Q<30>::from_raw(0));
	for (std::size_t i = 0; i < kSincWindowVectors; ++i) {
		accumulated = mla_wide(mla_wide(accumulated, kernel[i].lo(), samples[i].lo()), kernel[i].hi(), samples[i].hi());
	}
	return sum_wrap(accumulated);
}

/// @brief Apply a windowed-sinc interpolation kernel to a sample window (argon; the shared core of
/// the wavetable render and the sample-playback Interpolator) — blend the kernel, then weight.
///
/// @param kernel_row the lower of the two adjacent kernel rows (see @ref blend_sinc_kernel).
/// @param row_blend the Q15 sub-sample position between the two rows.
/// @param samples the window to weight.
/// @returns the interpolated sample, Q30 of the window's Q15 samples.
///
/// Bit-identical to a hand-written NEON implementation; sinc_interpolation_spec pins it against a
/// raw-NEON reference.
[[gnu::always_inline]] inline Q<30> windowed_sinc_apply(const int16_t* kernel_row, int16_t row_blend,
                                                        const SincWindow& samples) {
	return windowed_sinc_dot(blend_sinc_kernel(kernel_row, row_blend), samples);
}

} // namespace deluge::dsp::fixed
