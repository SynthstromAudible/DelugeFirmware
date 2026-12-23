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
/// @brief The wavetable build's per-sample loops in NEON: a band's peak magnitude, and its quantisation to int16.
export module deluge.dsp.fp.wavetable:quantise;

import std.compat;
import deluge.dsp.core;

export namespace deluge::dsp::fp::wavetable {

/// @brief The largest |x| in @p samples; 0 when empty or all zero.
[[nodiscard]] f32 peak_abs(std::span<const f32> samples);

/// @brief Writes round(x · @p scale) of each sample to @p out, to nearest (a tie either way), clamped to
/// [−32767, 32767].
/// @pre `out.size() == samples.size()`; any length.
void quantise(std::span<const f32> samples, f32 scale, std::span<int16_t> out);

} // namespace deluge::dsp::fp::wavetable
