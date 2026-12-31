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

#include "modulation/params/param_collection.h"
#include "base/function_ref.h"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/lane_change.h"
#include "model/lane_changes.h"
#include "model/mod_controllable/delay_type.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/record_events.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "processing/players/binding.h"
#include "processing/players/player_commands.h"
#include "project/baselines.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/song.h"
import std.compat;

namespace {
/// [render] or [interaction] The serial the next collection made is given.
std::atomic<uint32_t> g_nextSerial{1};
} // namespace

ParamCollection::ParamCollection(int32_t newObjectSize, ParamCollectionSummary* summary)
    : objectSize(newObjectSize), serial_(g_nextSerial.fetch_add(1, std::memory_order_relaxed)) {
	for (int32_t i = 0; i < kMaxNumUnsignedIntegerstoRepAllParams; i++) {
		summary->whichParamsAreAutomated[i] = 0;
	}
	deluge::modulation::LanePublication::made(*this);
}

ParamCollection::ParamCollection(const ParamCollection& other)
    : objectSize(other.objectSize), serial_(g_nextSerial.fetch_add(1, std::memory_order_relaxed)), model_(other.model_),
      baselineOwner_(other.baselineOwner_), positioned_(other.positioned()), lastPlayedPos_(other.lastPlayedPos_),
      lastPlayedLength_(other.lastPlayedLength_), lastPlayedReversed_(other.lastPlayedReversed_) {
	// A copy shows its lanes where its source was last played or positioned, as the source does
	deluge::modulation::LanePublication::made(*this);
}

deluge::project::LaneView ParamCollection::playedLane(int32_t paramId) {
	if (deluge::memory::onRenderTier()) {
		// The render plays the published lanes, framed by the published baselines; a lane being recorded plays what
		// the render writes into its working copy, in the same frame, so a baseline turned mid-take moves it at its
		// publish. A collection not yet published plays nothing (counted).
		const deluge::modulation::LaneSnapshot* snapshot = published();
		if (snapshot == nullptr) {
			deluge::modulation::noteRenderUnpublishedRead();
		}
		const deluge::project::LaneFrame frame =
		    snapshot != nullptr ? snapshot->frame(paramId) : deluge::project::LaneFrame{.range = paramRange()};
		if (hasWorkingCopies()) {
			if (const deluge::project::DocAutoParam* copy = deluge::modulation::workingCopy(*this, paramId)) {
				return deluge::project::LaneView::of(*copy, frame.baseline, frame.range);
			}
		}
		const deluge::modulation::PublishedLane* lane = snapshot != nullptr ? snapshot->find(paramId) : nullptr;
		return (lane != nullptr) ? lane->view(frame) : deluge::project::LaneView{};
	}
	const deluge::project::DocAutoParam* lane = readDocParamForKey(paramId);
	return (lane != nullptr) ? deluge::project::LaneView::of(*lane, baselineOf(paramId), paramRange())
	                         : deluge::project::LaneView{};
}

void ParamCollection::forEachLane(
    deluge::base::function_ref<void(int32_t, const deluge::project::DocAutoParam&)> visit) {
	forEachStoredLane([&](int32_t key, const deluge::project::DocAutoParam& lane) {
		if (!lane.nodes().empty()) {
			visit(key, lane);
		}
	});
}

void ParamCollection::forEachBase(
    deluge::base::function_ref<void(int32_t key, int64_t clip_offset, int32_t baseline)> visit) {
	const BaselineReader baselines = baselineReader();
	forEachStoredLane([&](int32_t key, const deluge::project::DocAutoParam& lane) {
		visit(key, lane.clip_offset, baselines.of(key));
	});
}

int32_t ParamCollection::baselineOf(int32_t key) {
	deluge::modulation::noteRenderUnpublishedRead(); // the render reads its baselines from the published snapshot
	return modelBaseline(key);
}

int32_t ParamCollection::modelBaseline(int32_t key) const {
	return baselineReader().of(key);
}

ParamCollection::BaselineReader ParamCollection::baselineReader() const {
	const deluge::modulation::params::Kind kind = getParamKind();
	return {.table = model_ != nullptr ? model_->baselines.of(baselineOwner_) : nullptr,
	        .space = deluge::bridge::spaceOf(kind),
	        .kind = kind};
}

int32_t ParamCollection::BaselineReader::of(int32_t key) const {
	return table != nullptr ? deluge::project::baseline_in(*table, space, deluge::bridge::paramIdOf(kind, key)) : 0;
}

const deluge::project::Baselines* ParamCollection::baselineTable() const {
	return model_ != nullptr ? &model_->baselines : nullptr;
}

void ParamCollection::rebaseTo(const deluge::project::Song* model, deluge::project::OwnerId owner) {
	if (hasBaselineOwner(model, owner) || (model_ == nullptr && model == nullptr)) {
		return;
	}
	// Each lane's value stays: its offset from the old baseline becomes one from the new
	std::vector<std::pair<int32_t, int32_t>> old;
	forEachStoredLane(
	    [&](int32_t key, const deluge::project::DocAutoParam&) { old.emplace_back(key, baselineOf(key)); });
	setBaselineOwner(model, owner);
	// A lane's working copy is in the lane's frame, so it moves with it: the commit writes it back over the lane
	std::optional<AudioExcludedSection> section;
	if (hasWorkingCopies()) {
		section.emplace();
		// A write queued for a copy carries the baseline of the frame it was made in: it lands before the frame moves
		if (currentSong != nullptr) {
			deluge::modulation::applyRecordEvents(*currentSong);
		}
	}
	for (const auto& [key, before] : old) {
		const int32_t after = baselineOf(key);
		if (after != before) {
			const int64_t shift = int64_t{before} - after;
			deluge::project::DocAutoParam* lane = findDocParamForKey(key);
			lane->clip_offset = deluge::project::add_saturating(lane->clip_offset, shift);
			if (deluge::project::DocAutoParam* copy = deluge::modulation::workingCopy(*this, key)) {
				copy->clip_offset = deluge::project::add_saturating(copy->clip_offset, shift);
			}
		}
	}
	section.reset();
	if (!old.empty()) {
		deluge::modulation::markLanesChanged(*this);
	}
}

void ParamCollection::forEachLaneAppended(
    ParamCollection& other, const ParamCollectionSummary& otherSummary, int32_t oldLength,
    int32_t reverseThisRepeatWithLength, bool pingpongingGenerally,
    deluge::base::function_ref<void(int32_t, const deluge::project::DocAutoParam&)> visit) {
	// The keys the repeat changes: those the other collection has nodes to repeat in
	std::vector<int32_t> appended;
	forEachAppendedKey(other, otherSummary, [&](int32_t key) {
		const deluge::project::DocAutoParam* src = other.readDocParamForKey(key);
		if (src == nullptr || src->nodes().empty()) {
			return;
		}
		appended.push_back(key);
		const deluge::project::DocAutoParam* lane = readDocParamForKey(key);
		deluge::project::DocAutoParam copy = lane != nullptr ? *lane : deluge::project::DocAutoParam{};
		deluge::project::appendParam(frameOf(key), copy, *src, oldLength, reverseThisRepeatWithLength,
		                             pingpongingGenerally);
		if (!copy.nodes().empty()) {
			visit(key, copy);
		}
	});
	forEachLane([&](int32_t key, const deluge::project::DocAutoParam& lane) {
		if (std::ranges::find(appended, key) == appended.end()) {
			visit(key, lane);
		}
	});
}

ParamCollection::~ParamCollection() {
	noteSetChanged(); // a set gone: what an address resolves to may have moved (players::AddressIndex)
	deluge::modulation::dropWorkingCopies(*this);
	deluge::modulation::LanePublication::gone(*this);
}

void ParamCollection::mark_gone() noexcept {
	if (binding_ != nullptr) {
		binding_->sourceGone(*this);
		binding_ = nullptr;
	}
	gone_.store(true, std::memory_order_release);
	noteSetChanged();
}

void ParamCollection::notifyParamModifiedInSomeWay(const deluge::bridge::LaneTarget& lane,
                                                   const deluge::model::LaneChange& change) {
	deluge::model::onLaneChanged(lane, change);
}

void ParamCollection::scheduleNow() {
	if (binding_ != nullptr) {
		binding_->schedule_now(*this);
	}
}

void ParamCollection::setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) {
	scheduleNow();
}

void ParamCollection::notifyPingpongOccurred(ModelStackWithParamCollection* modelStack) {
	scheduleNow();
	if (binding_ != nullptr) {
		binding_->pingponged(*this);
	}
}
