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

#include "model/edits/track_edits.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/output.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;

namespace deluge::edits {

std::expected<Inverse, Error> CreateTrack::apply(Context& ctx) {
	::Output* const output = ctx.song.live.parked.find(id_);
	if (output == nullptr || ctx.model.topology.track(id_) != nullptr) {
		return std::unexpected(Error::BUG);
	}
	{
		model::RecordOperation operation{ctx.song}; // the list follows the track at its end, inside this Edit's frame
		const auto count = static_cast<int32_t>(ctx.model.topology.track_count());
		(void)ctx.model.topology.add_track(bridge::track_of(*output),
		                                   static_cast<std::size_t>(std::clamp(place_, 0, count)));
	}
	ctx.song.adoptOutput(output); // its records, in this Edit's step
	return Inverse{};
}

project::TrackId park_new_output(::Song& song, ::Output& output) {
	if (!song.live.parked.is_parked(output)) {
		if (!output.id() || (output.doc() == nullptr && song.project.output_structure.find(*output.id()) != nullptr)) {
			output.setId(song.generateNewOutputId());
		}
		song.live.parked.hand_in(output); // never listed: nothing to put to sleep
	}
	return project::TrackId{*output.id()};
}

} // namespace deluge::edits
