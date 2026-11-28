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

#include "instruments/classic/cable_codec.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_serialization.h"
#include "modulation/automation/auto_param.h"
#include "modulation/patch/patch_cable_set.h"
#include "project/automation_codec.h"
#include "serialization/tree.h"
#include "synth/modulation/cable.h"

namespace deluge::bridge {

deluge::project::DocAutoParam amountOf(const deluge::serialization::Value& leaf, int32_t readAutomationUpToPos) {
	const std::string* text = deluge::serialization::text_of(&leaf);
	return text != nullptr ? deluge::project::decode_automation(*text, readAutomationUpToPos)
	                       : deluge::project::DocAutoParam{};
}

std::vector<deluge::project::DocCableDepth> decodeCableDepths(const deluge::serialization::Value& patchCables,
                                                              int32_t readAutomationUpToPos) {
	std::vector<deluge::project::DocCableDepth> lanes;
	for (const deluge::instruments::classic::CableState& state : deluge::instruments::classic::decode_cables(
	         patchCables, [readAutomationUpToPos](const deluge::serialization::Value& leaf) {
		         return containsSomething(leaf, readAutomationUpToPos);
	         })) {
		const deluge::plugin::ParamId depth = state.depth();
		if (depth == deluge::plugin::ParamId{}) {
			continue; // a cable whose depth has no id keeps its route and no lane
		}
		lanes.push_back({.depth = depth, .amount = amountOf(*state.amount, readAutomationUpToPos)});
	}
	return lanes;
}

bool containsSomething(const deluge::serialization::Value& leaf, int32_t readAutomationUpToPos) {
	const deluge::project::DocAutoParam amount = amountOf(leaf, readAutomationUpToPos);
	return !amount.nodes.empty() || amount.current_value != 0;
}

void loadCables(PatchCableSet& set, const deluge::serialization::Value& patchCables, int32_t readAutomationUpToPos) {
	const std::vector<deluge::instruments::classic::CableState> cables = deluge::instruments::classic::decode_cables(
	    patchCables, [readAutomationUpToPos](const deluge::serialization::Value& leaf) {
		    return containsSomething(leaf, readAutomationUpToPos);
	    });
	set.truncateCables(0);
	for (const deluge::instruments::classic::CableState& state : cables) {
		const deluge::synth::CableTarget target = deluge::synth::CableTarget{cableWordOf(state.depth())}.modulated();
		PatchCable* added =
		    set.appendCable({state.source, {target.word}, static_cast<deluge::synth::CablePolarity>(state.polarity)});
		if (added == nullptr) {
			break; // out of memory, or at kMaxNumPatchCables: keep the cables read so far
		}
		PatchCable& cable = *added;
		deluge::project::DocAutoParam amount = amountOf(*state.amount, readAutomationUpToPos);
		cable.param = AutoParam();
		cable.param.playBase(amount);
		*set.docForParam(set.numPatchCables - 1) = std::move(amount);
	}
}

} // namespace deluge::bridge
