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
/// @brief A linear remap from one range onto another.
export module deluge.dsp.fp.math:remap;

export namespace deluge::dsp::fp {

/// @brief @p x moved from [@p in_min, @p in_max] onto [@p out_min, @p out_max], linearly and unclamped.
/// @details The operations are in this order so a float result matches the app's `util::map` word for word.
template <typename T>
[[nodiscard]] constexpr T remap(T x, T in_min, T in_max, T out_min, T out_max) {
	return out_min + ((x - in_min) * (out_max - out_min)) / (in_max - in_min);
}

} // namespace deluge::dsp::fp
