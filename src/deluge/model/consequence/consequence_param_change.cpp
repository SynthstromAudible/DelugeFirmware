/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "model/consequence/consequence_param_change.h"

#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/consequence/consequence.h"
#include "model/edits/lane_states.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_node_vector.h"
#include "processing/players/playing_value.h"
#include "util/exceptions.h"
#include "util/functions.h"
#include <new>

ConsequenceParamChange::ConsequenceParamChange(deluge::project::ParamAddress address, ::Song& song,
                                               deluge::project::DocAutoParam& lane, bool stealData)
    : address(address) {
	type = Consequence::PARAM_CHANGE;

	state.value = deluge::players::shownValue(song, address); // what plays: the player's, where one does
	state.clip_offset = lane.clip_offset;
	state.node_state = lane.node_state(); // the id the snapshot's nodes had, which their swap back restores

	// Either steal the data...
	if (stealData) {
		state.nodes.swap(lane.write_nodes());
	}

	// Or copy it...
	else {
		try {
			state.nodes = lane.nodes();
		} catch (deluge::exception&) {
			// No room for the snapshot: a step holding this record would undo into a state that never existed
			actionLogger.note_record_failed();
		}
	}
}

Error ConsequenceParamChange::revert(TimeType /*time*/, ModelStack* modelStackWithSong) {
	// One state is stored at a time, the before or the after: reverting either way swaps it with the lane's (the node
	// vectors themselves are swapped, not copied).
	if (const std::optional<deluge::bridge::LaneTarget> lane =
	        deluge::bridge::lane_exact(*modelStackWithSong->song, address)) {
		lane->auto_param->swapState(&state, *lane);
	}
	return Error::NONE;
}

Error ConsequenceParamChange::revert_refusal(Song& /*song*/, const deluge::project::Baselines* /*step_end*/,
                                             deluge::edits::LaneStates* lane_states) const {
	if (lane_states != nullptr) {
		lane_states->set(address, state.node_state); // none: the swap mints an id no record names
	}
	return Error::NONE;
}
