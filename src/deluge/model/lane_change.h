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

#include <cstdint>

namespace deluge::model {

/// @brief A lane's change, as its writer knows it: the values before and after, and its automation. The writer passes
///        what it wrote (an edit its value, a seek or grab the lane's value at the position, undo the value it
///        restores), so nothing that follows reads a manager's cursor.
struct LaneChange {
	int32_t before{};           ///< the value shown before the change
	int32_t after{};            ///< the value the change leaves
	bool automation_changed{};  ///< whether its automation changed
	bool automated_before{};    ///< whether it was automated before
	bool automated_now{};       ///< whether it is automated now
	bool keeps_interpolation{}; ///< whether the value carries on interpolating (a player told it keeps its slope)
};

} // namespace deluge::model
