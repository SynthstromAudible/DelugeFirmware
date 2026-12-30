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
#include "model/drum/drum.h"
#include "model/output.h"
#include "model/topology/track_plays.h"
#include "model/topology/track_table.h"

import std.compat;

namespace deluge::model {

// In SRAM with the render's code (not in sdram_sources.txt): the take runs it at the top of a block
void apply_plays(const TrackTable& table) noexcept {
	for (const TrackEntry& track : table.tracks) {
		track.runtime->playFrom(track.plays);
		for (std::size_t i = 0; i < track.rows.size(); ++i) {
			track.rows[i]->playFrom(track.row_plays[i]);
		}
	}
}

} // namespace deluge::model
