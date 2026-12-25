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
/// @brief A clamp that a NaN cannot get through.
export module deluge.dsp.fp.math:clamp;

import std;

export namespace deluge::dsp::fp {

/// @return @p x held to [@p lo, @p hi]; NaN takes @p lo. For @p lo <= @p hi (`std::clamp`'s own precondition) this is
/// the same value as `isnan(x) ? lo : std::clamp(x, lo, hi)` for every @p x, signed zero and the infinities included.
template <std::floating_point T>
[[nodiscard]] constexpr T clamp_nan_low(T x, T lo, T hi) {
	return std::min(x >= lo ? x : lo, hi);
}

} // namespace deluge::dsp::fp
