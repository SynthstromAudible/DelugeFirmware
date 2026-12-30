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

namespace deluge::channel {

/// An arrangement take's length, quantized to the arranger's zoom.
struct ArrangementTakeLength {
	int32_t suggested; ///< The length the take ends at.
	int32_t longer;    ///< A longer length to take instead when a note runs past @ref suggested, or 0 for none.
};

/// @brief An arrangement take from @p take_pos that ended at @p end_pos, quantized: its end rounds to the nearest
///        square of @p x_zoom ticks, a square forward when that is not after its start, and held off the next instance
///        at @p next_instance_pos (back a square, or to the instance's start). Rounded back with nothing in the way, it
///        may take the later square instead, cut to the next instance.
/// @return The suggested length and the longer one, both from @p take_pos.
[[nodiscard]] ArrangementTakeLength arrangement_take_length(int32_t take_pos, int32_t end_pos, int32_t x_zoom,
                                                            std::optional<int32_t> next_instance_pos);

} // namespace deluge::channel
