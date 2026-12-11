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

#include "host/chains/params.h"
#include "model/action/action_logger.h"
#include "model/edits/cable_model.h"
#include "model/edits/restore_tempo.h"
#include "model/project_bridge/param_ids.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/structure_follow.h"
#include "project/baselines.h"
#include "project/param_layers.h"
#include "project/song.h"

#include <algorithm>
#include <span>
#include <utility>
#include <vector>

namespace deluge::edits {

namespace {

/// The model's lanes of @p set, or null where the song holds none.
project::DocParamManager* lanes_of(project::Song& model, const project::OwnerKey& set) {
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

/// The owner whose baselines @p set's lanes are offsets from (none: baseline 0).
project::OwnerId baseline_owner(const project::Song& model, const project::OwnerKey& set) {
	return project::baseline_owner_of(model, set).value_or(project::OwnerId::note_row(0, 0));
}

plugin::ParamId depth_of(plugin::ParamId cable) {
	return bridge::cableDepthIdOf(cable.value);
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

/// The player follows @p set's lanes, which went from @p before to what the model now holds: each lane republished,
/// each cable that came or went patched again, the CCs followed.
void follow(::Song& song, const project::OwnerKey& set, const project::DocParamManager& before) {
	modulation::markLanesChanged(song, set, project::ParamSpace::ENGINE);
	const project::DocParamManager* now = lanes_of(song.project, set);
	if (now == nullptr) {
		return;
	}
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
	if (before.midi_params.size() != now->midi_params.size()) {
		modulation::markStructureChanged(song, set, modulation::StructureKind::Ccs);
		modulation::followStructureNow(song, set, modulation::StructureKind::Ccs);
	}
	modulation::markLanesChanged(song, set, project::ParamSpace::MIDI_CC);
	if (cables_moved) {
		modulation::followStructureNow(song, set, modulation::StructureKind::Cables);
	}
}

} // namespace

std::expected<Inverse, Error> RestoreParamSet::apply(Context& ctx) {
	project::DocParamManager* lanes = lanes_of(ctx.model, set_);
	if (lanes == nullptr) {
		return std::unexpected(Error::BUG);
	}
	const std::optional<uint64_t> clock_now =
	    clock_ ? std::optional{ctx.model.transport.samples_per_timer_tick_big} : std::nullopt;
	Inverse inverse = make_inverse<RestoreParamSet>(set_, *lanes, clock_now);
	const project::DocParamManager before = *lanes;
	*lanes = lanes_;
	follow(ctx.song, set_, before);
	if (clock_) {
		RestoreTempo tempo{*clock_};
		(void)tempo.apply(ctx);
	}
	return inverse;
}

std::size_t RestoreParamSet::memory_bytes() const noexcept {
	std::size_t bytes = sizeof(*this);
	const auto lane_bytes = [](const project::DocAutoParam& lane) {
		return lane.nodes.size() * sizeof(project::RelativeParamNode);
	};
	for (const std::optional<project::DocParamSet>& block : lanes_.engine_params) {
		if (block.has_value()) {
			bytes += block->params.size() * sizeof(project::DocAutoParam);
			for (const project::DocAutoParam& lane : block->params) {
				bytes += lane_bytes(lane);
			}
		}
	}
	for (const project::DocCableDepth& depth : lanes_.cable_depths) {
		bytes += sizeof(depth) + lane_bytes(depth.amount);
	}
	for (const project::DocMidiParam& cc : lanes_.midi_params) {
		bytes += sizeof(cc) + lane_bytes(cc.param);
	}
	bytes += lanes_.cables.size() * sizeof(project::DocCable);
	return bytes;
}

std::expected<Inverse, Error> ResetParamValues::apply(Context& ctx) {
	project::DocParamManager* lanes = lanes_of(ctx.model, set_);
	if (lanes == nullptr) {
		return std::unexpected(Error::BUG);
	}
	const std::optional<int64_t> tempo_before = tempo_of(ctx.model, set_);
	const uint64_t clock_before = ctx.model.transport.samples_per_timer_tick_big;
	const project::DocParamManager before = *lanes;
	if (!project::reset_offsets(*lanes, ctx.model.baselines, baseline_owner(ctx.model, set_), depth_of)) {
		return Inverse{make_inverse<RestoreParamSet>(set_, before, std::nullopt)};
	}
	follow(ctx.song, set_, before);
	// A tempo the reset moved is the clock's: undo puts the clock back with it
	const bool moves_clock = tempo_before != tempo_of(ctx.model, set_);
	if (moves_clock) {
		ctx.song.updateBPMFromAutomation();
	}
	return Inverse{
	    make_inverse<RestoreParamSet>(set_, before, moves_clock ? std::optional{clock_before} : std::nullopt)};
}

bool ResetParamValues::changes(Context& ctx, const project::OwnerKey& set) {
	const project::DocParamManager* lanes = lanes_of(ctx.model, set);
	if (lanes == nullptr) {
		return false;
	}
	project::DocParamManager copy = *lanes;
	return project::reset_offsets(copy, ctx.model.baselines, baseline_owner(ctx.model, set), depth_of);
}

Error reset_param_values(Context& ctx, const project::OwnerKey& set) {
	if (!ResetParamValues::changes(ctx, set)) {
		return Error::NONE;
	}
	ResetParamValues edit{set};
	return apply(ctx, edit,
	             StepOpening{.type = ActionType::MISC,
	                         .addition = ActionAddition::NOT_ALLOWED,
	                         .require_step = true,
	                         .from_menu = true});
}

} // namespace deluge::edits
