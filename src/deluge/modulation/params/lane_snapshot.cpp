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

#include "modulation/params/lane_snapshot.h"

#include "definitions.h"
#include "memory/heaps.h"
#include "modulation/params/cable_structure.h"
#include "modulation/patch/compiled_routing.h"
#include "project/lane_view.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/param_node.h"

import std.compat;
import deluge.instruments.classic.patch;

namespace deluge::modulation {

static_assert(std::is_trivially_copyable_v<project::RelativeParamNode>);
static_assert(sizeof(PublishedLane) % alignof(project::RelativeParamNode) == 0);
static_assert(sizeof(LaneSnapshot) % alignof(LaneSnapshot::Entry) == 0);
static_assert(sizeof(LaneSnapshot::Entry) % alignof(LaneSnapshot::Base) == 0);
static_assert(sizeof(LaneSnapshot::Base) % alignof(instruments::classic::patch::CableRecord) == 0);
static_assert(std::is_trivially_copyable_v<instruments::classic::patch::CableRecord>);

#if ALPHA_OR_BETA_VERSION
std::atomic<uint32_t> publishedBytes{0};
#endif

namespace {
const project::RelativeParamNode* nodesOf(const PublishedLane* lane) {
	return reinterpret_cast<const project::RelativeParamNode*>(lane + 1);
}

size_t laneBytes(uint32_t count) {
	return sizeof(PublishedLane) + (count * sizeof(project::RelativeParamNode));
}

size_t snapshotBytes(uint32_t count, uint32_t baseCount, uint32_t cableCount) {
	return sizeof(LaneSnapshot) + (count * sizeof(LaneSnapshot::Entry)) + (baseCount * sizeof(LaneSnapshot::Base))
	       + (cableCount * sizeof(instruments::classic::patch::CableRecord));
}

void countBytes([[maybe_unused]] int64_t bytes) {
#if ALPHA_OR_BETA_VERSION
	publishedBytes.fetch_add(static_cast<uint32_t>(bytes), std::memory_order_relaxed);
#endif
}
} // namespace

project::LaneView PublishedLane::view(project::LaneFrame frame) const {
	const int64_t clip = project::add_saturating(frame.baseline, clip_offset());
	return {.reference = absolute_nodes ? 0 : clip,
	        .base = project::clamp_to(frame.range, clip),
	        .nodes = std::span<const project::RelativeParamNode>(nodesOf(this), count),
	        .range = frame.range};
}

bool PublishedLane::equals(const project::DocAutoParam& lane) const {
	// A lane's node-state id names its nodes: a write that changes them gives it a new one
	return node_state == lane.node_state() && clip_offset() == lane.clip_offset
	       && absolute_nodes == lane.absolute_nodes;
}

#if ALPHA_OR_BETA_VERSION
namespace {
uint32_t g_laneCopies = 0; ///< [interaction] see publishedLaneCopies()
} // namespace

uint32_t publishedLaneCopies() {
	return g_laneCopies;
}
#endif

const PublishedLane* PublishedLane::copyOf(const project::DocAutoParam& lane) {
#if ALPHA_OR_BETA_VERSION
	g_laneCopies++;
#endif
	const auto count = static_cast<uint32_t>(lane.nodes().size());
	void* memory = deluge::memory::alloc_sdram(laneBytes(count));
	if (memory == nullptr) {
		return nullptr;
	}
	countBytes(static_cast<int64_t>(laneBytes(count)));
	const auto bits = static_cast<uint64_t>(lane.clip_offset);
	auto* copy = new (memory) PublishedLane{.clip_offset_low = static_cast<uint32_t>(bits),
	                                        .clip_offset_high = static_cast<uint32_t>(bits >> 32),
	                                        .count = count,
	                                        .node_state = lane.node_state(),
	                                        .absolute_nodes = lane.absolute_nodes};
	if (count != 0) {
		std::memcpy(static_cast<void*>(copy + 1), &*lane.nodes().begin(), count * sizeof(project::RelativeParamNode));
	}
	return copy;
}

void PublishedLane::hold(const PublishedLane& lane) noexcept {
	lane.holders_++;
}

void PublishedLane::release(const PublishedLane& lane) noexcept {
	if (--lane.holders_ != 0) {
		return;
	}
	countBytes(-static_cast<int64_t>(laneBytes(lane.count)));
	deluge::memory::dealloc(const_cast<PublishedLane*>(&lane));
}

const PublishedLane* LaneSnapshot::find(int32_t key) const {
	const std::span<const Entry> all = entries();
	auto it = std::ranges::lower_bound(all, key, {}, &Entry::key);
	return (it != all.end() && it->key == key) ? it->lane : nullptr;
}

std::span<const LaneSnapshot::Entry> LaneSnapshot::entries() const {
	return {reinterpret_cast<const Entry*>(this + 1), count};
}

std::span<LaneSnapshot::Entry> LaneSnapshot::entriesToFill() {
	return {reinterpret_cast<Entry*>(this + 1), count};
}

std::span<const LaneSnapshot::Base> LaneSnapshot::bases() const {
	return {reinterpret_cast<const Base*>(entries().data() + count), baseCount};
}

std::optional<int64_t> LaneSnapshot::clip_offset(int32_t key) const {
	const std::span<const Base> all = bases();
	auto it = std::ranges::lower_bound(all, key, {}, &Base::key);
	return (it != all.end() && it->key == key) ? std::optional<int64_t>{it->clip_offset()} : std::nullopt;
}

project::LaneFrame LaneSnapshot::frame(int32_t key) const {
	const std::span<const Base> all = bases();
	auto it = std::ranges::lower_bound(all, key, {}, &Base::key);
	return {.baseline = (it != all.end() && it->key == key) ? it->baseline : 0, .range = range};
}

std::optional<int32_t> LaneSnapshot::base_value(int32_t key) const {
	const std::span<const Base> all = bases();
	auto it = std::ranges::lower_bound(all, key, {}, &Base::key);
	if (it == all.end() || it->key != key) {
		return std::nullopt;
	}
	return project::clamp_to(range, project::add_saturating(it->baseline, it->clip_offset()));
}

std::span<const instruments::classic::patch::CableRecord> LaneSnapshot::cables() const {
	return {reinterpret_cast<const instruments::classic::patch::CableRecord*>(bases().data() + baseCount), cableCount};
}

std::span<LaneSnapshot::Base> LaneSnapshot::basesToFill() {
	return {reinterpret_cast<Base*>(entriesToFill().data() + count), baseCount};
}

LaneSnapshot* LaneSnapshot::make(uint32_t count, uint32_t baseCount, CableStructure cables) {
	const auto cableCount = static_cast<uint32_t>(cables.records.size());
	const size_t bytes = snapshotBytes(count, baseCount, cableCount);
	void* memory = deluge::memory::alloc_sdram(bytes);
	if (memory == nullptr) {
		return nullptr;
	}
	countBytes(static_cast<int64_t>(bytes));
	auto* snapshot = new (memory) LaneSnapshot{};
	snapshot->count = count;
	snapshot->baseCount = baseCount;
	snapshot->cableCount = cableCount;
	if (cableCount != 0) {
		std::ranges::copy(cables.records,
		                  const_cast<instruments::classic::patch::CableRecord*>(snapshot->cables().data()));
	}
	snapshot->routing_ = cables.routing;
	if (cables.routing != nullptr) {
		cables.routing->hold();
	}
	return snapshot;
}

void LaneSnapshot::release(void* snapshot) {
	auto* gone = static_cast<LaneSnapshot*>(snapshot);
	release_filled(gone, gone->count);
}

void LaneSnapshot::release_filled(LaneSnapshot* gone, std::size_t filled) noexcept {
	for (const Entry& entry : gone->entriesToFill().first(filled)) {
		PublishedLane::release(*entry.lane);
	}
	if (gone->routing_ != nullptr) {
		gone->routing_->let_go();
	}
	countBytes(-static_cast<int64_t>(snapshotBytes(gone->count, gone->baseCount, gone->cableCount)));
	deluge::memory::dealloc(gone);
}

} // namespace deluge::modulation
