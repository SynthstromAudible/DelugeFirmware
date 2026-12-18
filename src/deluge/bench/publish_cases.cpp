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
/// @brief The publish case: what one base edit costs to publish. A synth's patched set, built by hand with one
/// automated lane, is snapshotted after each base change and the snapshot freed: the build of the publish without the
/// swap or the retire.

#include "bench/cases.h"
#include "memory/heaps.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_set.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
import std.compat;

namespace deluge::bench {
namespace {

namespace modulation = deluge::modulation;

/// Any two of the set's params: the case times the publish, not what the params mean.
constexpr int32_t kAutomatedParam = 0;
constexpr int32_t kEditedParam = 1;

struct PublishRig {
	ParamCollectionSummary summary{};
	PatchedParamSet patched{&summary};
	const modulation::LaneSnapshot* published = nullptr;
	int32_t value = 0;
};

/// Built once, in the app's fast heap.
PublishRig& publish_rig() {
	static PublishRig* rig = new (deluge::memory::alloc_fast(sizeof(PublishRig), alignof(PublishRig))) PublishRig{};
	return *rig;
}

modulation::LaneSnapshot* snapshot_of(PublishRig& r) {
	return modulation::buildSnapshot([&](modulation::LaneVisit visit) { r.patched.forEachLane(visit); },
	                                 [&](modulation::BaseVisit visit) { r.patched.forEachBase(visit); }, r.published);
}

} // namespace

void PublishCase::setup(std::size_t /*n*/) {
	PublishRig& r = publish_rig();
	if (r.published != nullptr) {
		return;
	}
	{
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
		(void)deluge::project::setNodeAtPos(deluge::project::LaneFrame{}, *r.patched.docForParam(kAutomatedParam), 96,
		                                    1 << 28, false);
	}
	r.published = snapshot_of(r);
}

void PublishCase::block(std::size_t /*n*/) {
	PublishRig& r = publish_rig();
	{
		const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
		deluge::project::set_base(*r.patched.docForParam(kEditedParam), 0, ++r.value);
	}
	const modulation::LaneSnapshot* next = snapshot_of(r);
	if (next != nullptr) {
		modulation::discardSnapshot(next, r.published);
	}
}

namespace {

/// The lane the edit cases write: kEditNodes nodes over a loop of kEditLoop.
constexpr int32_t kEditNodes = 64;
constexpr int32_t kEditLoop = 384;

deluge::project::DocAutoParam& edit_lane() {
	static auto* lane =
	    new (deluge::memory::alloc_fast(sizeof(deluge::project::DocAutoParam), alignof(deluge::project::DocAutoParam)))
	        deluge::project::DocAutoParam{};
	return *lane;
}

} // namespace

void LaneEditCase::setup(std::size_t /*n*/) {
	deluge::project::DocAutoParam& lane = edit_lane();
	if (!lane.nodes().empty()) {
		return;
	}
	const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Fresh};
	const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
	for (int32_t i = 0; i < kEditNodes; ++i) {
		(void)deluge::project::setNodeAtPos(deluge::project::LaneFrame{}, lane, i * (kEditLoop / kEditNodes), i << 20,
		                                    false);
	}
}

void LaneEditCase::block(std::size_t /*n*/) {
	deluge::project::DocAutoParam& lane = edit_lane();
	const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Fresh};
	const deluge::project::EditGuard guard{deluge::project::ModelEdit::NodeKernel};
	switch (kind_) {
	case LaneEdit::WriteOwn:
		lane.write_nodes()[0].set_offset(++value_);
		break;
	case LaneEdit::WriteHeld: {
		const deluge::project::DocAutoParam held = lane; // what an undo step's snapshot of the lane holds
		lane.write_nodes()[0].set_offset(++value_);
		break;
	}
	case LaneEdit::ShiftRecorded:
		(void)deluge::project::shift_recorded(lane, 1, kEditLoop);
		break;
	}
}

} // namespace deluge::bench
