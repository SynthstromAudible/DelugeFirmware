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
/// @brief The pitch shifter's input history sizes.
export module deluge.dsp.fixed.pitch_shift:limits;

import std.compat;

export namespace deluge::dsp::fixed::pitch_shift {

/// log2 of the input samples one percussiveness value covers. Smaller didn't help; 9 lost fast percussive details.
inline constexpr int32_t kPercBufferReductionMagnitude = 7;
/// The input samples one percussiveness value covers.
inline constexpr int32_t kPercBufferReductionSize = 1 << kPercBufferReductionMagnitude;
/// The live input's raw history, in frames.
inline constexpr int32_t kInputRawBufferSize = 8192;
/// The live input's percussiveness history: one value per 2^kPercBufferReductionMagnitude raw frames.
inline constexpr int32_t kInputPercBufferSize = kInputRawBufferSize >> kPercBufferReductionMagnitude;

} // namespace deluge::dsp::fixed::pitch_shift
