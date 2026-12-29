/*
 * Copyright © 2026 Mark Adams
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

#include "util/fixedpoint.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>

/// Unipolar patch cables move their destination by a fraction of the knob's full range, independent of where the
/// knob is: a cable at 50 with its source fully up adds the whole span. They're added to the knob's contribution
/// before bipolar cables apply.
///
/// Cables saved by 1.3/1.4 as "unipolar" used the old maths: added to exp/hybrid params at a fixed scale, multiplied
/// into linear params. The legacy* functions convert their amounts so old songs sound the same.
namespace deluge::modulation::unipolar {

/// Linear "1", and the neutral range adjustment
constexpr int32_t kOne = 1 << 29;

/// A unipolar cable's contribution to its destination, in the same units as the knob's contribution
/// (multiply_32x32_rshift32(preset, paramRange)): a cable at full strength with its source fully up adds paramRange,
/// the knob's whole span.
/// @param source the source value, 0 to 2^31-1
/// @param strength the cable's amount, -2^30 to 2^30
/// @param rangeAdjustment the cable's depth: 2^29 is neutral
[[gnu::always_inline]] inline int32_t offset(int32_t source, int32_t strength, int32_t rangeAdjustment,
                                             int32_t paramRange) {
	int32_t scaled = multiply_32x32_rshift32(source, strength);
	int32_t adjusted = signed_saturate<32 - 5>(multiply_32x32_rshift32(scaled, rangeAdjustment)) << 3;
	return signed_saturate<32 - 3>(multiply_32x32_rshift32(adjusted, paramRange)) << 3;
}

/// A linear param's running total before bipolar cables multiply in: "1" (2^29) plus the knob plus the unipolar
/// cables. It can't go below "0", and saturates at "4". The low 3 bits are cleared so that with no unipolar cables it
/// matches the old knob step (lshiftAndSaturate<3>(multiply_32x32_rshift32(2^29, knob + 2^29))) to the bit.
[[gnu::always_inline]] inline int32_t linearBase(int32_t knobContribution, int32_t unipolarSum) {
	int64_t total = int64_t{kOne} + knobContribution + unipolarSum;
	total = std::clamp<int64_t>(total, 0, std::numeric_limits<int32_t>::max());
	return static_cast<int32_t>(total) & ~7;
}

/// linearBase() with no unipolar cables
[[gnu::always_inline]] inline int32_t linearBase(int32_t knobContribution) {
	return std::max<int32_t>(add_saturate(knobContribution, kOne), 0) & ~7;
}

/// How much to scale a legacy unipolar cable's amount to an exp or hybrid param by: the old effect over the new.
/// @param doubledCables the param doubles its cables' sum (wave index), which unipolar cables now bypass
/// @param squaredAmount the cable's amount is squared before use (pitch, delay rate)
inline double legacyExpFactor(int32_t paramRange, bool doubledCables, bool squaredAmount) {
	double factor = static_cast<double>(kOne) / paramRange * (doubledCables ? 2 : 1);
	return squaredAmount ? std::sqrt(factor) : factor;
}

/// A legacy unipolar cable's amount to a linear param, converted. The old cable multiplied the knob's linear value B
/// by (1 + source x amount); the new one adds source x amount' x range, so amount' = amount x B / range. Exact for a
/// single cable at a fixed knob value.
inline int32_t legacyLinearAmount(int32_t amount, int32_t knobPreset, int32_t paramRange) {
	int64_t base = linearBase(multiply_32x32_rshift32(knobPreset, paramRange), 0);
	int64_t converted = int64_t{amount} * base / paramRange;
	return static_cast<int32_t>(std::clamp<int64_t>(converted, -(1 << 30), 1 << 30));
}

/// An automation node: the value at pos, ramped to from the previous node if interpolated, else jumped to.
struct Node {
	int32_t pos;
	int32_t value;
	bool interpolated;
};

/// An AutoParam's value at pos, with Deluge's semantics: hold the previous node's value, or ramp to the next node if
/// that one's interpolated, wrapping from the last node to the first across the loop's length.
/// @param constant the value when there are no nodes
inline int32_t valueAt(std::span<const Node> nodes, int32_t constant, int32_t pos, int32_t length) {
	if (nodes.empty()) {
		return constant;
	}
	auto next = std::upper_bound(nodes.begin(), nodes.end(), pos, [](int32_t p, Node const& n) { return p < n.pos; });
	int64_t prevPos;
	Node const* prev;
	if (next == nodes.begin()) {
		prev = &nodes.back();
		prevPos = int64_t{prev->pos} - length;
	}
	else {
		prev = &*(next - 1);
		prevPos = prev->pos;
	}
	if (prevPos == pos) {
		return prev->value;
	}
	Node const* nextNode = next == nodes.end() ? &nodes.front() : &*next;
	int64_t nextPos = next == nodes.end() ? int64_t{nextNode->pos} + length : int64_t{nextNode->pos};
	if (!nextNode->interpolated || nextPos == prevPos) {
		return prev->value;
	}
	int64_t delta = int64_t{nextNode->value} - prev->value;
	return static_cast<int32_t>(prev->value + delta * (pos - prevPos) / (nextPos - prevPos));
}

namespace detail {
inline Node const* nodeAt(std::span<const Node> nodes, int32_t pos) {
	auto it = std::lower_bound(nodes.begin(), nodes.end(), pos, [](Node const& n, int32_t p) { return n.pos < p; });
	return it != nodes.end() && it->pos == pos ? &*it : nullptr;
}

/// Whether nodes ramp over the segment ending at pos: the first node at or after pos (wrapping) is interpolated
inline bool rampsInto(std::span<const Node> nodes, int32_t pos) {
	if (nodes.empty()) {
		return false;
	}
	auto it = std::lower_bound(nodes.begin(), nodes.end(), pos, [](Node const& n, int32_t p) { return n.pos < p; });
	return (it == nodes.end() ? nodes.front() : *it).interpolated;
}
} // namespace detail

/// Whether a curve made from these two ramps to its node at pos: neither has a node there which it jumps to
inline bool interpolatedAt(std::span<const Node> a, std::span<const Node> b, int32_t pos) {
	Node const* nodeA = detail::nodeAt(a, pos);
	Node const* nodeB = detail::nodeAt(b, pos);
	return (nodeA == nullptr || nodeA->interpolated) && (nodeB == nullptr || nodeB->interpolated);
}

/// Converts a legacy unipolar cable's amount automation for a linear param, following the knob's automation.
/// Emits emit(pos, value, interpolated) once per output node, in no particular order, at every position either input
/// has a node. Exact when only one input is automated. Where both ramp across a segment the product is a curve,
/// approximated with three more nodes at the quarter points. Emits nothing if neither input is automated.
template <class Emit>
void remapLegacyLinearAutomation(std::span<const Node> knob, int32_t knobConst, std::span<const Node> amount,
                                 int32_t amountConst, int32_t paramRange, int32_t length, Emit emit) {
	auto convertedAt = [&](int32_t pos) {
		return legacyLinearAmount(valueAt(amount, amountConst, pos, length), valueAt(knob, knobConst, pos, length),
		                          paramRange);
	};

	// Walk the union of both inputs' positions in order
	size_t k = 0;
	size_t a = 0;
	int64_t previous = -1; // set below to the last union position minus length
	{
		int32_t last = std::numeric_limits<int32_t>::min();
		if (!knob.empty()) {
			last = std::max(last, knob.back().pos);
		}
		if (!amount.empty()) {
			last = std::max(last, amount.back().pos);
		}
		if (knob.empty() && amount.empty()) {
			return;
		}
		previous = int64_t{last} - length;
	}

	while (k < knob.size() || a < amount.size()) {
		int32_t pos;
		if (a >= amount.size() || (k < knob.size() && knob[k].pos <= amount[a].pos)) {
			pos = knob[k].pos;
		}
		else {
			pos = amount[a].pos;
		}
		while (k < knob.size() && knob[k].pos == pos) {
			k++;
		}
		while (a < amount.size() && amount[a].pos == pos) {
			a++;
		}

		bool interpolated = interpolatedAt(knob, amount, pos);
		emit(pos, convertedAt(pos), interpolated);

		int64_t span = pos - previous;
		if (interpolated && span >= 4 && detail::rampsInto(knob, pos) && detail::rampsInto(amount, pos)) {
			for (int32_t quarter = 1; quarter < 4; quarter++) {
				int64_t p = previous + span * quarter / 4;
				if (p < 0) {
					p += length;
				}
				emit(static_cast<int32_t>(p), convertedAt(static_cast<int32_t>(p)), true);
			}
		}
		previous = pos;
	}
}

} // namespace deluge::modulation::unipolar
