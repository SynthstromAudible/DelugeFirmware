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

#include "dsp/core/fixed_point_names.h"

import std.compat;

/// @file
/// @brief What the kernel framework knows of a kernel's step type, without naming a vector type: the primary
/// @ref detail::step_traits says a step is not a vector; fixed_point_neon.h and stereo_vector.h, which
/// define the vector types, specialise it for the kernels that step them. A kernel whose step type is a vector includes
/// the header defining that vector, so its specialisation is always visible where the kernel is.
namespace deluge::dsp::detail {

/// @brief Whether @p T is a Q31 sample.
template <typename T>
concept q31_sample = std::same_as<T, Q<31>>;

/// @brief Whether @p T is a 32-bit fixed-point sample a kernel steps: Q<F> of any format.
template <typename T>
concept q_sample = std::same_as<T, Q<T::kFractionalBits>>;

/// @brief What a driver knows of K's step type. The primary: K does not step a vector.
template <typename K>
struct step_traits {
	static constexpr bool kVector = false; ///< K steps a vector that Mono's vector loops take.
};

} // namespace deluge::dsp::detail
