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
/// @brief The fixed library's sample format: 24-bit PCM, and the 1.0 its rates and crossfades count to.
export module deluge.dsp.fixed.sample_format;

import std.compat;

export namespace deluge::dsp::fixed {

/// The bits of a PCM sample.
inline constexpr int32_t kBitDepth = 24;

/// 2^24: the largest value a 24-bit sample magnitude reaches, and the unit a read rate or crossfade counts to.
inline constexpr int32_t kMaxSampleValue = 1 << kBitDepth;

} // namespace deluge::dsp::fixed
