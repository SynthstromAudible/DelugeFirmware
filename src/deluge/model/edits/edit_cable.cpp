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
#include "model/edits/write_recorder.h"

#include "base/error.h"
#include "base/function_ref.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/mod_matrix.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/param_address_for.h"
#include "model/edits/structure_write.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/players/playing_value.h"
#include "project/param_address.h"

import std.compat;
import deluge.instruments.classic.patch;

namespace deluge::edits {

namespace {

/// @return The address of the depth lane of the cable from @p source to @p target on the sound at @p owner.
project::ParamAddress depth_at(const project::ParamAddress& owner, PatchSource source,
                               deluge::instruments::classic::patch::CableTarget target) {
	return {owner.owner, project::ParamSpace::ENGINE, bridge::cable_depth(source, target), owner.clip_id};
}

} // namespace

std::optional<CableEdit> cableEditInStep(::Song& song, const project::ParamAddress& owner,
                                         std::optional<deluge::instruments::classic::patch::CableRecord> arriving,
                                         deluge::base::function_ref<std::optional<CableEdit>()> write) {
	std::optional<CableEdit> done;
	(void)in_structure_step(song, [&] {
		const auto held = cables::records_of(cables::list_at(song, owner));
		for (const deluge::instruments::classic::patch::CableRecord& cable : held.records()) {
			song.project.note_lane_as_is(depth_at(owner, cable.source, cable.target), deluge::edits::recorder());
		}
		if (arriving) {
			song.project.note_lane_as_is(depth_at(owner, arriving->source, arriving->target),
			                             deluge::edits::recorder());
		}
		done = write();
		return StructureWrite{.changed = done.has_value()};
	});
	return done;
}

std::optional<bridge::LaneTarget> cableDepthLaneForEdit(::Song& song, const project::ParamAddress& owner,
                                                        PatchSource source,
                                                        deluge::instruments::classic::patch::CableTarget target) {
	const std::optional<bridge::SoundCables> sound = bridge::sound_cables_at(song, owner);
	if (!sound) {
		return std::nullopt;
	}
	(void)cableEditInStep(song, owner, deluge::instruments::classic::patch::CableRecord{source, target, {}},
	                      [&] { return cables::ensure(song, owner, source, target); });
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
	deluge::instruments::classic::patch::CableTarget target;
	PatchCableSet::dissectParamId(lane.param_id, &target, &source);
	const std::optional<size_t> index = cables::index_in(cables::list_at(*lane.song, *owner), source, target);
	if (!index) {
		return;
	}
	const bool holdsSomething = players::containsSomething(*lane.collection, lane.param_id, 0);
	const bool clipActive = lane.timeline == nullptr || static_cast<Clip*>(lane.timeline)->isActiveOnOutput();
	(void)cableEditInStep(*lane.song, *owner, std::nullopt,
	                      [&] { return cables::settle(*lane.song, *owner, *index, holdsSomething, clipActive); });
}

EditCable EditCable::add(project::ParamAddress owner, deluge::instruments::classic::patch::CableRecord cable) {
	return {owner, deluge::instruments::classic::CableDelta::Op::Add, cable, 0};
}

EditCable EditCable::remove(project::ParamAddress owner, size_t index) {
	return {owner, deluge::instruments::classic::CableDelta::Op::Remove, {}, index};
}

EditCable EditCable::setPolarity(project::ParamAddress owner, size_t index,
                                 deluge::instruments::classic::patch::CablePolarity polarity) {
	return {owner, deluge::instruments::classic::CableDelta::Op::SetPolarity, {.polarity = polarity}, index};
}

EditCable EditCable::reroute(project::ParamAddress owner, size_t index,
                             deluge::instruments::classic::patch::CableTarget target) {
	return {owner, deluge::instruments::classic::CableDelta::Op::Reroute, {.target = target}, index};
}

Error EditCable::apply(Context& ctx) {
	if (!bridge::sound_lane_exact(ctx.song, owner_)) {
		return Error::UNSPECIFIED; // only a sound has cables
	}
	using Op = deluge::instruments::classic::CableDelta::Op;
	// The cable a reroute or an add brings: its depth lane is the edit's to make
	std::optional<deluge::instruments::classic::patch::CableRecord> arriving;
	if (op_ == Op::Add) {
		arriving = cable_;
	}
	else if (op_ == Op::Reroute) {
		const auto records = cables::records_of(cables::list_at(ctx.song, owner_));
		if (index_ < records.records().size()) {
			arriving =
			    deluge::instruments::classic::patch::CableRecord{records.records()[index_].source, cable_.target, {}};
		}
	}
	const std::optional<CableEdit> edit =
	    cableEditInStep(ctx.song, owner_, arriving, [&]() -> std::optional<CableEdit> {
		    switch (op_) {
		    case Op::Add:
			    return cables::add(ctx.song, owner_, cable_);
		    case Op::Remove:
			    return cables::remove(ctx.song, owner_, index_);
		    case Op::SetPolarity:
			    return cables::set_polarity(ctx.song, owner_, index_, cable_.polarity);
		    case Op::Reroute:
			    return cables::reroute(ctx.song, owner_, index_, cable_.target);
		    }
		    return std::nullopt;
	    });
	if (!edit) {
		return Error::UNSPECIFIED;
	}
	return Error::NONE;
}

} // namespace deluge::edits
