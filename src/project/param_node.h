/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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
#include "project/ordered_pos_vector.h"

import std.compat;

namespace deluge::project {

/// @brief One automation point with its value outright: a value at a position, optionally ramped to from the previous
/// point. What the clipboard and stolen nodes carry; a lane holds RelativeParamNodes. The value is whole, unclamped,
/// so a ramp past a limit copied or stolen and put back is the ramp it was.
struct ParamNode {
	/// Position, in ticks from the start of the automated span.
	int32_t pos{0};
	/// The value at this node, unclamped.
	///
	/// A patch cable's depth plays within [-2^30, 2^30] while every other param uses the full int32 range (even a
	/// unipolar one), so automation converted from a cable to another param is doubled (cable_to_param_value()) and the
	/// other way halved.
	int64_t value{0};
	/// Whether the value should be interpolated from the previous node to this one.
	///
	/// When false, the value should change only when this node is actually reached.
	bool interpolated{false};

	bool operator==(const ParamNode&) const = default;

	/// The render reads and, recording, writes node vectors: an insert or erase at an index worked out beforehand
	/// belongs inside a compound edit (ModelEdit::NodesAtIndex, checked by the host's probe).
	static constexpr bool kIndexedEditsAreCompound = true;
	/// An automation lane's node: its vector's edits are a lane's (ModelEdit::LaneNodes).
	static constexpr bool kLaneNode = true;
};

/// @brief One automation point of a layered lane: its offset from the lane's clip value at a position, optionally
/// ramped
///        to from the previous point. Offsets are 63-bit signed and saturate; the word is two 32-bit halves, so the
///        node is 12 bytes and 4-byte aligned like ParamNode.
struct RelativeParamNode {
	/// Position, in ticks from the start of the automated span.
	int32_t pos{0};
	/// The packed word, low and high halves: bit 63 the interpolation, bits 0-62 the signed offset. Read and write it
	/// through the accessors.
	uint32_t packed_low{0};
	uint32_t packed_high{0};

	static constexpr int64_t kMaxOffset = (int64_t{1} << 62) - 1;
	static constexpr int64_t kMinOffset = -(int64_t{1} << 62);
	static constexpr uint64_t kInterpolatedBit = uint64_t{1} << 63;
	static constexpr uint64_t kOffsetMask = kInterpolatedBit - 1;

	/// @brief The node's offset from its lane's clip value.
	[[nodiscard]] constexpr int64_t offset() const {
		// The low 63 bits, sign-extended from bit 62
		const uint64_t bits = word() & kOffsetMask;
		return static_cast<int64_t>(bits << 1) >> 1;
	}
	/// @brief Set the offset, saturated to 63 bits.
	constexpr void set_offset(int64_t offset) {
		int64_t saturated = offset;
		if (saturated > kMaxOffset) {
			saturated = kMaxOffset;
		}
		else if (saturated < kMinOffset) {
			saturated = kMinOffset;
		}
		set_word((word() & kInterpolatedBit) | (static_cast<uint64_t>(saturated) & kOffsetMask));
	}
	/// @brief Whether the value ramps from the previous node to this one (else it changes on reaching it).
	[[nodiscard]] constexpr bool interpolated() const { return (word() & kInterpolatedBit) != 0; }
	constexpr void set_interpolated(bool interpolated) {
		set_word(interpolated ? word() | kInterpolatedBit : word() & ~kInterpolatedBit);
	}
	/// @brief The packed word.
	[[nodiscard]] constexpr uint64_t word() const { return (uint64_t{packed_high} << 32) | packed_low; }
	constexpr void set_word(uint64_t word) {
		packed_low = static_cast<uint32_t>(word);
		packed_high = static_cast<uint32_t>(word >> 32);
	}

	bool operator==(const RelativeParamNode&) const = default;

	/// As ParamNode's: an insert or erase at an index worked out beforehand belongs inside a compound edit.
	static constexpr bool kIndexedEditsAreCompound = true;
	/// An automation lane's node: its vector's edits are a lane's (ModelEdit::LaneNodes).
	static constexpr bool kLaneNode = true;
};
static_assert(sizeof(RelativeParamNode) == 12);
static_assert(alignof(RelativeParamNode) == 4);

/// @brief A lane's automation: its points in ascending position, each an offset from the lane's clip value.
using ParamNodeVector = OrderedPosVector<RelativeParamNode>;

} // namespace deluge::project
