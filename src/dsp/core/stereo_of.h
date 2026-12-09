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
/// @brief StereoOf<V>: the left and right a stereo-output kernel's step returns.
namespace deluge::dsp {

/// @brief One step's two outputs, left and right (or out and aux), of a kernel whose `step` returns them: a
/// @ref stereo_output_kernel. Over a Pack, lane l of each is copy l's.
template <class V>
struct StereoOf {
	V left;  ///< The left output.
	V right; ///< The right output.
};

} // namespace deluge::dsp
