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

#include "model/edits/set_clip_value.h"
#include "model/edits/write_recorder.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/cables.h"
#include "model/clip/clip.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/lane_changes.h"
#include "model/edits/lane_states.h"
#include "model/edits/record_states.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/structure_follow.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/player_commands.h"
#include "processing/players/playing_value.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/lane_view.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/shared.h"
#include "project/song.h"

import std.compat;
import deluge.instruments.classic.patch;

namespace deluge::edits {

namespace {

bool is_route(const project::ParamAddress& address) {
	return address.space == project::ParamSpace::ENGINE && instruments::classic::is_cable_depth(address.id);
}

/// A route's source and target, from its depth id.
std::pair<PatchSource, instruments::classic::patch::CableTarget> ends_of(const project::ParamAddress& route) {
	PatchSource source{};
	instruments::classic::patch::CableTarget target{0};
	PatchCableSet::dissectParamId(bridge::cableWordOf(route.id), &target, &source);
	return {source, target};
}

/// Have the set @p set, whose cable list changed, patch as its list now says, so its depth lanes resolve at once.
void follow_cables(::Song& song, const project::ParamAddress& set) {
	modulation::followStructureNow(song, project::OwnerKey::of(set), modulation::StructureKind::Cables);
}

} // namespace

Error SetClipValue::refusal(Context& ctx) const {
	if (ctx.record_states == nullptr) {
		return Error::NONE;
	}
	const project::Shared<project::DocAutoParam>* held = ctx.record_states->find<project::ParamLaneRecords>(address_);
	const project::Shared<project::DocAutoParam> now =
	    held != nullptr ? *held : project::ParamLaneRecords::live(ctx.model, address_);
	if (!now) {
		return Error::NONE;
	}
	// The step's newer records leave the lane at nodes other than these: an older lane pair is judged by their id
	if (ctx.lane_states != nullptr && held == nullptr) {
		if (const LaneStates::Held* nodes = ctx.lane_states->find(address_);
		    nodes != nullptr && nodes->id != std::optional{now->node_state()}) {
			return Error::NONE;
		}
	}
	project::DocAutoParam left = *now;
	if (is_offset_) {
		left.clip_offset = amount_;
	}
	else {
		project::set_clip_value(left, project::baseline_for(ctx.model, address_), amount_);
	}
	ctx.record_states->set<project::ParamLaneRecords>(address_,
	                                                  project::Shared<project::DocAutoParam>::make(std::move(left)));
	return Error::NONE;
}

std::expected<Inverse, Error> SetClipValue::apply(Context& ctx) {
	::Song& song = ctx.song;
	project::Song& model = ctx.model;
	const project::ParamAddress set{.owner = address_.owner, .clip_id = address_.clip_id};
	const bool route = is_route(address_);

	// A route: what the set holds of it before, made where it lacks it
	bool present_before = true;
	std::optional<uint8_t> polarity_before;
	if (route) {
		const auto [source, target] = ends_of(address_);
		const auto cables = cables::list_at(song, set);
		const std::optional<std::size_t> index = cables::index_in(cables, source, target);
		present_before = index.has_value();
		if (present_before) {
			polarity_before = cables[*index].polarity;
			// An undo puts back the polarity the route had: a run through zero made it again at its source's default
			if (is_offset_ && polarity_ && *polarity_ != *polarity_before) {
				if (!cables::set_polarity(song, set, *index,
				                          static_cast<instruments::classic::patch::CablePolarity>(*polarity_))) {
					return std::unexpected(Error::UNSPECIFIED);
				}
				follow_cables(song, set);
			}
		}
		else if (removes_route_) {
			// Gone already: its undo has nothing to put back
			return make_inverse<SetClipValue>(Undo{}, address_, amount_, polarity_, true);
		}
		else {
			const uint8_t polarity = polarity_.value_or(std::to_underlying(PatchCable::getDefaultPolarity(source)));
			if (!cables::add(song, set,
			                 {.source = source,
			                  .target = target,
			                  .polarity = static_cast<instruments::classic::patch::CablePolarity>(polarity)})) {
				return std::unexpected(Error::TooManyPatchCables);
			}
			follow_cables(song, set);
		}
	}

	std::optional<bridge::LaneTarget> lane = bridge::lane_exact(song, address_);
	if (!lane && route) {
		// A cable the list holds but the set has not taken yet (made with no strength): the set takes it now
		follow_cables(song, set);
		lane = bridge::lane_exact(song, address_);
	}
	project::DocAutoParam* doc = model.resolve_param(address_, deluge::edits::recorder());
	if (!lane || doc == nullptr) {
		return std::unexpected(Error::UNSPECIFIED);
	}
	const int32_t baseline = project::baseline_for(model, address_);
	const project::ParamRange range = route ? project::kCableDepthRange : project::kFullRange;
	const int64_t old_offset = doc->clip_offset;
	const int32_t before = players::shownValue(*lane);
	const bool automated = !doc->nodes().empty();
	if (is_offset_) {
		doc->clip_offset = amount_;
	}
	else {
		project::set_clip_value(*doc, baseline, amount_);
	}
	modulation::markLanesChanged(*lane->collection);
	// The curve moved by what the clip value did: what plays (a ramp, or a pad's value latched) moves with it, its
	// offset over the clip value kept (#5425's clipValueChangedLocally). Played at a rail of the range while the song
	// plays, that offset is lost to the clamp: what plays is then the curve's value at the playhead over the new clip
	// value. Stopped, the playhead is where playing last left it, which #5425 does not read (getValueForFollow)
	const int32_t after = [&] {
		if (!automated) {
			return project::base_value(baseline, *doc, range);
		}
		const bool at_rail = before == range.max || before == range.min;
		if (at_rail && playbackHandler.isEitherClockActive() && lane->collection->positioned()) {
			return project::getValueAtPos(project::LaneView::of(*doc, baseline, range),
			                              static_cast<uint32_t>(lane->collection->lastPlayedPos()),
			                              lane->collection->lastPlayedLength(), lane->collection->lastPlayedReversed());
		}
		const int64_t moved = project::add_saturating(doc->clip_offset, -old_offset);
		return project::clamp_to(range, project::add_saturating(before, moved));
	}();
	players::postPlayed(*lane, players::PlayerCommand::Kind::TEMPORARY, after, 0, automated);
	lane->collection->notifyParamModifiedInSomeWay(
	    *lane, {.before = before, .after = after, .automated_before = automated, .automated_now = automated});
	// The reverb's sidechain copies some of a sound's params and routes: they are read again before the next render
	if (copiedByReverbSidechain(*lane)) {
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	}

	// A route holding nothing — no strength, no automation, no baseline under it — goes, on the clip its output plays
	if (route) {
		const bool holds_nothing = doc->clip_offset == 0 && baseline == 0 && doc->nodes().empty();
		const bool clip_active = lane->timeline == nullptr || static_cast<Clip*>(lane->timeline)->isActiveOnOutput();
		if (removes_route_ || (holds_nothing && clip_active)) {
			const auto [source, target] = ends_of(address_);
			if (const std::optional<std::size_t> index = cables::index_in(cables::list_at(song, set), source, target)) {
				(void)cables::remove(song, set, *index);
				follow_cables(song, set);
			}
		}
	}

	// The undo: the offset back; a route this made taken out again, one this took out made again at its polarity
	if (route && !present_before) {
		return make_inverse<SetClipValue>(Undo{}, address_, old_offset, std::nullopt, true);
	}
	return make_inverse<SetClipValue>(Undo{}, address_, old_offset, polarity_before, false);
}

uint64_t SetClipValue::merge_scope() const noexcept {
	return lane_scope(address_);
}

void SetClipValue::keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
                               const project::DocBaselines& after) {
	if (!is_offset_ || set != project::OwnerKey::of(address_)) {
		return;
	}
	// The set kept its values while the baseline moved: the offset that gives back the value it held moves against it
	const int64_t moved = int64_t{project::baseline_in(after, address_.space, address_.id)}
	                      - project::baseline_in(before, address_.space, address_.id);
	amount_ = project::add_saturating(amount_, -moved);
}

} // namespace deluge::edits
