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

#include "model/edits/set_baseline.h"
#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "plugin/types/param.h"
#include "project/baseline_address.h"

#include "model/baselines.h"
#include "model/edits/cable_model.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_ids.h"
#include "model/song/song.h"
#include "modulation/params/structure_follow.h"
#include "processing/engines/audio_engine.h"
#include "project/baselines.h"
#include "project/param_address.h"
#include "project/param_layers.h"
#include "project/song.h"
#include "project/version_capture.h"

import std.compat;

namespace deluge::edits {

namespace {

/// @brief Whether @p at names a cable route: an engine id with the depth flag.
bool is_route(const project::BaselineAddress& at) {
	return at.space == project::ParamSpace::ENGINE && (at.id.value & plugin::kCableDepthFlag) != 0;
}

/// Have each set of @p cables, whose cable came or went, patch as its list now says.
void follow_cables(::Song& song, std::span<const project::ClearedCable> cables) {
	for (const project::ClearedCable& entry : cables) {
		modulation::markStructureChanged(song, entry.set, modulation::StructureKind::Cables,
		                                 edits::cables::records_of(std::span{&entry.cable, 1})[0].target.param_index());
	}
	for (const project::ClearedCable& entry : cables) {
		modulation::followStructureNow(song, entry.set, modulation::StructureKind::Cables);
	}
}

/// @return @p value clamped into an int32.
int32_t saturated(int64_t value) {
	return static_cast<int32_t>(
	    std::clamp<int64_t>(value, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max()));
}

/// @brief Whether @p route at @p next fits every set of @p owner, and @p restore gives each set its cable back within
///        its slots, the owner's other routes read from @p baselines.
bool route_fits(const project::Song& model, const project::Baselines& baselines, const project::BaselineAddress& at,
                project::RouteBaseline next, std::span<const project::ClearedCable> restore) {
	const std::array routes{at.id};
	if (!restore.empty()
	    && !project::cleared_cables_fit(model, baselines, at.owner, at.id, next, restore, bridge::depthOfCableWord)) {
		return false;
	}
	return next.amount == 0 || project::routes_fit(model, baselines, at.owner, routes, bridge::depthOfCableWord);
}

/// @brief The baseline @p owner's lanes play over after an edit of @p at: the engine follows it.
void follow(Context& ctx, const project::BaselineAddress& at) {
	model::follow_baselines(ctx.song, at.owner);
	// The reverb's sidechain copies some of a sound's params and routes: they are read again before the next render
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
}

} // namespace

std::expected<Inverse, Error> SetBaseline::apply(Context& ctx) {
	project::Song& model = ctx.model;
	// The step holds the baselines' versions; what it writes of the sets is the inverse's to undo (a clear's cables) or
	// stays after the undo (a CC given a clip lacking it, #5425's)
	const project::ParamStoresShield sets{model};
	const int32_t before = project::baseline_of(model.baselines, at_.owner, at_.space, at_.id);
	std::vector<project::ClearedCable> cleared;
	switch (at_.space) {
	case project::ParamSpace::ENGINE:
		if (is_route(at_)) {
			if (const Error refused = refusal(ctx); refused != Error::NONE) {
				return std::unexpected(refused);
			}
			const project::RouteBaseline route = model.baselines.route(at_.owner, at_.id);
			project::set_route_baseline(model, at_.owner, at_.id,
			                            {.amount = value_, .polarity = polarity_.value_or(route.polarity)},
			                            deluge::edits::recorder());
			if (value_ == 0 && route.amount != 0) {
				cleared = project::clear_route_cables(model, at_.owner, at_.id, bridge::depthOfCableWord,
				                                      deluge::edits::recorder());
				follow_cables(ctx.song, cleared);
			}
		}
		else {
			project::set_baseline(model, at_.owner, at_.id, value_, deluge::edits::recorder());
		}
		break;
	case project::ParamSpace::MIDI_CC:
		// The CC goes to each clip lacking it, which the undo keeps (#5425's): the step's versions restore the baseline
		model::set_cc_baseline(ctx.song, at_.owner, static_cast<uint8_t>(at_.id.value), value_);
		break;
	case project::ParamSpace::EXPRESSION:
	case project::ParamSpace::ARP:
		return std::unexpected(Error::UNSPECIFIED); // no baseline: such a lane plays over 0
	}
	follow(ctx, at_);
	return make_inverse<BaselineLanes>(at_, before, value_, 0, std::move(cleared), false);
}

Error SetBaseline::refusal(Context& ctx) const {
	if (!is_route(at_)) {
		return Error::NONE;
	}
	const project::Song& model = ctx.model;
	const project::RouteBaseline route = model.baselines.route(at_.owner, at_.id);
	return route_fits(model, model.baselines, at_, {.amount = value_, .polarity = polarity_.value_or(route.polarity)},
	                  {})
	           ? Error::NONE
	           : Error::TooManyPatchCables;
}

std::expected<Inverse, Error> BaselineLanes::apply(Context& ctx) {
	project::Song& model = ctx.model;
	std::vector<project::ClearedCable> cleared;
	if (is_route(at_)) {
		if (!restore_.empty()) {
			if (const Error refused = refusal(ctx); refused != Error::NONE) {
				return std::unexpected(refused);
			}
			project::restore_route_cables(model, restore_, deluge::edits::recorder());
			follow_cables(ctx.song, restore_);
		}
		else if (clears_) {
			cleared = project::clear_route_cables(model, at_.owner, at_.id, bridge::depthOfCableWord,
			                                      deluge::edits::recorder());
			follow_cables(ctx.song, cleared);
		}
	}
	if (offset_shift_ != 0) {
		project::shift_offsets(model, at_.owner, at_.space, at_.id, offset_shift_, deluge::edits::recorder());
	}
	follow(ctx, at_);
	// The way back takes again the cables this gave back, and gives back the ones this took
	return make_inverse<BaselineLanes>(at_, other_, value_, -offset_shift_, std::move(cleared), !restore_.empty());
}

Error BaselineLanes::refusal(Context& ctx) const {
	if (!is_route(at_)) {
		return Error::NONE;
	}
	const project::Song& model = ctx.model;
	// Within an undo step, judged by what the whole step leaves: its record pairs give the route back first
	const project::Baselines& baselines =
	    ctx.step_end != nullptr && ctx.step_end->of(at_.owner) != nullptr ? *ctx.step_end : model.baselines;
	return route_fits(model, baselines, at_, baselines.route(at_.owner, at_.id), restore_) ? Error::NONE
	                                                                                       : Error::TooManyPatchCables;
}

bool BaselineLanes::may_refuse() const noexcept {
	return is_route(at_);
}

bool BaselineLanes::absorb(ReversibleEdit& newer) {
	// Only a BaselineLanes shares its merge key; there is no RTTI to ask
	auto& later = static_cast<BaselineLanes&>(newer);
	restore_.insert(restore_.end(), std::make_move_iterator(later.restore_.begin()),
	                std::make_move_iterator(later.restore_.end()));
	offset_shift_ = project::add_saturating(offset_shift_, later.offset_shift_);
	return true;
}

uint64_t BaselineLanes::merge_scope() const noexcept {
	// The owner's kind and id, the space and the id: an owner id past 2^27 may share a scope with another's
	constexpr uint64_t kOwnerIdMask = (uint64_t{1} << 27) - 1;
	return (uint64_t{std::to_underlying(at_.owner.kind)} << 61) | (uint64_t{std::to_underlying(at_.space)} << 59)
	       | ((uint64_t{at_.owner.id} & kOwnerIdMask) << 32) | uint64_t{at_.id.value};
}

void BaselineLanes::keep_baselines(const project::OwnerId& owner, const project::DocBaselines& before,
                                   const project::DocBaselines& after) {
	if (owner != at_.owner) {
		return;
	}
	// The step's versions move as the baseline did, saturating; the part an int32 cannot hold shifts every clip offset
	const int64_t moved =
	    int64_t{project::baseline_in(after, at_.space, at_.id)} - project::baseline_in(before, at_.space, at_.id);
	const int64_t target = int64_t{value_} + offset_shift_ + moved;
	value_ = saturated(target);
	offset_shift_ = target - value_;
	other_ = saturated(int64_t{other_} + moved);
}

} // namespace deluge::edits
