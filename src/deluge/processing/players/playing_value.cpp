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

#include "processing/players/playing_value.h"
#include "board_config.h" // PLACE_SDRAM_TEXT: thread-mode work
#include "memory/heaps.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param_collection.h"
#include "processing/players/address_index.h"
#include "processing/players/binding.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include <cstdint>
#include <optional>

namespace deluge::players {

std::optional<int32_t> playingValue(const ParamCollection& collection, int32_t key) {
	const Binding* binding = collection.binding();
	return binding != nullptr ? binding->played(collection, key) : std::nullopt;
}

PLACE_SDRAM_TEXT std::optional<int32_t> playingValue(::Song& song, const project::ParamAddress& address) {
	const std::optional<bridge::LaneTarget> lane = AddressIndex::instance().lane(song, address);
	return lane && lane->collection != nullptr ? playingValue(*lane->collection, lane->param_id) : std::nullopt;
}

PLACE_SDRAM_TEXT int32_t shownValue(::Song& song, const project::ParamAddress& address) {
	const std::optional<bridge::LaneTarget> lane = AddressIndex::instance().lane(song, address);
	return lane && lane->collection != nullptr ? shownValue(*lane->collection, lane->param_id) : 0;
}

PLACE_SDRAM_TEXT ParamCollection* collectionByAddress(const bridge::LaneTarget& lane) {
#ifdef DELUGE_HOST
	// The lane was resolved by its caller just now; its address must name the same collection (host net)
	if (lane.address && lane.song != nullptr && !memory::onRenderTier()
	    && AddressIndex::instance().find(*lane.song, *lane.address) != lane.collection) {
		addressIndexSplits++;
	}
#endif
	return lane.collection;
}

PLACE_SDRAM_TEXT int32_t shownValue(const bridge::LaneTarget& lane) {
	ParamCollection* collection = collectionByAddress(lane);
	return collection != nullptr ? shownValue(*collection, lane.param_id) : 0;
}

PLACE_SDRAM_TEXT std::optional<bool> playingOverride(const bridge::LaneTarget& lane) {
	ParamCollection* collection = collectionByAddress(lane);
	return collection != nullptr ? playingOverride(*collection, lane.param_id) : std::nullopt;
}

PLACE_SDRAM_TEXT std::optional<bool> playingOverride(::Song& song, const project::ParamAddress& address) {
	const std::optional<bridge::LaneTarget> lane = AddressIndex::instance().lane(song, address);
	return lane && lane->collection != nullptr ? playingOverride(*lane->collection, lane->param_id) : std::nullopt;
}

namespace {
/// What lane @p key of @p collection, a set no player plays, holds: the model's lane, a set no player plays having no
/// transient state. An unautomated lane its base; an automated one its value where a player last played the set or a
/// seek or grab last positioned it, or, never positioned, its base.
int32_t unplayedValue(const ParamCollection& collection, int32_t key) {
	const auto at = [&](project::LaneView lane, int32_t base) {
		return lane.empty() || !collection.positioned()
		           ? base
		           : project::getValueAtPos(lane, static_cast<uint32_t>(collection.lastPlayedPos()),
		                                    collection.lastPlayedLength(), collection.lastPlayedReversed());
	};
	// The model's lane, else the published one (a set whose model holds no store of its own); the render reads only
	// the published one
	const bool render = memory::onRenderTier();
	if (const project::DocAutoParam* lane =
	        render ? nullptr : const_cast<ParamCollection&>(collection).findDocParamForKey(key)) {
		const int32_t baseline = const_cast<ParamCollection&>(collection).baselineOf(key);
		const project::ParamRange range = const_cast<ParamCollection&>(collection).paramRange();
		return at(project::LaneView::of(*lane, baseline, range), project::base_value(baseline, *lane, range));
	}
	if (const modulation::LaneSnapshot* published = collection.published()) {
		if (const std::optional<int32_t> base = published->base_value(key)) {
			const modulation::PublishedLane* lane = published->find(key);
			return at(lane != nullptr ? lane->view(published->frame(key)) : project::LaneView{}, *base);
		}
	}
	else if (render) {
		modulation::noteRenderUnpublishedRead(); // a collection not yet published: the render reads no model
	}
	return 0; // a lane neither the model nor its publication holds
}

} // namespace

bool containsSomething(const ParamCollection& collection, int32_t key, uint32_t neutral) {
	if (memory::onRenderTier()) {
		// The render reads the published lane
		const modulation::LaneSnapshot* published = collection.published();
		if (published == nullptr) {
			modulation::noteRenderUnpublishedRead();
		}
		const modulation::PublishedLane* lane = published != nullptr ? published->find(key) : nullptr;
		return (lane != nullptr && lane->count != 0) || static_cast<uint32_t>(shownValue(collection, key)) != neutral;
	}
	const project::DocAutoParam* lane = const_cast<ParamCollection&>(collection).findDocParamForKey(key);
	return (lane != nullptr && !lane->nodes().empty()) || static_cast<uint32_t>(shownValue(collection, key)) != neutral;
}

// Not in SDRAM: the render reaches both through ManagerReads
int32_t shownValue(const ParamCollection& collection, int32_t key) {
	if (const std::optional<int32_t> playing = playingValue(collection, key)) {
		return *playing;
	}
	return unplayedValue(collection, key);
}

int32_t shownValue(const ModelStackWithAutoParam& stack) {
	if (stack.paramCollection != nullptr) {
		if (const std::optional<int32_t> playing = playingValue(*stack.paramCollection, stack.paramId)) {
			return *playing;
		}
		return unplayedValue(*stack.paramCollection, stack.paramId);
	}
	return 0; // a stack with no collection holds no lane
}

int32_t valuePossiblyAtPos(ModelStackWithAutoParam& stack, int32_t pos) {
	return valuePossiblyAtPos(bridge::target_of(stack, std::nullopt), pos);
}

int32_t valuePossiblyAtPos(const bridge::LaneTarget& lane, int32_t pos) {
	if (pos < 0 || lane.auto_param == nullptr) {
		return shownValue(lane);
	}
	return automation::value_at_pos(lane, static_cast<uint32_t>(pos), automation::loop_length_of(lane));
}

std::optional<bool> playingOverride(const ParamCollection& collection, int32_t key) {
	const Binding* binding = collection.binding();
	if (binding == nullptr || !binding->played(collection, key)) {
		return std::nullopt;
	}
	return binding->overriding(collection, key);
}

} // namespace deluge::players
