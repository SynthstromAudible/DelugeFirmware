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
#include "model/edits/edit_cable.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/mod_matrix.h"
#include "memory/heaps.h" // alloc_sdram
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/consequence/consequence_instrument_delta.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/param_address_for.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/recording_pass.h"
#include "processing/players/playing_value.h"
#include "project/param_address.h"
#include "synth/modulation/cable.h"

#include <cstddef>
#include <new>
#include <optional>
#include <utility>
#include <variant>

namespace deluge::edits {

void recordCableEdit(const project::ParamAddress& owner, CableEdit edit) {
	// The edit that caused it is the open Action, whatever its type; with none open, a parameter change's.
	Action* action = actionLogger.firstAction[BEFORE];
	if (action == nullptr || !action->openForAdditions) {
		const ActionType type = actionLogger.getParameterChangeActionType();
		action = type == ActionType::RECORD ? actionLogger.step_for(type, playback::current_pass())
		                                    : actionLogger.getNewAction(type, ActionAddition::ALLOWED);
	}
	if (action == nullptr) {
		return;
	}
	if (void* memory = deluge::memory::alloc_sdram(sizeof(ConsequenceInstrumentDelta)); memory != nullptr) {
		action->addConsequence(new (memory) ConsequenceInstrumentDelta(owner, std::move(edit)));
	}
	else {
		actionLogger.note_record_failed();
	}
}

void recordCableEdit(const bridge::LaneTarget& lane, CableEdit edit) {
	if (const std::optional<project::ParamAddress> owner = ownerAddressFor(lane)) {
		recordCableEdit(*owner, std::move(edit));
	}
}

std::optional<bridge::LaneTarget> cableDepthLaneForEdit(::Song& song, const project::ParamAddress& owner,
                                                        PatchSource source, deluge::synth::CableTarget target) {
	const std::optional<bridge::SoundCables> sound = bridge::sound_cables_at(song, owner);
	if (!sound) {
		return std::nullopt;
	}
	if (std::optional<CableEdit> added = cables::ensure(song, owner, source, target)) {
		recordCableEdit(owner, std::move(*added));
	}
	// The depth exists at once: the set takes the list's new cables now (this add, or one earlier in the job), the
	// compile waits for the publish
	if (sound->set->listChanged()) {
		(void)sound->set->rebuildFromList();
	}
	const project::ParamAddress depth{owner.owner, project::ParamSpace::ENGINE, bridge::cable_depth(source, target),
	                                  owner.clip_id};
	return bridge::lane_at(song, depth);
}

void settleCableDepth(const bridge::LaneTarget& lane) {
	if (std::get_if<Sound*>(&lane.owner) == nullptr || lane.auto_param == nullptr || lane.collection == nullptr
	    || !bridge::isCableCollection(lane.collection)) {
		return;
	}
	const std::optional<project::ParamAddress> owner = ownerAddressFor(lane);
	if (!owner || lane.song == nullptr) {
		return;
	}
	PatchSource source;
	deluge::synth::CableTarget target;
	PatchCableSet::dissectParamId(lane.param_id, &target, &source);
	const std::optional<size_t> index = cables::index_in(cables::list_at(*lane.song, *owner), source, target);
	if (!index) {
		return;
	}
	const bool holdsSomething = players::containsSomething(*lane.collection, lane.param_id, 0);
	const bool clipActive = lane.timeline == nullptr || static_cast<Clip*>(lane.timeline)->isActiveOnOutput();
	if (std::optional<CableEdit> removed = cables::settle(*lane.song, *owner, *index, holdsSomething, clipActive)) {
		recordCableEdit(*owner, std::move(*removed));
	}
}

EditCable EditCable::add(project::ParamAddress owner, deluge::synth::CableRecord cable) {
	return {owner, deluge::instruments::classic::CableDelta::Op::Add, cable, 0};
}

EditCable EditCable::remove(project::ParamAddress owner, size_t index) {
	return {owner, deluge::instruments::classic::CableDelta::Op::Remove, {}, index};
}

EditCable EditCable::setPolarity(project::ParamAddress owner, size_t index, deluge::synth::CablePolarity polarity) {
	return {owner, deluge::instruments::classic::CableDelta::Op::SetPolarity, {.polarity = polarity}, index};
}

EditCable EditCable::reroute(project::ParamAddress owner, size_t index, deluge::synth::CableTarget target) {
	return {owner, deluge::instruments::classic::CableDelta::Op::Reroute, {.target = target}, index};
}

Error EditCable::apply(Context& ctx) {
	if (!bridge::sound_lane_exact(ctx.song, owner_)) {
		return Error::UNSPECIFIED; // only a sound has cables
	}
	std::optional<CableEdit> edit;
	switch (op_) {
	case deluge::instruments::classic::CableDelta::Op::Add:
		edit = cables::add(ctx.song, owner_, cable_);
		break;
	case deluge::instruments::classic::CableDelta::Op::Remove:
		edit = cables::remove(ctx.song, owner_, index_);
		break;
	case deluge::instruments::classic::CableDelta::Op::SetPolarity:
		edit = cables::set_polarity(ctx.song, owner_, index_, cable_.polarity);
		break;
	case deluge::instruments::classic::CableDelta::Op::Reroute:
		edit = cables::reroute(ctx.song, owner_, index_, cable_.target);
		break;
	}
	if (!edit) {
		return Error::UNSPECIFIED;
	}
	recordCableEdit(owner_, std::move(*edit));
	return Error::NONE;
}

} // namespace deluge::edits
