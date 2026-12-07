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
#include "model/model_stack.h"
#include "model/project_bridge/param_stack.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param_collection.h"
#include "processing/players/binding.h"
#include "project/param_edit.h"

namespace deluge::players {

std::optional<int32_t> playingValue(const ParamCollection& collection, int32_t key) {
	const Binding* binding = collection.binding();
	return binding != nullptr ? binding->played(collection, key) : std::nullopt;
}

PLACE_SDRAM_TEXT std::optional<int32_t> playingValue(::Song& song, const project::ParamAddress& address) {
	const std::optional<bridge::LaneTarget> lane = bridge::lane_at(song, address);
	return lane && lane->collection != nullptr ? playingValue(*lane->collection, lane->param_id) : std::nullopt;
}

namespace {
/// The value of lane @p key of @p collection, a set a player played and plays no longer, or nothing for any other set.
std::optional<int32_t> unplayedValue(const ParamCollection& collection, int32_t key) {
	// A set a player played and plays no longer: its manager has not stepped it since, so its lanes say what it holds,
	// at the position it was last played (a bound set's key with no slot yet, a cable just made, keeps its cursor)
	if (collection.binding() == nullptr && collection.playedByPlayers()) {
		const auto at = [&](project::LaneView lane, int32_t base) {
			return lane.empty() ? base
			                    : project::getValueAtPos(lane, static_cast<uint32_t>(collection.lastPlayedPos()),
			                                             collection.lastPlayedLength(), false);
		};
		// The model's lane, else the published one (a set whose model holds no store of its own)
		if (const project::DocAutoParam* lane = const_cast<ParamCollection&>(collection).findDocParamForKey(key)) {
			return at(project::LaneView::of(*lane), lane->current_value);
		}
		if (const modulation::LaneSnapshot* published = collection.published()) {
			if (const std::optional<int32_t> base = published->base(key)) {
				const modulation::PublishedLane* lane = published->find(key);
				return at(lane != nullptr ? lane->view() : project::LaneView{}, *base);
			}
		}
	}
	return std::nullopt;
}
} // namespace

bool containsSomething(const ParamCollection& collection, int32_t key, uint32_t neutral) {
	const project::DocAutoParam* lane = const_cast<ParamCollection&>(collection).findDocParamForKey(key);
	return (lane != nullptr && !lane->nodes.empty()) || static_cast<uint32_t>(shownValue(collection, key)) != neutral;
}

// Not in SDRAM: the render reaches both through ManagerReads
int32_t shownValue(const ParamCollection& collection, int32_t key) {
	if (const std::optional<int32_t> playing = playingValue(collection, key)) {
		return *playing;
	}
	if (const std::optional<int32_t> unplayed = unplayedValue(collection, key)) {
		return *unplayed;
	}
	const AutoParam* cursor = collection.cursorFor(key);
	return cursor != nullptr ? cursor->getCurrentValue() : 0;
}

int32_t shownValue(const ModelStackWithAutoParam& stack) {
	if (stack.paramCollection != nullptr) {
		if (const std::optional<int32_t> playing = playingValue(*stack.paramCollection, stack.paramId)) {
			return *playing;
		}
		if (const std::optional<int32_t> unplayed = unplayedValue(*stack.paramCollection, stack.paramId)) {
			return *unplayed;
		}
	}
	return stack.autoParam != nullptr ? stack.autoParam->getCurrentValue() : 0;
}

int32_t valuePossiblyAtPos(ModelStackWithAutoParam& stack, int32_t pos) {
	if (pos < 0 || stack.autoParam == nullptr) {
		return shownValue(stack);
	}
	return stack.autoParam->getValueAtPos(pos, &stack);
}

std::optional<bool> playingOverride(const ParamCollection& collection, int32_t key) {
	const Binding* binding = collection.binding();
	if (binding == nullptr || !binding->played(collection, key)) {
		return std::nullopt;
	}
	return binding->overriding(collection, key);
}

} // namespace deluge::players
