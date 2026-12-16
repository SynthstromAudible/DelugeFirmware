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

#include "processing/players/player_commands.h"
#include "board_config.h" // PLACE_SDRAM_TEXT: thread-mode work
#include "libdeluge/system.h"
#include "model/project_bridge/lane_target.h"
#include "modulation/params/param_collection.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/address_index.h"
#include "processing/players/binding.h"
#include "processing/players/playing_value.h"
#include "project/param_address.h"
#include <cstdint>
#include <optional>

namespace deluge::players {

void postPlayed(ParamCollection& collection, int32_t key, PlayerCommand::Kind kind, int32_t value, uint32_t overriding,
                bool keeps_interpolation) {
	Binding* binding = collection.binding();
	if (binding == nullptr) {
		return;
	}
	const PlayerCommand command{.kind = kind,
	                            .collection = &collection,
	                            .serial = collection.serial(),
	                            .key = key,
	                            .value = value,
	                            .overriding = overriding,
	                            .keeps_interpolation = keeps_interpolation};
	// Applied now, with the render held off, so what the interaction tier reads next (the value shown, the next
	// edit's old value) is what plays; the render plays it from its next block
	AudioExcludedSection section;
	binding->apply(command);
}

void postPlayed(::Song& song, const project::ParamAddress& address, PlayerCommand::Kind kind, int32_t value,
                uint32_t overriding, bool keeps_interpolation) {
	if (const std::optional<bridge::LaneTarget> lane = AddressIndex::instance().lane(song, address);
	    lane && lane->collection != nullptr) {
		postPlayed(*lane->collection, lane->param_id, kind, value, overriding, keeps_interpolation);
	}
}

void postPlayed(const bridge::LaneTarget& lane, PlayerCommand::Kind kind, int32_t value, uint32_t overriding,
                bool keeps_interpolation) {
	if (ParamCollection* collection = collectionByAddress(lane)) {
		postPlayed(*collection, lane.param_id, kind, value, overriding, keeps_interpolation);
	}
}

} // namespace deluge::players
