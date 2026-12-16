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

#pragma once

#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/param_node.h"

#include <cstdint>
#include <vector>

/// A lane's values for tests, over baseline 0: the clip value is the base, and each node's value is the clip value plus
/// its offset.
namespace deluge::test {

/// @brief Node @p i of @p lane: its value.
[[nodiscard]] inline int64_t value_of_node(const project::DocAutoParam& lane, int32_t i) {
	return project::node_value(0, lane, lane.nodes()[i]);
}

/// @brief Give node @p i of @p lane the value @p value.
inline void set_value_of_node(project::DocAutoParam& lane, int32_t i, int64_t value) {
	project::set_node_value(0, lane, lane.write_nodes()[i], value);
}

/// @brief @p lane's nodes with their values outright over @p baseline, held to int32 for a spec to compare.
[[nodiscard]] inline std::vector<project::ParamNode> resolved_nodes(const project::DocAutoParam& lane,
                                                                    int32_t baseline = 0) {
	std::vector<project::ParamNode> out;
	out.reserve(lane.nodes().size());
	for (const project::RelativeParamNode& node : lane.nodes()) {
		out.push_back({.pos = node.pos,
		               .value = project::clamp_to(project::kFullRange, project::node_value(baseline, lane, node)),
		               .interpolated = node.interpolated()});
	}
	return out;
}

} // namespace deluge::test
