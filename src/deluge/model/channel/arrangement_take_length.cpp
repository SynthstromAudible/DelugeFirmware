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

#include "model/channel/arrangement_take_length.h"

import std.compat;

namespace deluge::channel {

ArrangementTakeLength arrangement_take_length(int32_t take_pos, int32_t end_pos, int32_t x_zoom,
                                              std::optional<int32_t> next_instance_pos) {
	int32_t end = (end_pos + (x_zoom >> 1)) / x_zoom * x_zoom;
	bool moved = false;
	if (end <= take_pos) {
		end += x_zoom;
		moved = true;
	}
	if (next_instance_pos && *next_instance_pos < end) {
		moved = true;
		const int32_t back = end - x_zoom;
		end = back > take_pos ? back : *next_instance_pos;
	}
	int32_t longer = 0;
	if (!moved && end_pos > end) {
		int32_t later = end + x_zoom;
		if (next_instance_pos && *next_instance_pos < later) {
			later = *next_instance_pos;
		}
		if (later != end) {
			longer = later - take_pos;
		}
	}
	return {.suggested = end - take_pos, .longer = longer};
}

} // namespace deluge::channel
