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
#pragma once

/// @file
/// @brief A compile-time loop: a callable run once per index, each index a template argument.

namespace deluge::base {

/// @brief Calls `f.template operator()<i>()` for i = Start, Start + Inc, … while i < End.
/// @tparam Start The first index.
/// @tparam End One past the last index.
/// @tparam Inc The step between indices.
/// @param f A callable with a templated `operator()<i>()`.
template <auto Start, auto End, auto Inc, class F>
[[gnu::always_inline]] constexpr void constexpr_for(const F& f) {
	if constexpr (Start < End) {
		f.template operator()<Start>();
		constexpr_for<Start + Inc, End, Inc>(f);
	}
}

} // namespace deluge::base
