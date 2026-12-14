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

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::project {

/// @brief A lane, read-only: its base and its nodes, ascending by position. The render reads lanes through one, from a
///        published copy or, while lanes are written as they play, from the model's own.
struct LaneView {
	/// What the nodes' offsets are from: the lane's clip value (0 for a lane with absolute nodes), unclamped.
	int64_t reference{0};
	/// The lane's base: its clip value, clamped to the full int32 range.
	int32_t base{0};
	std::span<const RelativeParamNode> nodes;
	/// The range a node's value is clamped to when read.
	ParamRange range{kFullRange};

	[[nodiscard]] bool empty() const { return nodes.empty(); }
	[[nodiscard]] int32_t size() const { return static_cast<int32_t>(nodes.size()); }
	[[nodiscard]] const RelativeParamNode& operator[](int32_t i) const { return nodes[static_cast<size_t>(i)]; }
	/// @brief Node @p i's value, unclamped.
	[[nodiscard]] int64_t wide_value(int32_t i) const { return add_saturating(reference, (*this)[i].offset()); }
	/// @brief Node @p i's value, clamped to the lane's range.
	[[nodiscard]] int32_t value(int32_t i) const { return clamp_to(range, wide_value(i)); }
	/// @brief Index of the first node at or after @p key, as OrderedPosVector::firstAtOrAfter.
	/// @param key         The position searched for.
	/// @param search_from The index to search from.
	/// @return That index, or size() if there is none.
	[[nodiscard]] int32_t first_at_or_after(int32_t key, int32_t search_from = 0) const {
		auto it = std::ranges::lower_bound(nodes.begin() + search_from, nodes.end(), key, {}, &RelativeParamNode::pos);
		return static_cast<int32_t>(it - nodes.begin());
	}
	/// @brief The view of a model lane, valid while the lane is not changed.
	/// @param lane     The lane.
	/// @param baseline Its owner's baseline.
	/// @param range    Its param's range.
	/// @return Its reference, base and nodes.
	static LaneView of(const DocAutoParam& lane, int32_t baseline, ParamRange range) {
		return {.reference = node_reference(baseline, lane),
		        .base = base_value(baseline, lane),
		        .nodes = std::span<const RelativeParamNode>(lane.nodes().begin(), lane.nodes().end()),
		        .range = range};
	}
};

/// @brief The offset interpolated @p ticks of @p span ticks from @p from toward @p to, truncated toward zero as an
/// exact (to - from) * ticks / span would be, without overflowing for any offsets.
[[nodiscard]] constexpr int64_t interpolate_offset(int64_t from, int64_t to, int64_t ticks, int64_t span) {
	const int64_t distance = add_saturating(to, -from);
	return add_saturating(from, (distance / span) * ticks + ((distance % span) * ticks) / span);
}

} // namespace deluge::project
