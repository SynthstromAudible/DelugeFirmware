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
#include "project/param_edit.h"
#include <cstddef>
#include <new>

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
		deluge::project::EditGuard guard{deluge::project::ModelEdit::NODE_KERNEL};
		(void)deluge::project::setNodeAtPos(deluge::project::LaneFrame{}, *r.patched.docForParam(kAutomatedParam), 96,
		                                    1 << 28, false);
	}
	r.published = snapshot_of(r);
}

void PublishCase::block(std::size_t /*n*/) {
	PublishRig& r = publish_rig();
	{
		deluge::project::EditGuard guard{deluge::project::ModelEdit::PARAM_STORE};
		deluge::project::set_base(*r.patched.docForParam(kEditedParam), 0, ++r.value);
	}
	const modulation::LaneSnapshot* next = snapshot_of(r);
	if (next != nullptr) {
		modulation::discardSnapshot(next, r.published);
	}
}

} // namespace deluge::bench
