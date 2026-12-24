/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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
#include "model/consequence/consequence_instrument_delta.h"

#include "definitions_cxx.hpp"
#include "instruments/classic/mod_matrix.h"
#include "model/consequence/consequence.h"
#include "model/edits/cable_model.h"
#include "model/edits/lane_states.h"
#include "model/model_stack.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "project/baselines.h"
#include "project/param_address.h"
#include "synth/modulation/cable.h"

import std;

ConsequenceInstrumentDelta::ConsequenceInstrumentDelta(deluge::project::ParamAddress owner, CableEdit edit)
    : owner_(owner), edit_(std::move(edit)),
      present_(edit_.delta.op == deluge::instruments::classic::CableDelta::Op::Add) {
}

Error ConsequenceInstrumentDelta::revert(TimeType time, ModelStack* modelStack) {
	deluge::edits::cables::apply(*modelStack->song, owner_, edit_, time);
	present_ = !present_;
	return Error::NONE;
}

Error ConsequenceInstrumentDelta::revert_refusal(Song& song, const deluge::project::Baselines* /*step_end*/,
                                                 deluge::edits::LaneStates* lane_states,
                                                 deluge::edits::RecordStates* /*record_states*/) const {
	using Op = deluge::instruments::classic::CableDelta::Op;
	const deluge::instruments::classic::CableDelta& delta = edit_.delta;
	if (lane_states == nullptr || (delta.op != Op::Add && delta.op != Op::Remove)) {
		return Error::NONE;
	}
	const deluge::synth::CableRecord& cable = delta.cable();
	const deluge::project::ParamAddress depth{owner_.owner, deluge::project::ParamSpace::ENGINE,
	                                          deluge::bridge::cable_depth(cable.source, cable.target), owner_.clip_id};
	// A cable in the clip now goes with its lane; one out of it comes back with the lane this record holds
	const bool present =
	    deluge::edits::cables::index_in(deluge::edits::cables::list_at(song, owner_), cable.source, cable.target)
	        .has_value();
	lane_states->set(depth, present ? std::nullopt : std::optional{edit_.lane.node_state()});
	return Error::NONE;
}
