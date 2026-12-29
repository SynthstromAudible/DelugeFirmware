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

#include "model/project_bridge/cable_bridge.h"

#include "base/error.h"
#include "instruments/classic/cable_codec.h"
#include "model/project_bridge/param_ids.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "project/automation_codec.h"
#include "project/lane_write_scope.h"
#include "project/param_automation.h"
#include "serialization/tree.h"
#include "util/notify.h"
import std.compat;
import deluge.instruments.classic.patch;
import deluge.serialization.value;

namespace deluge::bridge {

deluge::project::DocAutoParam amountOf(const deluge::serialization::Value& leaf, int32_t readAutomationUpToPos,
                                       Error* failure) {
	// A song saving param layers saves an amount as its layered lane, its offset from its route's baseline
	if (leaf.is_map()) {
		return deluge::project::decode_layered_lane(leaf, readAutomationUpToPos)
		    .value_or(deluge::project::DocAutoParam{});
	}
	// #5425's layered string: its clip value, which the song's baselines make an offset once taken, and its nodes
	if (const std::string* text = deluge::serialization::text_of(&leaf);
	    text != nullptr && deluge::project::is_layered_string(*text)) {
		auto layered = deluge::project::decode_layered_string(*text, readAutomationUpToPos);
		if (!layered) {
			if (layered.error() == deluge::project::LayeredStringError::OutOfMemory && failure != nullptr
			    && *failure == Error::NONE) {
				*failure = Error::INSUFFICIENT_RAM;
			}
			return {};
		}
		deluge::project::DocAutoParam lane;
		lane.clip_offset = layered->clip_value;
		lane.write_nodes() = std::move(layered->nodes);
		return lane;
	}
	return deluge::project::decode_automation(leaf, readAutomationUpToPos).value_or(deluge::project::DocAutoParam{});
}

std::vector<deluge::project::DocCableDepth> decodeCableDepths(const deluge::serialization::Value& patchCables,
                                                              int32_t readAutomationUpToPos) {
	const std::vector<deluge::instruments::classic::CableState> cables = deluge::instruments::classic::decode_cables(
	    patchCables, [readAutomationUpToPos](const deluge::serialization::Value& leaf) {
		    return containsSomething(leaf, readAutomationUpToPos);
	    });
	std::vector<deluge::project::DocCableDepth> lanes;
	for (const deluge::instruments::classic::CableDepthLeaf& leaf :
	     deluge::instruments::classic::depth_leaves(cables)) {
		lanes.push_back({.depth = leaf.depth, .amount = amountOf(*leaf.amount, readAutomationUpToPos)});
	}
	return lanes;
}

std::vector<deluge::project::DocCable> decodeCableList(const deluge::serialization::Value& patchCables,
                                                       int32_t readAutomationUpToPos) {
	const deluge::instruments::classic::DecodedCables decoded = deluge::instruments::classic::decode_cable_set(
	    patchCables, [readAutomationUpToPos](const deluge::serialization::Value& leaf) {
		    return containsSomething(leaf, readAutomationUpToPos);
	    });
	std::vector<deluge::project::DocCable> cables;
	cables.reserve(decoded.cables.size());
	for (const deluge::instruments::classic::CableState& state : decoded.cables) {
		cables.push_back({.depth = cableWordIdOf(state.depth()), .polarity = static_cast<uint8_t>(state.polarity)});
	}
	return cables;
}

bool containsSomething(const deluge::serialization::Value& leaf, int32_t readAutomationUpToPos) {
	if (leaf.is_map()) {
		return true; // a layered amount is an offset from its route's baseline: its cable is kept as saved
	}
	const deluge::project::DocAutoParam amount = amountOf(leaf, readAutomationUpToPos);
	return !amount.nodes().empty() || amount.clip_offset != 0;
}

void loadCables(PatchCableSet& set, const deluge::serialization::Value& patchCables, int32_t readAutomationUpToPos,
                Error* failure) {
	const deluge::project::LaneWriteScope load_scope{deluge::project::LaneWrite::Load}; // a read: no history holds it
	const deluge::instruments::classic::DecodedCables decoded = deluge::instruments::classic::decode_cable_set(
	    patchCables, [readAutomationUpToPos](const deluge::serialization::Value& leaf) {
		    return containsSomething(leaf, readAutomationUpToPos);
	    });
	// A file holding more cables than a voice can keeps the first, and says so; the load goes on (main #5403)
	if (decoded.over_limit) {
		deluge::base::notify::notice(Error::TooManyPatchCables);
	}
	const std::vector<deluge::instruments::classic::CableState>& cables = decoded.cables;
	set.truncateCables(0);
	for (const deluge::instruments::classic::CableState& state : cables) {
		const deluge::instruments::classic::patch::CableTarget target =
		    deluge::instruments::classic::patch::CableTarget{cableWordOf(state.depth())}.modulated();
		PatchCable* added =
		    set.appendCable({state.source,
			                 {target.word},
			                 static_cast<deluge::instruments::classic::patch::CablePolarity>(state.polarity)});
		if (added == nullptr) {
			break; // out of memory, or at kMaxNumPatchCables: keep the cables read so far
		}
		PatchCable& cable = *added;
		deluge::project::DocAutoParam amount = amountOf(*state.amount, readAutomationUpToPos, failure);
		*set.docForParam(set.numPatchCables - 1) = std::move(amount);
	}
}

} // namespace deluge::bridge
