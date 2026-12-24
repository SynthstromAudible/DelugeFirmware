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
/// @file
/// @brief A param manager's lanes taken from another version of it.

#include "project/param_automation.h"

import std.compat;

#include "plugin/types/param.h"

namespace deluge::project {
namespace {

/// @brief Each lane of @p into that @p from holds too takes @p from's.
void take_lanes(std::optional<DocParamSet>& into, const std::optional<DocParamSet>& from) {
	if (!into || !from) {
		return;
	}
	for (auto [at, lane] : std::views::enumerate(into->params)) {
		const deluge::plugin::ParamId id{into->first.value + static_cast<uint32_t>(at)};
		if (const DocAutoParam* other = from->find(id)) {
			lane = *other;
		}
	}
}

} // namespace

DocParamManager with_lanes_of(const DocParamManager& structure, const DocParamManager& lanes) {
	DocParamManager out = structure;
	for (auto [into, from] : std::views::zip(out.engine_params, lanes.engine_params)) {
		take_lanes(into, from);
	}
	take_lanes(out.expression, lanes.expression);
	take_lanes(out.arp, lanes.arp);
	for (DocCableDepth& depth : out.cable_depths) {
		const auto other = std::ranges::find(lanes.cable_depths, depth.depth, &DocCableDepth::depth);
		if (other != lanes.cable_depths.end()) {
			depth.amount = other->amount;
		}
	}
	for (DocMidiParam& cc : out.midi_params) {
		const auto other = std::ranges::find(lanes.midi_params, cc.cc, &DocMidiParam::cc);
		if (other != lanes.midi_params.end()) {
			cc.param = other->param;
		}
	}
	return out;
}

} // namespace deluge::project
