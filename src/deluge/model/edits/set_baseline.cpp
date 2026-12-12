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

#include "model/baselines.h"
#include "model/edits/cable_model.h"
#include "model/project_bridge/param_ids.h"
#include "model/song/song.h"
#include "modulation/params/structure_follow.h"
#include "processing/engines/audio_engine.h"
#include "project/baselines.h"
#include "project/song.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <limits>
#include <span>
#include <utility>
#include <vector>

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

/// @brief The baseline at @p at that @p table, @p at.owner's, holds; 0 where it holds none.
int32_t baseline_in(const project::DocBaselines& table, const project::BaselineAddress& at) {
	const auto read = [](const auto& map, const auto& key) -> int32_t {
		const auto found = map.find(key);
		return found != map.end() ? found->second : 0;
	};
	switch (at.space) {
	case project::ParamSpace::ENGINE:
		if (is_route(at)) {
			const auto found = table.routes.find(at.id);
			return found != table.routes.end() ? found->second.amount : 0;
		}
		return read(table.params, at.id);
	case project::ParamSpace::MIDI_CC:
		return read(table.ccs, static_cast<uint8_t>(at.id.value));
	case project::ParamSpace::EXPRESSION:
	case project::ParamSpace::ARP:
		return 0;
	}
	return 0;
}

} // namespace

std::expected<Inverse, Error> SetBaseline::apply(Context& ctx) {
	project::Song& model = ctx.model;
	const int32_t before = project::baseline_of(model.baselines, at_.owner, at_.space, at_.id);
	std::optional<uint8_t> before_polarity;
	std::vector<project::ClearedCable> cleared;
	bool creates = false; // a route new to the track: its undo makes no clear
	switch (at_.space) {
	case project::ParamSpace::ENGINE:
		if (is_route(at_)) {
			if (const Error refused = refusal(ctx); refused != Error::NONE) {
				return std::unexpected(refused);
			}
			const project::RouteBaseline route = model.baselines.route(at_.owner, at_.id);
			const project::RouteBaseline next{.amount = value_, .polarity = polarity_.value_or(route.polarity)};
			before_polarity = route.polarity;
			// An undone clear gives its cables back: its redo takes them again
			creates = route.amount == 0 && value_ != 0 && restore_.empty();
			project::set_route_baseline(model, at_.owner, at_.id, next);
			if (!restore_.empty()) {
				project::restore_route_cables(model, restore_);
				follow_cables(ctx.song, restore_);
			}
			else if (value_ == 0 && route.amount != 0 && !keeps_cables_) {
				cleared = project::clear_route_cables(model, at_.owner, at_.id, bridge::depthOfCableWord);
				follow_cables(ctx.song, cleared);
			}
		}
		else {
			project::set_baseline(model, at_.owner, at_.id, value_);
		}
		break;
	case project::ParamSpace::MIDI_CC:
		// The CC goes to each clip lacking it, which the undo keeps (#5425's): the inverse restores the baseline only
		model::set_cc_baseline(ctx.song, at_.owner, static_cast<uint8_t>(at_.id.value), value_);
		break;
	case project::ParamSpace::EXPRESSION:
	case project::ParamSpace::ARP:
		return std::unexpected(Error::UNSPECIFIED); // no baseline: such a lane plays over 0
	}
	project::shift_offsets(model, at_.owner, at_.space, at_.id, offset_shift_);
	model::follow_baselines(ctx.song, at_.owner);
	// The reverb's sidechain copies some of a sound's params and routes: they are read again before the next render
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	return make_inverse<SetBaseline>(at_, before, before_polarity, -offset_shift_, std::move(cleared), creates);
}

bool SetBaseline::absorb(ReversibleEdit& newer) {
	// Only a SetBaseline shares its merge key; there is no RTTI to ask
	auto& later = static_cast<SetBaseline&>(newer);
	restore_.insert(restore_.end(), std::make_move_iterator(later.restore_.begin()),
	                std::make_move_iterator(later.restore_.end()));
	return true;
}

Error SetBaseline::refusal(Context& ctx) const {
	if (!is_route(at_)) {
		return Error::NONE;
	}
	const project::Song& model = ctx.model;
	// Within an undo step, judged by what the whole step leaves: its slot-freeing records go back first
	const project::Baselines& baselines = ctx.step_end != nullptr ? *ctx.step_end : model.baselines;
	if (!restore_.empty()) {
		// An undone clear: each cable it took out needs its slot back, and each set which lacked the route, playing it
		// again, one for it (as a linked edit's route needs)
		const project::RouteBaseline route = model.baselines.route(at_.owner, at_.id);
		const project::RouteBaseline next{.amount = value_, .polarity = polarity_.value_or(route.polarity)};
		const std::array routes{at_.id};
		const bool fits =
		    project::cleared_cables_fit(model, baselines, at_.owner, at_.id, next, restore_, bridge::depthOfCableWord)
		    && (value_ == 0 || project::routes_fit(model, baselines, at_.owner, routes, bridge::depthOfCableWord));
		return fits ? Error::NONE : Error::TooManyPatchCables;
	}
	const std::array routes{at_.id};
	return value_ == 0 || project::routes_fit(model, baselines, at_.owner, routes, bridge::depthOfCableWord)
	           ? Error::NONE
	           : Error::TooManyPatchCables;
}

bool SetBaseline::may_refuse() const noexcept {
	return is_route(at_);
}

void SetBaseline::end_baselines(const project::Baselines& from, project::Baselines& into) const {
	if (!is_route(at_)) {
		return;
	}
	const auto [table, added] = into.by_owner.try_emplace(at_.owner);
	if (const auto found = from.by_owner.find(at_.owner); added && found != from.by_owner.end()) {
		table->second = found->second;
	}
	project::RouteBaseline& route = table->second.routes[at_.id];
	route.amount = value_;
	route.polarity = polarity_.value_or(route.polarity);
}

bool SetBaseline::frees_slots() const noexcept {
	return is_route(at_) && value_ == 0 && restore_.empty();
}

uint64_t SetBaseline::merge_scope() const noexcept {
	// The owner's kind and id, the space and the id: an owner id past 2^27 may share a scope with another's
	constexpr uint64_t kOwnerIdMask = (uint64_t{1} << 27) - 1;
	return (uint64_t{std::to_underlying(at_.owner.kind)} << 61) | (uint64_t{std::to_underlying(at_.space)} << 59)
	       | ((uint64_t{at_.owner.id} & kOwnerIdMask) << 32) | uint64_t{at_.id.value};
}

void SetBaseline::keep_baselines(const project::OwnerId& owner, const project::DocBaselines& before,
                                 const project::DocBaselines& after) {
	if (owner != at_.owner) {
		return;
	}
	// What this record restores moves as the baseline did; the part an int32 cannot hold shifts every clip offset
	const int64_t target =
	    int64_t{value_} + offset_shift_ + int64_t{baseline_in(after, at_)} - baseline_in(before, at_);
	value_ = static_cast<int32_t>(
	    std::clamp<int64_t>(target, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max()));
	offset_shift_ = target - value_;
	// A preset save that changed the route's polarity keeps it: this record restores what the save left
	if (is_route(at_) && polarity_) {
		const auto polarity_in = [&](const project::DocBaselines& t) {
			const auto found = t.routes.find(at_.id);
			return found != t.routes.end() ? found->second.polarity : project::RouteBaseline{}.polarity;
		};
		if (polarity_in(before) != polarity_in(after)) {
			polarity_ = polarity_in(after);
		}
	}
}

} // namespace deluge::edits
