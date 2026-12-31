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

#include "model/edits/reset_param_values.h"
#include "model/edits/write_recorder.h"

#include "model/edits/set_song_settings.h"

#include "base/error.h"
#include "host/chains/params.h"
#include "model/action/action_logger.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/lane_changes.h"
#include "model/edits/owner_lanes.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/structure_follow.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/edit_guard.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/preset_baselines.h"
#include "project/song.h"

import std.compat;

namespace deluge::edits {

namespace {

/// The model's lanes of @p set, or null where the song holds none.
project::DocParamManager* lanes_of(project::Song& model, const project::OwnerKey& set) {
	switch (set.owner.kind) {
	case project::OwnerId::Kind::SONG:
		return &model.master_params;
	case project::OwnerId::Kind::CLIP:
		return model.clip_params.writable(set.owner.id, deluge::edits::sink<deluge::project::ClipParamRecords>(model));
	case project::OwnerId::Kind::INSTRUMENT:
	case project::OwnerId::Kind::DRUM:
		return model.backed_params.writable(set.owner, set.clip_id,
		                                    deluge::edits::sink<deluge::project::BackedParamRecords>(model));
	case project::OwnerId::Kind::NOTE_ROW:
		return nullptr;
	}
	return nullptr;
}

/// The model's lanes of @p set, to read, or null where the song holds none.
const project::DocParamManager* read_lanes_of(const project::Song& model, const project::OwnerKey& set) {
	switch (set.owner.kind) {
	case project::OwnerId::Kind::SONG:
		return &model.master_params;
	case project::OwnerId::Kind::CLIP:
		return model.clip_params.find(set.owner.id);
	case project::OwnerId::Kind::INSTRUMENT:
	case project::OwnerId::Kind::DRUM:
		return model.backed_params.find(set.owner, set.clip_id);
	case project::OwnerId::Kind::NOTE_ROW:
		return nullptr;
	}
	return nullptr;
}

/// The song's tempo lane's clip value, where @p set is the song's.
std::optional<int64_t> tempo_of(project::Song& model, const project::OwnerKey& set) {
	if (set.owner.kind != project::OwnerId::Kind::SONG) {
		return std::nullopt;
	}
	const project::DocAutoParam* lane = model.master_params.findEngineParam(host::chains::param::kTempo);
	if (lane == nullptr) {
		return std::nullopt;
	}
	return project::clip_value(model.baselines.param(project::OwnerId::song(), host::chains::param::kTempo), *lane);
}

} // namespace

void follow_param_set(::Song& song, const project::OwnerKey& set, const project::DocParamManager& before) {
	modulation::markLanesChanged(song, set, project::ParamSpace::ENGINE);
	if (set.owner.kind == project::OwnerId::Kind::NOTE_ROW) {
		return;
	}
	// A manager the song no longer holds (an undo erased it) has no lanes: its cables and CCs went
	static const project::DocParamManager kNone;
	const project::DocParamManager* const held = read_lanes_of(song.project, set);
	const project::DocParamManager* now = held != nullptr ? held : &kNone;
	bool cables_moved = false;
	const auto mark_missing = [&](const std::vector<project::DocCable>& from,
	                              const std::vector<project::DocCable>& in) {
		for (const project::DocCable& cable : from) {
			if (std::ranges::find(in, cable.depth, &project::DocCable::depth) == in.end()) {
				modulation::markStructureChanged(song, set, modulation::StructureKind::Cables,
				                                 cables::records_of(std::span{&cable, 1})[0].target.param_index());
				cables_moved = true;
			}
		}
	};
	mark_missing(before.cables, now->cables);
	mark_missing(now->cables, before.cables);
	// A cable both hold whose polarity changed (a flip's undo) is followed too
	for (const project::DocCable& cable : now->cables) {
		const auto was = std::ranges::find(before.cables, cable.depth, &project::DocCable::depth);
		if (was != before.cables.end() && was->polarity != cable.polarity) {
			modulation::markStructureChanged(song, set, modulation::StructureKind::Cables,
			                                 cables::records_of(std::span{&cable, 1})[0].target.param_index());
			cables_moved = true;
		}
	}
	// The engine's expression set follows its part coming or going
	if (bridge::holds_expression_part(before) != bridge::holds_expression_part(*now)) {
		bridge::follow_expression_set(song, set);
	}
	if (before.midi_params.size() != now->midi_params.size()) {
		modulation::markStructureChanged(song, set, modulation::StructureKind::Ccs);
		modulation::followStructureNow(song, set, modulation::StructureKind::Ccs);
	}
	modulation::markLanesChanged(song, set, project::ParamSpace::MIDI_CC);
	if (cables_moved) {
		modulation::followStructureNow(song, set, modulation::StructureKind::Cables);
	}
}

Error ResetParamValues::apply(Context& ctx) {
	if (read_lanes_of(ctx.model, set_) == nullptr) {
		return Error::BUG;
	}
	// Each lane as it stands, so the step's lane pairs give back the values, cables and CCs the reset takes
	for_each_lane(ctx.song, set_, [&](const project::ParamAddress& address, project::DocAutoParam& lane) {
		note_lane(ctx, address, lane);
	});
	const project::DocParamManager before = *read_lanes_of(ctx.model, set_);
	bool reset = false;
	{
		// The manager's write is noted though the edit runs in a shielded step: its pair gives back the cables and
		// CCs
		const PastShields<project::ClipParamRecords, project::BackedParamRecords> noted;
		project::DocParamManager* lanes = lanes_of(ctx.model, set_);
		if (lanes == nullptr) {
			return Error::BUG;
		}
		// It drops the cables and CCs that play nothing from lists the render scans
		const project::EditGuard guard{project::ModelEdit::ParamStore};
		reset = project::reset_offsets(*lanes, ctx.model.baselines, project::baseline_owner_of(ctx.model, set_),
		                               bridge::depthOfCableWord);
	}
	if (reset) {
		follow_param_set(ctx.song, set_, before);
	}
	return Error::NONE;
}

bool ResetParamValues::changes(Context& ctx, const project::OwnerKey& set) {
	const project::DocParamManager* lanes = read_lanes_of(ctx.model, set);
	if (lanes == nullptr) {
		return false;
	}
	project::DocParamManager copy = *lanes;
	return project::reset_offsets(copy, ctx.model.baselines, project::baseline_owner_of(ctx.model, set),
	                              bridge::depthOfCableWord);
}

Error reset_param_values(Context& ctx, const project::OwnerKey& set) {
	if (!ResetParamValues::changes(ctx, set)) {
		return Error::NONE;
	}
	const std::optional<int64_t> tempo_before = tempo_of(ctx.model, set);
	ResetParamValues edit{set};
	const Error error = apply(ctx, edit,
	                          StepOpening{.type = ActionType::MISC,
	                                      .addition = ActionAddition::NOT_ALLOWED,
	                                      .require_step = true,
	                                      .from_menu = true});
	// A tempo the reset moved is the song's set tempo too, folded into the reset's step: undo puts it back with the
	// lanes
	const std::optional<int64_t> tempo_after = tempo_of(ctx.model, set);
	if (error == Error::NONE && tempo_after && tempo_before != tempo_after) {
		SetSongSettings tempo{[bpm = static_cast<float>(*tempo_after) / 100](::Song& song) { song.setBPMInner(bpm); }};
		return apply(ctx, tempo);
	}
	return error;
}

} // namespace deluge::edits
