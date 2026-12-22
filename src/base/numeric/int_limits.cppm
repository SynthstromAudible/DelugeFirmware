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

export module deluge.base.numeric.int_limits;

import std;

/// @file
/// @brief An integer type's limits as constants.
///
/// std::numeric_limits' members are functions, and a call is a constant to the optimizer only once it is inlined:
/// the folds that run before (a two-sided range check into one unsigned compare, say) miss it, and where nothing
/// inlines it (-fno-inline-functions) it stays a call. A constant is a literal from the start.

export namespace deluge::base::numeric {

/// @brief std::numeric_limits<T>::max(), as a constant.
template <std::integral T>
inline constexpr T kMaxOf = std::numeric_limits<T>::max();

/// @brief std::numeric_limits<T>::min(), as a constant.
template <std::integral T>
inline constexpr T kMinOf = std::numeric_limits<T>::min();

} // namespace deluge::base::numeric
