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

import std.compat;

namespace deluge::plugin {

/// @brief Where memory should live.
enum class Placement : uint8_t {
	Fast,   ///< On-chip SRAM, else SDRAM.
	Large,  ///< SDRAM.
	Render, ///< On-chip SRAM only, null when there is none: the render's working set (memory class R). The caller
	        ///< decides what a refusal means (a float pool spills its lines to Large and counts it).
};

} // namespace deluge::plugin
