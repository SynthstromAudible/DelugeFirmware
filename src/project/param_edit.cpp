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

#include "project/param_edit.h"
#include "project/edit_guard.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <expected>
#include <limits>
#include <optional>
#include <span>

namespace deluge::project {

// Every kernel that edits nodes holds one EditGuard (ModelEdit::NODE_KERNEL) across its whole body. The render walks
// these nodes and, on the device, preempts at any instruction: between two node ops it would see a half-done edit,
// and an index the kernel computed before it could be stale after a render-side record write.

int32_t setNodeAtPos(LaneFrame frame, DocAutoParam& p, int32_t pos, int32_t value, bool interpolate) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& nodes = p.write_nodes();
	// nodes are kept sorted ascending by pos; find the first node at or after pos.
	auto it = std::ranges::lower_bound(nodes, pos, {}, &RelativeParamNode::pos);
	auto i = static_cast<int32_t>(it - nodes.begin());
	if (it == nodes.end() || it->pos != pos) {
		(void)nodes.insertAt(i); // no node exactly at pos — create one at its sorted position
	}
	nodes[i].pos = pos;
	set_node_value(frame.baseline, p, nodes[i], value);
	nodes[i].set_interpolated(interpolate);
	return i;
}

namespace {

// The offset @p nodes play at @p pos: the stepped node's, or the line between two nodes' offsets. @p nodes is not
// empty.
int64_t offsetAtPos(std::span<const RelativeParamNode> nodes, uint32_t pos, int32_t loopLength, bool reversed) {
	const auto size = static_cast<int32_t>(nodes.size());

	// firstAtOrAfter(pos + !reversed): index of the first node at or after the search key.
	const int32_t searchKey = static_cast<int32_t>(pos + static_cast<uint32_t>(!reversed));
	auto rightIt = std::ranges::lower_bound(nodes, searchKey, {}, &RelativeParamNode::pos);
	int32_t rightI = static_cast<int32_t>(rightIt - nodes.begin());
	if (rightI >= size) {
		rightI = 0; // wrap: past the last node, the "right" neighbour is the first (loop point)
	}
	const RelativeParamNode& rightNode = nodes[static_cast<size_t>(rightI)];

	int32_t leftI = rightI - 1;
	if (leftI < 0) {
		leftI += size; // wrap: before the first node, the "left" neighbour is the last (loop point)
	}
	const RelativeParamNode& leftNode = nodes[static_cast<size_t>(leftI)];
	if (!rightNode.interpolated()) {
		return leftNode.offset(); // stepped node: hold the left value
	}

	int32_t ticksSinceLeftNode = static_cast<int32_t>(pos - static_cast<uint32_t>(leftNode.pos));
	if (ticksSinceLeftNode == 0) {
		return leftNode.offset();
	}

	if (ticksSinceLeftNode < 0) { // pos is left of the leftmost node — wrap across the loop point
		if (loopLength == 2147483647) {
			// Infinite length, and we know we're interpolating: we'd have arrived at the next node's value.
			return rightNode.offset();
		}
		ticksSinceLeftNode += loopLength;
	}

	int32_t ticksBetweenNodes = rightNode.pos - leftNode.pos;
	if (ticksBetweenNodes <= 0) { // right node wrapped to before the left node — span crosses the loop point
		if (loopLength == 2147483647) {
			return leftNode.offset(); // infinite length: still on the previous node's value
		}
		ticksBetweenNodes += loopLength;
	}

	return interpolate_offset(leftNode.offset(), rightNode.offset(), ticksSinceLeftNode, ticksBetweenNodes);
}

std::span<const RelativeParamNode> spanOf(const ParamNodeVector& nodes) {
	return {nodes.begin(), nodes.end()};
}

// The offset from @p p's node reference that it plays at @p pos: its clip value's where it has no nodes.
int64_t offsetAt(LaneFrame frame, const DocAutoParam& p, uint32_t pos, int32_t loopLength, bool reversed = false) {
	if (p.nodes().empty()) {
		return add_saturating(clip_value(frame.baseline, p), -node_reference(frame.baseline, p));
	}
	return offsetAtPos(spanOf(p.nodes()), pos, loopLength, reversed);
}

} // namespace

int32_t getValueAtPos(LaneFrame frame, const DocAutoParam& p, uint32_t pos, int32_t loopLength, bool reversed) {
	return getValueAtPos(LaneView::of(p, frame.baseline, frame.range), pos, loopLength, reversed);
}

int32_t getValueAtPos(LaneView lane, uint32_t pos, int32_t loopLength, bool reversed) {
	if (lane.nodes.empty()) {
		return lane.base;
	}
	return clamp_to(lane.range, wide_value_at_pos(lane, pos, loopLength, reversed));
}

int64_t wide_value_at_pos(LaneView lane, uint32_t pos, int32_t length, bool reversed) {
	if (lane.nodes.empty()) {
		return lane.base;
	}
	return add_saturating(lane.reference, offsetAtPos(lane.nodes, pos, length, reversed));
}

int32_t getDistanceToNextNode(const DocAutoParam& p, int32_t pos, int32_t loopLength, bool reversed) {
	const auto& nodes = p.nodes();
	if (nodes.empty()) {
		return loopLength;
	}

	const auto size = static_cast<int32_t>(nodes.size());

	// firstAtOrAfter(pos + !reversed) - reversed: the node bounding `pos` in the playback direction.
	const int32_t searchKey = pos + static_cast<int32_t>(!reversed);
	auto it = std::ranges::lower_bound(nodes, searchKey, {}, &RelativeParamNode::pos);
	int32_t i = static_cast<int32_t>(it - nodes.begin()) - static_cast<int32_t>(reversed);
	if (i == -1) {
		i = size - 1; // wrap: before the first node, the previous node is the last (loop point)
	}
	else if (i == size) {
		i = 0; // wrap: past the last node, the next node is the first (loop point)
	}

	const RelativeParamNode& node = nodes[i];
	int32_t distance = node.pos - pos;
	if (reversed) {
		distance = -distance;
	}
	if (distance <= 0) {
		distance += loopLength; // node is at/behind pos in our direction — the next hit is a loop away
	}
	return distance;
}

void insertTime(DocAutoParam& p, int32_t pos, int32_t lengthToInsert) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& nodes = p.write_nodes();
	auto it = std::ranges::lower_bound(nodes, pos, {}, &RelativeParamNode::pos);
	for (; it != nodes.end(); ++it) {
		it->pos += lengthToInsert;
	}
}

void remove_inserted_time(DocAutoParam& lane, int32_t pos, int32_t length) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& nodes = lane.write_nodes();
	const auto gap = std::ranges::lower_bound(nodes, pos, {}, &RelativeParamNode::pos);
	const auto after = std::ranges::lower_bound(gap, nodes.end(), pos + length, {}, &RelativeParamNode::pos);
	for (auto it = after; it != nodes.end(); ++it) {
		it->pos -= length;
	}
	nodes.erase(gap, after);
}

void shiftHorizontally(DocAutoParam& p, int32_t amount, int32_t effectiveLength) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& nodes = p.write_nodes();
	if (nodes.empty()) {
		return;
	}

	// The song's automation runs on past the arrangement, so it can hold nodes at or past the length shifted over (a
	// region entered on the arrangement's last step ends there). Those stay put, and only the nodes within the length
	// shift round it (main #5459's AutoParam::shiftHorizontally).
	const auto within_end = std::ranges::lower_bound(nodes, effectiveLength, {}, &RelativeParamNode::pos);
	if (within_end != nodes.end()) {
		amount %= effectiveLength;
		if (amount < 0) {
			amount += effectiveLength;
		}
		if (amount == 0 || nodes.begin() == within_end) {
			return;
		}
		const auto first_wrapping =
		    std::ranges::lower_bound(nodes.begin(), within_end, effectiveLength - amount, {}, &RelativeParamNode::pos);
		for (auto it = nodes.begin(); it != within_end; ++it) {
			it->pos += it < first_wrapping ? amount : amount - effectiveLength;
		}
		std::rotate(nodes.begin(), first_wrapping, within_end);
		return;
	}

	// Wrap the amount to the length.
	if (amount >= effectiveLength) {
		amount = static_cast<int32_t>(static_cast<uint32_t>(amount) % static_cast<uint32_t>(effectiveLength));
	}
	else if (amount <= -effectiveLength) {
		amount = -static_cast<int32_t>(static_cast<uint32_t>(-amount) % static_cast<uint32_t>(effectiveLength));
	}
	if (amount == 0) {
		return;
	}

	int32_t cutoffPos = -amount;
	if (cutoffPos < 0) {
		cutoffPos += effectiveLength;
	}
	if (amount < 0) {
		amount += effectiveLength;
	}

	auto cutoffIt = std::ranges::lower_bound(nodes, cutoffPos, {}, &RelativeParamNode::pos);
	const auto cutoffIndex = static_cast<int32_t>(cutoffIt - nodes.begin());

	for (int32_t i = 0; i < cutoffIndex; i++) {
		nodes[i].pos += amount;
	}
	for (int32_t i = cutoffIndex; i < static_cast<int32_t>(nodes.size()); i++) {
		nodes[i].pos += amount - effectiveLength;
	}

	std::rotate(nodes.begin(), nodes.begin() + cutoffIndex, nodes.end());
}

namespace {

// Rounding arithmetic right shift.
int32_t rshiftRoundSigned(int32_t value, uint32_t rshift) {
	// value / 2^rshift rounded half up: the shifted value plus the bit just below it, which cannot overflow as adding
	// the half first would near INT32_MAX
	return (value >> rshift) + ((value >> (rshift - 1)) & 1);
}
int32_t firstAtOrAfter(const ParamNodeVector& nodes, int32_t key) {
	auto it = std::ranges::lower_bound(nodes, key, {}, &RelativeParamNode::pos);
	return static_cast<int32_t>(it - nodes.begin());
}

// Drop every node at or after `pos`.
void deleteNodesBeyond(ParamNodeVector& nodes, int32_t pos) {
	nodes.erase(nodes.begin() + firstAtOrAfter(nodes, pos), nodes.end());
}

// Non-pingpong tiling (as OrderedPosVector::generateRepeats). Tiles the contents (all before wrapPoint)
// out to endPos.
void tileRepeats(ParamNodeVector& nodes, int32_t wrapPoint, int32_t endPos) {
	if (nodes.empty()) {
		return;
	}
	int32_t numCompleteRepeats = static_cast<int32_t>(static_cast<uint32_t>(endPos) / static_cast<uint32_t>(wrapPoint));
	int32_t endPosWithinFirstRepeat = endPos - numCompleteRepeats * wrapPoint;
	int32_t iEndPosWithinFirstRepeat = firstAtOrAfter(nodes, endPosWithinFirstRepeat);

	// Take firstAtOrAfter(wrapPoint) rather than size() so any nodes >= wrapPoint are ignored/chopped.
	int32_t oldNum = firstAtOrAfter(nodes, wrapPoint);
	int32_t newNum = oldNum * numCompleteRepeats + iEndPosWithinFirstRepeat;

	nodes.resize(newNum);

	for (int32_t r = 1; r <= numCompleteRepeats; r++) {
		for (int32_t i = 0; i < oldNum; i++) {
			if (r == numCompleteRepeats && i >= iEndPosWithinFirstRepeat) {
				break;
			}
			nodes[i + oldNum * r] = nodes[i];
			nodes[i + oldNum * r].pos = nodes[i].pos + wrapPoint * r;
		}
	}
}
} // namespace

void shiftValues(DocAutoParam& p, int32_t offset) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	p.clip_offset = add_saturating(p.clip_offset, offset);
	if (p.absolute_nodes) {
		for (RelativeParamNode& node : p.write_nodes()) {
			node.set_offset(add_saturating(node.offset(), offset));
		}
	}
}

void generateRepeats(DocAutoParam& p, uint32_t oldLength, uint32_t newLength, bool shouldPingpong) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& nodes = p.write_nodes();
	if (nodes.empty()) {
		return;
	}

	// When recording session to arranger you can end up with nodes beyond the Clip's length; remove them now.
	deleteNodesBeyond(nodes, static_cast<int32_t>(oldLength) + nodes[0].pos);

	if (!shouldPingpong) {
		tileRepeats(nodes, static_cast<int32_t>(oldLength), static_cast<int32_t>(newLength));
		return;
	}

	// Pingponging: each odd repeat is mirrored, so we tile by hand.
	bool nothingAtZero = nodes[0].pos != 0;

	// A pingpong reverses direction at pos 0; if there's no node there, synthesise one carrying the value at 0
	// so the seam sounds continuous (always place it).
	if (nothingAtZero) {
		const RelativeParamNode& nodeBeforeWrap = nodes[nodes.size() - 1];
		const RelativeParamNode& nodeAfterWrap = nodes[0];
		bool nodeAfterWrapIsInterpolated = nodeAfterWrap.interpolated();

		const int32_t ticks_since_left = static_cast<int32_t>(oldLength) - nodeBeforeWrap.pos;
		const int64_t valueAtZero = nodeAfterWrapIsInterpolated
		                                ? interpolate_offset(nodeBeforeWrap.offset(), nodeAfterWrap.offset(),
		                                                     ticks_since_left, ticks_since_left + nodeAfterWrap.pos)
		                                : nodeBeforeWrap.offset();

		(void)nodes.insertAt(0); // invalidates the references above (no longer used)
		RelativeParamNode& zeroNode = nodes[0];
		zeroNode.pos = 0;
		zeroNode.set_offset(valueAtZero);
		zeroNode.set_interpolated(nodeAfterWrapIsInterpolated);

		nothingAtZero = false;
	}

	int32_t numRepeats =
	    static_cast<int32_t>((newLength - 1) / oldLength) + 1; // rounded up, incl. the existing first repeat

	int32_t numNodesBefore = static_cast<int32_t>(nodes.size());

	int32_t numToInsert = (numRepeats - 1) * numNodesBefore;
	if (numToInsert) {
		(void)nodes.insertAt(numNodesBefore, numToInsert);
	}

	int32_t highestNodeIndex = numNodesBefore - 1;

	for (int32_t r = 1; r < numRepeats; r++) {
		for (int32_t iNewWithinRepeat = 0; iNewWithinRepeat < numNodesBefore; iNewWithinRepeat++) {
			int32_t iOld = iNewWithinRepeat;

			if (r & 1) {
				iOld = -iOld - static_cast<int32_t>(nothingAtZero);
				if (iOld < 0) {
					iOld += numNodesBefore;
				}
			}

			const RelativeParamNode& oldNode = nodes[iOld];
			int32_t newPos = oldNode.pos;

			if (r & 1) {
				newPos = -newPos;
				if (newPos < 0) {
					newPos += static_cast<int32_t>(oldLength);
				}
			}

			newPos += static_cast<int32_t>(oldLength) * r;
			if (newPos >= static_cast<int32_t>(newLength)) {
				break; // stop part-way through the final (partial) repeat
			}

			int64_t newValue = oldNode.offset();
			bool newInterpolated = oldNode.interpolated();

			// If reversing, the node's characteristics change (value from its left neighbour, interp from its right).
			if (r & 1) {
				if (!oldNode.interpolated()) {
					int32_t iOldToLeft = iOld - 1;
					if (iOldToLeft < 0) {
						iOldToLeft += numNodesBefore;
					}
					newValue = nodes[iOldToLeft].offset();
				}

				int32_t iOldToRight = iOld + 1;
				if (iOldToRight >= numNodesBefore) {
					iOldToRight = 0;
				}
				newInterpolated = nodes[iOldToRight].interpolated();
			}

			int32_t iNew = iNewWithinRepeat + numNodesBefore * r;
			RelativeParamNode& newNode = nodes[iNew];
			newNode.pos = newPos;
			newNode.set_offset(newValue);
			newNode.set_interpolated(newInterpolated);

			highestNodeIndex = iNew;
		}
	}

	int32_t newNumNodes = highestNodeIndex + 1;
	if (static_cast<int32_t>(nodes.size()) > newNumNodes) {
		nodes.erase(nodes.begin() + newNumNodes, nodes.end());
	}
}

namespace {

constexpr int kLeft = 0;
constexpr int kRight = 1;

/// A region's edges on the loop, left and right, and the interpolation of the nodes put at them.
struct RegionEdges {
	std::array<int32_t, 2> positions{};
	bool any_wrap{false}; ///< the region crosses the loop point, so its right edge is left of its left
	bool interpolate_left{false};
	bool interpolate_right{false};
};

/// @brief The edges of the region @p length long from @p start_pos in playback order, cut short at @p cut_pos, or
/// nullopt when nothing of it is left before the cut.
std::optional<RegionEdges> region_edges(int32_t start_pos, int32_t length, bool interpolate_left,
                                        bool interpolate_right, int32_t effective_length, bool reversed,
                                        bool recording_linearly, int32_t cut_pos) {
	RegionEdges edges{.interpolate_left = interpolate_left, .interpolate_right = interpolate_right};
	if (!reversed) {
		edges.positions[kLeft] = start_pos;
		if (length >= cut_pos - start_pos) { // the cut comes first: the region ends there, with no ramp out
			if (cut_pos <= start_pos) {
				return std::nullopt;
			}
			edges.interpolate_right = false;
			edges.any_wrap = cut_pos >= effective_length;
			edges.positions[kRight] = edges.any_wrap ? 0 : cut_pos; // no node right at the loop length
			return edges;
		}
		edges.positions[kRight] = start_pos + length;
		edges.any_wrap = edges.positions[kRight] >= effective_length;
		if (edges.any_wrap) {
			// Recording linearly the clip grows rather than loops, so the region stops at the loop length
			edges.positions[kRight] = recording_linearly ? 0 : edges.positions[kRight] - effective_length;
		}
		return edges;
	}
	if (start_pos < cut_pos) {
		return std::nullopt;
	}
	edges.positions[kRight] = start_pos;
	edges.positions[kLeft] = start_pos - length;
	if (edges.positions[kLeft] < cut_pos) { // the cut comes first
		if (cut_pos >= start_pos) {
			return std::nullopt;
		}
		edges.positions[kLeft] = cut_pos;
		edges.interpolate_left = false;
		return edges;
	}
	edges.any_wrap = edges.positions[kLeft] < 0;
	if (edges.any_wrap) {
		edges.positions[kLeft] += effective_length;
	}
	return edges;
}

/// The nodes at a region's edges: the index of the first at or after each, and whether one is right at it. Indexes,
/// not pointers: an insert can move the nodes.
struct EdgeNodes {
	std::array<int32_t, 2> indexes{};
	std::array<bool, 2> present{};
};

EdgeNodes edge_nodes(const ParamNodeVector& nodes, const RegionEdges& edges) {
	EdgeNodes at;
	for (int i = 0; i < 2; i++) {
		at.indexes[i] = firstAtOrAfter(nodes, edges.positions[i]);
		at.present[i] =
		    at.indexes[i] < static_cast<int32_t>(nodes.size()) && nodes[at.indexes[i]].pos == edges.positions[i];
	}
	return at;
}

/// @brief Put a node at each of the region's edges, @p left_offset and @p right_offset, reusing redundant nodes
/// inside it, and delete the rest of what is inside.
/// @return The index of the left edge's node, or -1 when an insert found no room.
int32_t place_region(ParamNodeVector& nodes, const RegionEdges& edges, EdgeNodes at, int64_t left_offset,
                     int64_t right_offset) {
	if (!at.present[kRight]) {
		// A redundant node further left can be moved here; otherwise one is inserted
		if (at.indexes[kRight] != 0 && (edges.any_wrap || at.indexes[kRight] > at.indexes[kLeft] + 1)) {
			at.indexes[kRight]--;
		}
		else {
			if (!nodes.insertAt(at.indexes[kRight])) {
				return -1;
			}
			at.indexes[kLeft] += static_cast<int32_t>(edges.any_wrap);
		}
		nodes[at.indexes[kRight]].pos = edges.positions[kRight];
	}
	nodes[at.indexes[kRight]].set_offset(right_offset);
	nodes[at.indexes[kRight]].set_interpolated(edges.interpolate_right);

	if (!at.present[kLeft]) {
		// A node further right is moved here; with none, one is inserted
		if (at.indexes[kRight] == at.indexes[kLeft] || at.indexes[kLeft] >= static_cast<int32_t>(nodes.size())) {
			if (!nodes.insertAt(at.indexes[kLeft])) {
				return -1;
			}
			at.indexes[kRight] += static_cast<int32_t>(!edges.any_wrap);
		}
		nodes[at.indexes[kLeft]].pos = edges.positions[kLeft];
	}
	nodes[at.indexes[kLeft]].set_offset(left_offset);
	nodes[at.indexes[kLeft]].set_interpolated(edges.interpolate_left);

	// The nodes strictly inside the region: all of them, or with a wrap those before the loop point, then those after
	const int32_t delete_from = at.indexes[kLeft] + 1;
	const int32_t delete_to = edges.any_wrap ? static_cast<int32_t>(nodes.size()) : at.indexes[kRight];
	if (delete_to > delete_from) {
		nodes.erase(nodes.begin() + delete_from, nodes.begin() + delete_to);
	}
	if (edges.any_wrap && at.indexes[kRight] != 0) {
		nodes.erase(nodes.begin(), nodes.begin() + at.indexes[kRight]);
		at.indexes[kLeft] -= at.indexes[kRight];
	}
	return at.indexes[kLeft];
}

} // namespace

int32_t homogenizeRegion(LaneFrame frame, DocAutoParam& p, int32_t startPos, int32_t length, int32_t startValue,
                         bool interpolateLeftNode, bool interpolateRightNode, int32_t effectiveLength, bool reversed,
                         bool recordingLinearly, int32_t posAtWhichClipWillCut) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	ParamNodeVector& nodes = p.write_nodes();
	// Proceeding with any of these would produce out-of-order nodes, so bail with the error return. The engine
	// wrapper (AutoParam::homogenizeRegion) freezes on them in alpha/beta builds.
	if (length <= 0 || startPos < 0 || (!nodes.empty() && nodes[0].pos < 0)) {
		return -1;
	}
	const std::optional<RegionEdges> edges =
	    region_edges(startPos, length, interpolateLeftNode, interpolateRightNode, effectiveLength, reversed,
	                 recordingLinearly, posAtWhichClipWillCut);
	if (!edges) {
		return -1;
	}
	const EdgeNodes at = edge_nodes(nodes, *edges);
	// Values as offsets from the lane's reference: the start value given, and the late edge's (the edge playback
	// reaches last) read from this lane. Reversed, a step node at the late edge holds the value of the node before it,
	// so the lane is read there.
	const int late = static_cast<int>(!reversed);
	const int64_t start_offset = add_saturating(startValue, -node_reference(frame.baseline, p));
	const bool late_node_holds = at.present[late] && (!reversed || nodes[at.indexes[late]].interpolated());
	const int64_t late_offset =
	    late_node_holds ? nodes[at.indexes[late]].offset()
	                    : offsetAt(frame, p, static_cast<uint32_t>(edges->positions[late]), effectiveLength, reversed);
	return reversed ? place_region(nodes, *edges, at, late_offset, start_offset)
	                : place_region(nodes, *edges, at, start_offset, late_offset);
}

void deleteTime(DocAutoParam& p, int32_t startPos, int32_t lengthToDelete, int32_t loopLength) {
	// #5425's arranger cut. The curve plays (offsetAtPos): before its first node, the first node's value if that is a
	// ramp, else the last node's; between two nodes, the left one's, or a ramp into the right one if that is a ramp (a
	// ramp between equal values holds still); after its last node, the last node's. The cut keeps each tick before it
	// playing what it did and each tick after it what played the cut's length later. The nodes that needs follow from
	// the curve's shape at the cut's two edges:
	// - one tick before the cut, the end of a ramp running into it, at the value it reached there;
	// - at 0, the first node's value as a step, where every node from the first is cut and that node was a ramp from a
	//   value other than the last node's;
	// - at the cut point, a step holding the value at the cut's far edge, unless a node is there, which becomes a step.
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& nodes = p.write_nodes();
	const int32_t endPos = startPos + lengthToDelete;
	const auto numNodes = static_cast<int32_t>(nodes.size());
	int32_t start = firstAtOrAfter(nodes, startPos);
	const int32_t end = firstAtOrAfter(nodes, endPos);
	if (start >= numNodes) {
		return; // nothing at or after the cut: the curve holds the same value either side of it
	}
	const bool cuts = end > start;
	const bool next_ramps =
	    start > 0 && nodes[start].interpolated() && nodes[start].offset() != nodes[start - 1].offset();
	if (cuts || next_ramps) {
		// The offsets the nodes need, read before anything changes
		const bool node_at_end = end < numNodes && nodes[end].pos == endPos;
		bool ramp_in = next_ramps && nodes[start - 1].pos < startPos - 1;
		bool intro =
		    start == 0 && startPos > 0 && nodes[0].interpolated() && nodes[0].offset() != nodes[numNodes - 1].offset();
		bool hold = !node_at_end;
		const int64_t ramp_offset =
		    ramp_in ? offsetAtPos(spanOf(nodes), static_cast<uint32_t>(startPos - 1), loopLength, false) : 0;
		const int64_t intro_offset = nodes[0].offset();
		const int64_t hold_offset =
		    hold ? offsetAtPos(spanOf(nodes), static_cast<uint32_t>(endPos), loopLength, false) : 0;

		// The nodes cut become those needed, and any more are reserved before anything changes. Without memory for
		// them a passage at the cut gives way: the one after it, which then runs on from the node before it. Where no
		// node follows the cut, the step there is the curve's last node, whose value the curve plays before its first:
		// that stays, as the end of the ramp into the cut, which then ends at the cut point instead.
		const int32_t have = end - start;
		bool hold_ramps = false;
		const auto needed = [&] { return static_cast<int32_t>(ramp_in || intro) + static_cast<int32_t>(hold); };
		while (needed() > have && !nodes.insertAt(start, needed() - have)) {
			if (hold && ramp_in && end >= numNodes) {
				ramp_in = false;
				hold_ramps = true;
			}
			else if (hold) {
				hold = false;
			}
			else {
				ramp_in = false;
				intro = false;
			}
		}
		if (have > needed()) {
			nodes.erase(nodes.begin() + start + needed(), nodes.begin() + start + have);
		}

		int32_t i = start;
		if (intro) {
			RelativeParamNode& node = nodes[i++];
			node.pos = 0;
			node.set_offset(intro_offset);
			node.set_interpolated(false);
		}
		else if (ramp_in) {
			RelativeParamNode& node = nodes[i++];
			node.pos = startPos - 1;
			node.set_offset(ramp_offset);
			node.set_interpolated(true);
		}
		if (hold) {
			RelativeParamNode& node = nodes[i++];
			node.pos = startPos;
			node.set_offset(hold_offset);
			node.set_interpolated(hold_ramps);
		}
		else if (node_at_end) {
			nodes[i].set_interpolated(false);
		}
		start = i;
	}
	for (int32_t i = start; i < static_cast<int32_t>(nodes.size()); i++) {
		nodes[i].pos -= lengthToDelete;
	}
}

void moveRegionHorizontally(DocAutoParam& p, int32_t pos, int32_t length, int32_t offset, int32_t lengthBeforeLoop) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& nodes = p.write_nodes();

	if (nodes.empty()) {
		return;
	}

	if (length == lengthBeforeLoop) {
		shiftHorizontally(p, offset, lengthBeforeLoop);
		return;
	}

	int32_t endPos = pos + length;
	if (endPos > lengthBeforeLoop) { // Wrap
		endPos -= lengthBeforeLoop;
		int32_t resultingIndexes[2];
		resultingIndexes[0] = firstAtOrAfter(nodes, endPos);
		resultingIndexes[1] = firstAtOrAfter(nodes, pos);

		if (resultingIndexes[0] == resultingIndexes[1]) {
			shiftHorizontally(p, offset, lengthBeforeLoop);
			return;
		}

		if (offset == 1) { // Moving right
			// If anything after wrap, and the rightmost such node collides with endPos, delete it.
			if (resultingIndexes[0]) {
				int32_t rightMostIndex = resultingIndexes[0] - 1;
				if (nodes[rightMostIndex].pos >= endPos - 1) {
					nodes.erase(nodes.begin() + rightMostIndex);
					resultingIndexes[0]--;
					resultingIndexes[1]--;
				}
			}

			// And if the last before-wrap node needs to move right and wrap around...
			if (resultingIndexes[1] < static_cast<int32_t>(nodes.size())) {
				int32_t indexBeforeWrap = static_cast<int32_t>(nodes.size()) - 1;
				if (nodes[indexBeforeWrap].pos >= lengthBeforeLoop - 1) {
					RelativeParamNode tempNode = nodes[indexBeforeWrap];
					nodes.erase(nodes.begin() + indexBeforeWrap);
					(void)nodes.insertAt(0);
					nodes[0] = tempNode;
					nodes[0].pos = -1; // it'll get incremented below
					resultingIndexes[0]++;
					resultingIndexes[1]++;
				}
			}

			for (int32_t i = 0; i < resultingIndexes[0]; i++) { // after wrap
				nodes[i].pos++;
			}
			for (int32_t i = resultingIndexes[1]; i < static_cast<int32_t>(nodes.size()); i++) { // before wrap
				nodes[i].pos++;
			}
		}
		else { // Moving left
			// If anything after the wrap sits at pos 0, wrap it around to the end.
			if (resultingIndexes[0]) {
				if (nodes[0].pos == 0) {
					RelativeParamNode tempNode = nodes[0];
					int32_t rightMostIndex = static_cast<int32_t>(nodes.size()) - 1;
					nodes.erase(nodes.begin());
					(void)nodes.insertAt(rightMostIndex);
					nodes[rightMostIndex] = tempNode;
					nodes[rightMostIndex].pos = lengthBeforeLoop; // it'll get decremented below
					resultingIndexes[0]--;
					resultingIndexes[1]--;
				}
			}

			// And if our left edge is going to eat into the node just before it, delete that node.
			if (resultingIndexes[1] && resultingIndexes[1] < static_cast<int32_t>(nodes.size())) {
				int32_t prevNodeIndex = resultingIndexes[1] - 1;
				if (nodes[prevNodeIndex].pos >= pos - 1) {
					nodes.erase(nodes.begin() + prevNodeIndex);
					resultingIndexes[1]--;
				}
			}

			// The decrement loops live inside the move-left branch, so they don't cancel the move-right increments
			// above.
			for (int32_t i = 0; i < resultingIndexes[0]; i++) { // after wrap
				nodes[i].pos--;
			}
			for (int32_t i = resultingIndexes[1]; i < static_cast<int32_t>(nodes.size()); i++) { // before wrap
				nodes[i].pos--;
			}
		}
	}
	else { // No wrap
		int32_t resultingIndexes[2];
		resultingIndexes[0] = firstAtOrAfter(nodes, pos);
		resultingIndexes[1] = firstAtOrAfter(nodes, endPos);

		if (!resultingIndexes[0] && resultingIndexes[1] == static_cast<int32_t>(nodes.size())) {
			shiftHorizontally(p, offset, lengthBeforeLoop);
			return;
		}

		if (resultingIndexes[1] != resultingIndexes[0]) {
			if (offset == 1) { // Moving right — nothing can wrap (it slams into the region's right wall)
				int32_t rightMostIndex = resultingIndexes[1] - 1;
				if (nodes[rightMostIndex].pos >= endPos - 1) {
					nodes.erase(nodes.begin() + rightMostIndex);
					resultingIndexes[1]--;
				}
				for (int32_t i = resultingIndexes[0]; i < resultingIndexes[1]; i++) {
					nodes[i].pos++;
				}
			}
			else { // Moving left
				// If there's a node just to the left we'll eat into, delete it.
				if (resultingIndexes[0] > 0) {
					int32_t prevNodeIndex = resultingIndexes[0] - 1;
					if (nodes[prevNodeIndex].pos >= pos - 1) {
						nodes.erase(nodes.begin() + prevNodeIndex);
						resultingIndexes[0]--;
						resultingIndexes[1]--;
					}
				}
				// Or if there's no space to the left, wrap the leftmost node around to the end.
				else {
					if (nodes[resultingIndexes[0]].pos == 0) {
						int32_t lastNodeIndex = static_cast<int32_t>(nodes.size()) - 1;
						if (nodes[lastNodeIndex].pos == lengthBeforeLoop - 1) {
							nodes[lastNodeIndex] = nodes[resultingIndexes[0]]; // reuse the node already there
						}
						else {
							RelativeParamNode tempNode = nodes[resultingIndexes[0]];
							nodes.erase(nodes.begin());
							(void)nodes.insertAt(lastNodeIndex);
							nodes[lastNodeIndex] = tempNode;
						}
						nodes[lastNodeIndex].pos = lengthBeforeLoop - 1;
						resultingIndexes[1]--; // one less node to move below
					}
					// (else: leftmost node has room to go left — nothing to do)
				}

				for (int32_t i = resultingIndexes[0]; i < resultingIndexes[1]; i++) {
					nodes[i].pos--;
				}
			}
		}
	}
}

void deleteNodesWithinRegion(LaneFrame frame, DocAutoParam& p, int32_t pos, int32_t length, int32_t effectiveLength) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& nodes = p.write_nodes();
	if (nodes.empty()) {
		return;
	}

	if (length >= effectiveLength) { // whole loop — clear all automation
		nodes.clear();
		set_base(p, frame.baseline, 0);
		return;
	}

	int32_t t0 = pos;
	int32_t t1 = pos + length;
	bool wrapping = (t1 >= effectiveLength);
	if (wrapping) {
		t0 = t1 - effectiveLength;
		t1 = pos;
	}

	int32_t i0 = firstAtOrAfter(nodes, t0);
	int32_t i1 = firstAtOrAfter(nodes, t1);

	if (wrapping) {
		// Tail (before-wrap) first, then front (after-wrap): erasing the front shifts later indices, so a
		// front-first order would invalidate i1. The ranges are disjoint.
		nodes.erase(nodes.begin() + i1, nodes.end());
		nodes.erase(nodes.begin(), nodes.begin() + i0);
	}
	else {
		nodes.erase(nodes.begin() + i0, nodes.begin() + i1);
	}

	if (nodes.empty()) {
		set_base(p, frame.baseline, 0); // MPE safety: zero the value when no automation remains
	}
}

void transposeCCValuesToChannelPressure(LaneFrame frame, DocAutoParam& p) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto transpose = [](int64_t value) -> int64_t { return (clamp_to(kFullRange, value) >> 1) + (1 << 30); };
	const int64_t oldReference = node_reference(frame.baseline, p);
	set_clip_value(p, frame.baseline, transpose(clip_value(frame.baseline, p)));
	const int64_t newReference = node_reference(frame.baseline, p);
	for (RelativeParamNode& node : p.write_nodes()) {
		node.set_offset(add_saturating(transpose(add_saturating(oldReference, node.offset())), -newReference));
	}
}

void flattenReverse(DocAutoParam& p, int32_t reverseDirectionWithLength) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& nodes = p.write_nodes();
	int32_t numNodes = static_cast<int32_t>(nodes.size());
	if (!reverseDirectionWithLength || !numNodes) {
		return;
	}

	// Move the owned nodes out, then rebuild them reversed into a fresh buffer.
	ParamNodeVector oldNodes = std::move(nodes);
	nodes.clear();
	(void)nodes.insertAt(0, numNodes);

	const RelativeParamNode& rightmostNode = oldNodes[numNodes - 1];
	int64_t oldNodeToLeftValue = rightmostNode.offset();

	const RelativeParamNode& leftmostNode = oldNodes[0];
	bool anythingAtZero = leftmostNode.pos == 0;

	for (int32_t iOld = 0; iOld < numNodes; iOld++) {
		int32_t iNew = -iOld - static_cast<int32_t>(!anythingAtZero);
		if (iNew < 0) {
			iNew += numNodes;
		}

		const RelativeParamNode& oldNode = oldNodes[iOld];
		RelativeParamNode& newNode = nodes[iNew];

		int32_t iOldToRight = (iOld + 1 == numNodes) ? 0 : iOld + 1;
		const RelativeParamNode& oldNodeToRight = oldNodes[iOldToRight];

		int32_t newPos = -oldNode.pos;
		if (newPos < 0) {
			newPos += reverseDirectionWithLength;
		}

		newNode.pos = newPos;
		newNode.set_offset(oldNode.interpolated() ? oldNode.offset() : oldNodeToLeftValue);
		newNode.set_interpolated(oldNodeToRight.interpolated());

		oldNodeToLeftValue = oldNode.offset();
	}
	// oldNodes frees its deep copy on destruction.
}

void trimToLength(LaneFrame frame, DocAutoParam& p, int32_t newLength, int32_t loopLength, int32_t playing) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& nodes = p.write_nodes();

	// If no nodes, nothing to do.
	if (nodes.empty()) {
		return;
	}

	// If the final node is already within the new length, nothing to do.
	if (nodes[nodes.size() - 1].pos < newLength) {
		return;
	}

	// To ensure that the effective value at pos 0 remains the same even after later nodes are dropped (e.g.
	// under looping wraparound, where the now-deleted tail was contributing to that interpolation), we might
	// need to add a new, non-interpolating node there — but only if there isn't already one right at pos 0.
	bool needNewNodeAt0 = (nodes[0].pos != 0);
	int64_t oldValueAt0 = 0;
	if (needNewNodeAt0) {
		oldValueAt0 = offsetAtPos(spanOf(nodes), 0, loopLength, false);
	}

	int32_t newNumNodes = firstAtOrAfter(nodes, newLength);

	// If at least 2 nodes would remain, do the basic trim (drop everything at/after newLength) and patch
	// pos 0 back in if that value would otherwise have shifted.
	if (newNumNodes >= 2) {
		deleteNodesBeyond(nodes, newLength);

		if (needNewNodeAt0) {
			(void)nodes.insertAt(0);
			nodes[0].pos = 0;
			nodes[0].set_offset(oldValueAt0);
			nodes[0].set_interpolated(false);
		}
	}
	// Otherwise fewer than 2 nodes would remain — not meaningful automation, so drop it all. The value playing lives
	// with the nodes: it stays, as the clip value (#5425).
	else {
		nodes.clear();
		set_clip_value(p, frame.baseline, playing);
	}
}

void appendParam(LaneFrame frame, DocAutoParam& dest, const DocAutoParam& src, int32_t oldLength,
                 int32_t reverseThisRepeatWithLength, bool pingpongingGenerally) {
	appendParam(frame, dest, LaneView::of(src, frame.baseline, frame.range), oldLength, reverseThisRepeatWithLength,
	            pingpongingGenerally);
}

void appendParam(LaneFrame frame, DocAutoParam& dest, LaneView src, int32_t oldLength,
                 int32_t reverseThisRepeatWithLength, bool pingpongingGenerally) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& destNodes = dest.write_nodes();
	const auto& srcNodes = src.nodes;
	// What turns a source offset into a dest one: the two references' difference.
	const int64_t toDest = add_saturating(src.reference, -node_reference(frame.baseline, dest));
	auto destOffset = [toDest](int64_t srcOffset) { return add_saturating(srcOffset, toDest); };

	int32_t numToInsert = static_cast<int32_t>(srcNodes.size());
	if (!numToInsert) {
		return;
	}

	// When recording session to arranger, dest may occasionally end up with nodes beyond the Clip's length.
	// These need to be removed now.
	const RelativeParamNode& firstSrcNode = srcNodes[0];
	deleteNodesBeyond(destNodes, oldLength + firstSrcNode.pos);

	const RelativeParamNode& nodeAfterWrap = srcNodes[0];
	bool nothingAtZero = nodeAfterWrap.pos != 0;

	// We may have to create a new node at pos 0 (of the new repeat) to represent the fact that a pingpong would
	// suddenly occur in the middle of an interpolating bit between nodes. Hopefully the note at actual pos 0 got
	// created back when generateRepeats got called initially for this, at the start of recording etc.
	if (pingpongingGenerally && nothingAtZero && nodeAfterWrap.interpolated()) {

		// This block is a quick simple alternative to calling getValueAtPos(), which would also require timeline
		// context and check for a bunch of unnecessary stuff.
		const RelativeParamNode& nodeBeforeWrap = srcNodes[numToInsert - 1];
		int32_t ticksSinceLeftNode = oldLength - nodeBeforeWrap.pos;
		int32_t ticksBetweenNodes = ticksSinceLeftNode + nodeAfterWrap.pos;
		int64_t valueAtZero = destOffset(
		    interpolate_offset(nodeBeforeWrap.offset(), nodeAfterWrap.offset(), ticksSinceLeftNode, ticksBetweenNodes));

		int32_t newZeroNodeI = static_cast<int32_t>(destNodes.size());
		(void)destNodes.insertAt(newZeroNodeI);

		RelativeParamNode& zeroNode = destNodes[newZeroNodeI];
		zeroNode.pos = oldLength;
		zeroNode.set_offset(valueAtZero);
		zeroNode.set_interpolated(true);

		// nothingAtZero is left as-is: unlike generateRepeats, the node just added lives in dest's array, not
		// src's — it doesn't change how we read src below.
	}

	int32_t oldNumNodes = static_cast<int32_t>(destNodes.size());
	(void)destNodes.insertAt(oldNumNodes, numToInsert);

	if (reverseThisRepeatWithLength) {

		for (int32_t iNewWithinRepeat = 0; iNewWithinRepeat < numToInsert; iNewWithinRepeat++) {
			int32_t iOld = -iNewWithinRepeat - static_cast<int32_t>(nothingAtZero);
			if (iOld < 0) {
				iOld += numToInsert;
			}

			const RelativeParamNode& oldNode = srcNodes[iOld];
			int32_t newPos = oldNode.pos;

			newPos = -newPos;
			if (newPos < 0) {
				newPos += reverseThisRepeatWithLength;
			}

			newPos += oldLength;

			int64_t newValue = oldNode.offset();

			if (!oldNode.interpolated()) {
				int32_t iOldToLeft = iOld - 1;
				if (iOldToLeft < 0) {
					iOldToLeft += numToInsert;
				}
				const RelativeParamNode& oldNodeToLeft = srcNodes[iOldToLeft];
				newValue = oldNodeToLeft.offset();
			}

			int32_t iOldToRight = iOld + 1;
			if (iOldToRight >= numToInsert) {
				iOldToRight = 0;
			}
			const RelativeParamNode& oldNodeToRight = srcNodes[iOldToRight];
			const bool newInterpolated = oldNodeToRight.interpolated();

			int32_t iNew = iNewWithinRepeat + oldNumNodes;
			RelativeParamNode& newNode = destNodes[iNew];

			newNode.pos = newPos;
			newNode.set_offset(destOffset(newValue));
			newNode.set_interpolated(newInterpolated);
		}
	}

	else {

		for (int32_t i = 0; i < numToInsert; i++) {
			const RelativeParamNode& oldNode = srcNodes[i];
			RelativeParamNode& newNode = destNodes[oldNumNodes + i];
			newNode.pos = oldNode.pos + oldLength;
			newNode.set_interpolated(oldNode.interpolated());
			newNode.set_offset(destOffset(oldNode.offset()));
		}
	}
}

void nudgeNonInterpolatingNodesAtPos(DocAutoParam& p, int32_t pos, int32_t offset, int32_t lengthBeforeLoop) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& nodes = p.write_nodes();

	int32_t nodeI = firstAtOrAfter(nodes, pos);
	if (nodeI >= static_cast<int32_t>(nodes.size()) || nodes[nodeI].pos != pos) {
		return; // no node exactly at pos
	}
	if (nodes[nodeI].interpolated()) {
		return;
	}

	int32_t newNodePos = pos + offset;

	// Shared handling for both wrap directions: the node at `eraseIndex`
	// has wrapped past a loop edge to `destPos` and may collide with whatever already sits at `neighborIndex`.
	auto wrapNode = [&nodes](int32_t eraseIndex, int32_t neighborIndex, int32_t destPos) {
		int64_t ourValue = nodes[eraseIndex].offset(); // grab this before deleting stuff

		nodes.erase(nodes.begin() + eraseIndex);

		// If the node we're nudging toward would get collided with, just take it over. That can leave a single node,
		// which holds the nudged value everywhere: emptying the curve would expose the clip value under it (#5425).
		if (nodes[neighborIndex].pos == destPos) {
			nodes[neighborIndex].set_offset(ourValue);
			nodes[neighborIndex].set_interpolated(false);
		}
		// Otherwise, create a new node at the destination, at its sorted position: wrapping left lands it at the
		// end, but wrapping right lands it at the start.
		else {
			int32_t insertI = firstAtOrAfter(nodes, destPos);
			(void)nodes.insertAt(insertI); // can't fail: we just erased one
			nodes[insertI].pos = destPos;
			nodes[insertI].set_offset(ourValue);
			nodes[insertI].set_interpolated(false);
		}
	};

	// A single node has nothing to collide with or order against, so it just moves (wrapping if needed); the wrap
	// handling below assumes at least one other node.
	if (nodes.size() == 1) {
		if (newNodePos < 0) {
			newNodePos += lengthBeforeLoop;
		}
		else if (newNodePos >= lengthBeforeLoop) {
			newNodePos -= lengthBeforeLoop;
		}
		nodes[nodeI].pos = newNodePos;
	}
	else if (newNodePos < 0) { // Wrapped left
		newNodePos += lengthBeforeLoop;
		// Subtract 2 instead of the normal 1: we're about to delete one element before using this index.
		wrapNode(nodeI, static_cast<int32_t>(nodes.size()) - 2, newNodePos);
	}
	else if (newNodePos >= lengthBeforeLoop) { // Wrapped right
		newNodePos -= lengthBeforeLoop;
		wrapNode(nodeI, 0, newNodePos);
	}
	else { // No wrap
		nodes[nodeI].pos = newNodePos;

		int32_t nextNodeI = nodeI + offset;
		if (nextNodeI >= 0 && nextNodeI < static_cast<int32_t>(nodes.size())) {
			if (nodes[nextNodeI].pos == newNodePos) {
				nodes.erase(nodes.begin() + nextNodeI);
			}
		}
	}
}

std::optional<RegionWriteResult> setValueForRegion(LaneFrame frame, DocAutoParam& p, uint32_t pos, uint32_t length,
                                                   int32_t value, int32_t effectiveLength, bool interpolateLeftNode,
                                                   bool interpolateRightNode, bool recordingLinearly, bool clockActive,
                                                   int32_t livePos, bool currentlyPlayingReversed) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& nodes = p.write_nodes();

	// The user can't edit beyond the length of the loop/Clip/TimelineCounter they're editing within.
	if (pos >= static_cast<uint32_t>(effectiveLength)) {
		return std::nullopt;
	}

	// Special case: the region covers the whole loop/Clip/TimelineCounter — collapse to a flat value.
	// The automation is deleted, then the value set; the caller notifies once it is in place (#5425).
	if (length == static_cast<uint32_t>(effectiveLength)) {
		const bool automated = !nodes.empty();
		nodes.clear();
		set_base(p, frame.baseline, value);
		return RegionWriteResult{.automationChanged = automated,
		                         .currentValueEffect = RegionCurrentValueEffect::Set,
		                         .played = clamp_to(frame.range, value)};
	}

	// Normal case: homogenize the region to a single flat/ramped segment.
	int32_t firstI = homogenizeRegion(frame, p, static_cast<int32_t>(pos), static_cast<int32_t>(length), value,
	                                  interpolateLeftNode, interpolateRightNode, effectiveLength,
	                                  /*reversed=*/false, recordingLinearly);
	if (firstI == -1) { // invalid region (see homogenizeRegion)
		return std::nullopt;
	}

	// The lane is automated now: the value written plays as the curve's there, the clip value under the curve kept
	// (#5425's setCurrentValueBasicForSetup on an automated lane), so deleting the automation reveals it.
	// If the transport isn't running right now, the value plays immediately.
	if (!clockActive) {
		return RegionWriteResult{.automationChanged = true,
		                         .currentValueEffect = RegionCurrentValueEffect::Set,
		                         .played = clamp_to(frame.range, value)};
	}

	// Otherwise, it only plays immediately if the playhead is inside the edited region right now — and on that branch
	// the engine also resets the interpolation cursor; otherwise what plays is left alone and the UI notified (both
	// engine wiring, reported here so the seam can reproduce them).
	int32_t mostRecentI = firstAtOrAfter(nodes, livePos + static_cast<int32_t>(!currentlyPlayingReversed)) - 1;
	if (mostRecentI == -1) {
		mostRecentI = static_cast<int32_t>(nodes.size()) - 1;
	}
	if (mostRecentI == firstI) {
		return RegionWriteResult{.automationChanged = true,
		                         .currentValueEffect = RegionCurrentValueEffect::SetAndResetInterp,
		                         .played = clamp_to(frame.range, value)};
	}
	return RegionWriteResult{true, RegionCurrentValueEffect::NotifyOnly};
}

std::optional<RegionWriteResult> hold_value_for_region(LaneFrame frame, DocAutoParam& lane, uint32_t pos,
                                                       uint32_t length, int32_t effective_length, bool ramp_in,
                                                       bool ramp_out, bool recording_linearly, bool clock_active,
                                                       int32_t live_pos, bool reversed) {
	const int64_t held = wide_value_at_pos(LaneView::of(lane, frame.baseline, frame.range), pos, effective_length);
	const std::optional<RegionWriteResult> result =
	    setValueForRegion(frame, lane, pos, length, clamp_to(frame.range, held), effective_length, ramp_in, ramp_out,
	                      recording_linearly, clock_active, live_pos, reversed);
	if (!result || lane.nodes().empty()) {
		return result; // nothing touched, or a whole-loop hold, which leaves the value as the clip value
	}
	// The write kept the clip value: the node at @p pos takes the whole of the value held, past the range
	EditGuard guard{ModelEdit::NODE_KERNEL};
	ParamNodeVector& nodes = lane.write_nodes();
	const auto at = std::ranges::lower_bound(nodes, static_cast<int32_t>(pos), {}, &RelativeParamNode::pos);
	if (at != nodes.end() && at->pos == static_cast<int32_t>(pos)) {
		at->set_offset(add_saturating(held, -node_reference(frame.baseline, lane)));
	}
	return result;
}

void copyRegion(LaneFrame frame, const DocAutoParam& p, int32_t startPos, int32_t endPos, int32_t loopLength,
                bool isPatchCable, CopiedAutomation& out) {
	const auto& nodes = p.nodes();

	int32_t startI = firstAtOrAfter(nodes, startPos);
	int32_t endI = firstAtOrAfter(nodes, endPos);

	out.width = endPos - startPos;
	out.nodes.clear();

	int32_t numNodes = endI - startI;

	bool insertingExtraNodeAtStart = false;
	if (numNodes > 0 && nodes[startI].pos != startPos) {
		insertingExtraNodeAtStart = true;
		numNodes++;
	}

	if (numNodes <= 0) {
		return;
	}

	out.nodes.reserve(numNodes);

	if (insertingExtraNodeAtStart) {
		ParamNode newNode;
		newNode.pos = 0;
		newNode.value = wide_value_at_pos(LaneView::of(p, frame.baseline, frame.range), static_cast<uint32_t>(startPos),
		                                  loopLength);
		newNode.interpolated = false;

		if (isPatchCable) {
			newNode.value = cable_to_param_value(newNode.value);
		}

		out.nodes.push_back(newNode);
	}

	// Fill in all the Nodes' details.
	for (int32_t readingNodeI = startI; static_cast<int32_t>(out.nodes.size()) < numNodes; readingNodeI++) {
		const RelativeParamNode& node = nodes[readingNodeI];
		ParamNode newNode{.pos = node.pos - startPos,
		                  .value = node_value(frame.baseline, p, node),
		                  .interpolated = node.interpolated()};

		if (isPatchCable) {
			newNode.value = cable_to_param_value(newNode.value);
		}

		out.nodes.push_back(newNode);
	}
}

namespace {

/// @brief Give @p lane a node at @p pos holding @p value, so what plays beside a paste stays as it was: an existing
/// node there is reused, and a new one is interpolated as @p interpolated says, or with none given as the node it
/// comes before (interpolated when it comes before none).
void hold_value_at(LaneFrame frame, DocAutoParam& lane, int32_t pos, std::optional<bool> interpolated, int32_t value) {
	ParamNodeVector& nodes = lane.write_nodes();
	const int32_t i = firstAtOrAfter(nodes, pos);
	RelativeParamNode* node = nodes.tryGet(i);
	if (node == nullptr || node->pos != pos) {
		const bool new_interpolated = interpolated.value_or(node == nullptr || node->interpolated());
		if (!nodes.insertAt(i)) {
			return; // no room: the paste goes ahead without the held value
		}
		node = &nodes[i];
		node->pos = pos;
		node->set_interpolated(new_interpolated);
	}
	set_node_value(frame.baseline, lane, *node, value);
}

/// @brief Put @p copied's nodes into @p lane from @p start_pos, their positions scaled by @p scale, each that lands
/// before @p end_pos and after the one before it.
void paste_nodes(LaneFrame frame, DocAutoParam& lane, int32_t start_pos, int32_t end_pos, float scale,
                 bool is_patch_cable, const CopiedAutomation& copied) {
	int32_t min_pos = 0;
	for (const ParamNode& source : copied.nodes) {
		const int32_t pos = start_pos + static_cast<int32_t>(roundf(static_cast<float>(source.pos) * scale));
		if (pos < min_pos || pos >= end_pos) {
			continue; // rounding would overlap the node before, or it falls past the end
		}
		ParamNodeVector& nodes = lane.write_nodes();
		RelativeParamNode* node = nodes.tryGet(nodes.insertSorted(pos).value_or(-1));
		if (node == nullptr) {
			return;
		}
		set_node_value(frame.baseline, lane, *node, is_patch_cable ? source.value >> 1 : source.value);
		node->set_interpolated(source.interpolated);
		min_pos = pos + 1;
	}
}

} // namespace

void pasteRegion(LaneFrame frame, DocAutoParam& p, int32_t startPos, int32_t endPos, float scaleFactor,
                 int32_t loopLength, bool isPatchCable, const CopiedAutomation& copied) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	// Nothing to paste, or a region at or past the loop's end: none of it lands within the loop (#5425's
	// AutoParam::paste)
	if (copied.nodes.empty() || loopLength <= 0 || startPos >= loopLength) {
		return;
	}
	ParamNodeVector& nodes = p.write_nodes();
	const int32_t wrapped_end = endPos % loopLength;
	const bool whole_loop = startPos == 0 && endPos >= loopLength;

	// The values at the region's start and end, before it changes
	const int32_t start_value = getValueAtPos(frame, p, static_cast<uint32_t>(startPos), loopLength);
	const int32_t end_value = getValueAtPos(frame, p, static_cast<uint32_t>(wrapped_end), loopLength);

	// Clear out the nodes already in the region
	const int32_t delete_from = firstAtOrAfter(nodes, startPos);
	const int32_t delete_to = firstAtOrAfter(nodes, endPos);
	if (delete_to > delete_from) {
		nodes.erase(nodes.begin() + delete_from, nodes.begin() + delete_to);
	}

	// What plays before and after the region stays as it was. The copy always has a node at 0: one tick before the
	// region holds the start value when they differ, and the end of it (one past, when the copy's last node lands
	// right there) holds the end value.
	if (!whole_loop) {
		if (start_value != copied.nodes[0].value) {
			const int32_t before = startPos > 0 ? startPos - 1 : loopLength + startPos - 1;
			hold_value_at(frame, p, before, std::nullopt, start_value);
		}
		const ParamNode& last = copied.nodes.back();
		if (end_value != last.value) {
			// wrapped_end + 1 stays inside the loop: a loop of 0 or 1 ticks breaks far more than this
			const int32_t after = last.pos == endPos - startPos ? wrapped_end + 1 : wrapped_end;
			hold_value_at(frame, p, after, last.interpolated, end_value);
		}
	}

	paste_nodes(frame, p, startPos, std::min(endPos, loopLength), scaleFactor, isPatchCable, copied);
	nodes.testSequentiality("E440");
}

void stealNodes(LaneFrame frame, DocAutoParam& p, int32_t pos, int32_t regionLength, int32_t loopLength,
                StolenNodes* outStolen) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	auto& nodes = p.write_nodes();

	int32_t stopAt = pos + regionLength;
	int32_t durationAfterWrap = stopAt - loopLength;

	int32_t resultingIndex0 = firstAtOrAfter(nodes, pos);
	int32_t resultingIndex1 = firstAtOrAfter(nodes, stopAt); // == searchDual's second search from index0

	int32_t numNodesToStealBeforeWrap = resultingIndex1 - resultingIndex0;

	int32_t numNodesToStealAfterWrap = 0;
	if (durationAfterWrap > 0) {
		numNodesToStealAfterWrap = firstAtOrAfter(nodes, durationAfterWrap);
	}

	if (outStolen) {
		int32_t numNodesToStealTotal = numNodesToStealBeforeWrap + numNodesToStealAfterWrap;
		if (numNodesToStealTotal > 0) {
			outStolen->resize(numNodesToStealTotal);

			int32_t sourceI = resultingIndex0;
			int32_t stopAtI = resultingIndex1;
			int32_t destI = 0;
			// Whether the second pass (the nodes after the wrap, at the front) has been done. It can't be inferred
			// from stopAtI, an index, against numNodesToStealAfterWrap, a count: the two are equal whenever the
			// first pass ends at that index.
			bool doneAfterWrap = false;
			for (;;) {
				while (sourceI < stopAtI) {
					ParamNode& dest = (*outStolen)[destI];
					const RelativeParamNode& source = nodes[sourceI];
					dest = {.pos = source.pos - pos,
					        .value = node_value(frame.baseline, p, source),
					        .interpolated = source.interpolated()};
					if (dest.pos < 0) {
						dest.pos += loopLength;
					}
					sourceI++;
					destI++;
				}
				if (doneAfterWrap) {
					break;
				}
				doneAfterWrap = true;
				sourceI = 0;
				stopAtI = numNodesToStealAfterWrap;
			}
		}
	}

	// Now actually delete the source nodes. Before-wrap first: that erase only ever touches indices at/after
	// resultingIndex0, so it can't disturb the after-wrap front's indices (0..numNodesToStealAfterWrap).
	if (numNodesToStealBeforeWrap > 0) {
		nodes.erase(nodes.begin() + resultingIndex0, nodes.begin() + resultingIndex0 + numNodesToStealBeforeWrap);
	}
	if (numNodesToStealAfterWrap > 0) {
		nodes.erase(nodes.begin(), nodes.begin() + numNodesToStealAfterWrap);
	}
}

void insertStolenNodes(LaneFrame frame, DocAutoParam& p, int32_t pos, int32_t regionLength, int32_t loopLength,
                       const StolenNodes& stolenNodes) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	// First, clear the destination area (an un-recorded steal).
	stealNodes(frame, p, pos, regionLength, loopLength);

	auto& nodes = p.write_nodes();
	// This is really inefficient.
	for (const ParamNode& stolenNode : stolenNodes) {
		if (stolenNode.pos >= regionLength) {
			break; // Our destination region is shorter than that of the stolen nodes.
		}
		int32_t destPos = stolenNode.pos + pos;
		if (destPos >= loopLength) {
			destPos -= loopLength;
		}

		int32_t destI = nodes.insertSorted(destPos).value_or(-1);
		if (destI == -1) {
			break;
		}
		nodes[destI].pos = destPos;
		nodes[destI].set_interpolated(stolenNode.interpolated);
		set_node_value(frame.baseline, p, nodes[destI], stolenNode.value);
	}
}

namespace {

/// A ramp between two interpolated nodes, in the small (quantized) values a CC steps through.
struct SmallRamp {
	int32_t from_pos;
	int32_t distance;   ///< ticks from the node before to the node
	int32_t from_small; ///< the node before's small value
	int32_t change;     ///< the node's small value less the node before's
};

/// @brief A small value as a lane value: shifted back up, a CC's top step (64) clamped to fit.
int32_t big_value(int32_t small, int32_t quantization_shift) {
	return small == (1 << (31 - quantization_shift)) ? std::numeric_limits<int32_t>::max()
	                                                 : small << quantization_shift;
}

/// @brief Put a node at each step of @p ramp: one per tick when it is steep, else one per small value.
/// @return How many of them went in at or before index @p i (so the caller's index moves past them), or nullopt when
/// out of memory.
std::optional<int32_t> insert_steps(LaneFrame frame, DocAutoParam& lane, int32_t i, const SmallRamp& ramp,
                                    int32_t clip_length, int32_t quantization_shift) {
	const int32_t magnitude = std::abs(ramp.change);
	const int32_t direction = ramp.change < 0 ? -1 : 1;
	const bool steep = ramp.distance < magnitude;
	const int32_t steps = steep ? ramp.distance : magnitude;
	int32_t moved = 0;
	for (int32_t j = 1; j < steps; j++) {
		int32_t pos = steep
		                  ? ramp.from_pos + j
		                  : ramp.from_pos + static_cast<int32_t>(static_cast<uint64_t>(ramp.distance) * j / magnitude);
		const int32_t small =
		    steep ? ramp.from_small + ramp.change * j / ramp.distance : ramp.from_small + j * direction;
		if (pos >= clip_length) {
			pos -= clip_length;
		}
		const auto inserted = lane.write_nodes().insertSorted(pos);
		if (!inserted) {
			return std::nullopt;
		}
		if (*inserted <= i + moved) {
			moved++;
		}
		RelativeParamNode& node = lane.write_nodes()[*inserted];
		node.set_interpolated(true);
		set_node_value(frame.baseline, lane, node, big_value(small, quantization_shift));
	}
	return moved;
}

} // namespace

bool makeInterpolationGoodAgain(LaneFrame frame, DocAutoParam& p, int32_t clipLength, int32_t quantizationRShift) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	const auto& nodes = p.nodes();
	if (nodes.size() <= 1) {
		return true;
	}
	auto stop_at = static_cast<int32_t>(nodes.size());
	for (int32_t i = 0; i < stop_at; i++) {
		if (!nodes[i].interpolated()) {
			continue;
		}
		const int32_t prev = i == 0 ? static_cast<int32_t>(nodes.size()) - 1 : i - 1;
		// The ramp in "small" values: for a CC between -64 and 64 (they're bidirectional)
		const int32_t this_value = clamp_to(frame.range, node_value(frame.baseline, p, nodes[i]));
		const int32_t prev_value = clamp_to(frame.range, node_value(frame.baseline, p, nodes[prev]));
		const int32_t this_small = rshiftRoundSigned(this_value >> 1, quantizationRShift - 1);
		const int32_t prev_small = rshiftRoundSigned(prev_value >> 1, quantizationRShift - 1);
		int32_t distance = nodes[i].pos - nodes[prev].pos;
		if (distance < 0) {
			distance += clipLength;
		}
		if (std::abs(this_small - prev_small) < 2 || distance < 2) {
			continue;
		}
		const SmallRamp ramp{.from_pos = nodes[prev].pos,
		                     .distance = distance,
		                     .from_small = prev_small,
		                     .change = this_small - prev_small};
		const std::optional<int32_t> moved = insert_steps(frame, p, i, ramp, clipLength, quantizationRShift);
		if (!moved) {
			return false; // out of RAM
		}
		i += *moved;
		stop_at += *moved;
	}
	nodes.testSequentiality("E414");
	return true;
}

int32_t recordLiveValue(LaneFrame frame, DocAutoParam& p, int32_t livePos, int32_t value, int32_t ticksToClear,
                        bool doMPEMode, bool interpolateLeft, int32_t effectiveLength, bool reversed,
                        bool recordingLinearly, int32_t posAtWhichPlaybackWillCut) {
	EditGuard guard{ModelEdit::NODE_KERNEL};
	int32_t leftI;

	// Special case: recording MPE linearly, or a zero-length region — insert one node.
	if (doMPEMode || ticksToClear == 0) {
		leftI = setNodeAtPos(frame, p, livePos, value, interpolateLeft);
	}
	// Normal case: homogenize (collapse) the region ahead of livePos to `value`.
	else {
		leftI = homogenizeRegion(frame, p, livePos, ticksToClear, value, interpolateLeft, /*interpolateRightNode=*/true,
		                         effectiveLength, reversed, recordingLinearly, posAtWhichPlaybackWillCut);
		if (leftI == -1) {
			return -1;
		}

		if (reversed) {
			auto& nodes = p.write_nodes();
			const auto size = static_cast<int32_t>(nodes.size());
			int32_t iFurtherRight = leftI + 2;
			if (iFurtherRight >= size) {
				iFurtherRight -= size;
			}
			if (iFurtherRight >= size) {
				iFurtherRight -= size;
			}
			nodes[iFurtherRight].set_interpolated(true); // Imperfect, but sorta have to.
		}
	}

	// #5425's setLiveValue: the clip value takes the value only while the lane holds no automation; once the write has
	// made nodes the value plays as the curve's (the caller posts it to the player) and the clip value stays under it
	if (p.nodes().empty()) {
		set_base(p, frame.baseline, value);
	}
	return leftI;
}

} // namespace deluge::project
