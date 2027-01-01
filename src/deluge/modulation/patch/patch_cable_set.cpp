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

#include "modulation/patch/patch_cable_set.h"
#include "base/function_ref.h"
#include "definitions_cxx.hpp"
#include "io/midi/midi_device.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit_cable.h"
#include "model/edits/param_address_for.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_store_handle.h"
#include "model/project_bridge/patch_cable_words.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/cable_structure.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param.h"
#include "modulation/patch/patch_cable.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/player_block.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound.h"
#include "project/baselines.h"
#include "project/edit_guard.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "storage/storage_manager.h"
#include "util/exceptions.h"
#include "util/functions.h"
#include "util/misc.h"
#include "util/structural_edit_probe.h"
import std.compat;
import deluge.base.contract;
import deluge.instruments.classic.patch;
import deluge.instruments.classic.audio.matrix;

using namespace deluge::site::literals;
#include "model/model_log.h"
#include <libdeluge/system.h>
#include <string.h>

using deluge::model::model_log;

namespace params = deluge::modulation::params;
using deluge::project::EditGuard;
using deluge::project::ModelEdit;

void flagCable(uint32_t* flags, int32_t c) {
	int32_t idx;
	if constexpr (kNumUnsignedIntegersToRepPatchCables > 1) {
		idx = c >> 5;
	}
	else {
		idx = 0;
	}
	flags[idx] |= ((uint32_t)1 << (c & 31));
}

void unflagCable(uint32_t* flags, int32_t c) {
	int32_t idx;
	if constexpr (kNumUnsignedIntegersToRepPatchCables > 1) {
		idx = c >> 5;
	}
	else {
		idx = 0;
	}
	flags[idx] &= ~((uint32_t)1 << (c & 31));
}

void PatchCableSet::dropRouting() {
	if (compiled_ != nullptr) {
		compiled_->let_go();
		compiled_ = nullptr;
		deluge::modulation::markLanesChanged(*this);
	}
}

PatchCableSet::PatchCableSet(ParamCollectionSummary* summary) : ParamCollection(sizeof(PatchCableSet), summary) {
}

PatchCableSet::~PatchCableSet() {
	if (compiled_ != nullptr) {
		compiled_->let_go();
	}
	for (int32_t c = 0; c < numPatchCables; c++) {
		patchCables[c].~PatchCable();
	}
	deluge::memory::dealloc(patchCables);
}

bool PatchCableSet::resizeCables(uint8_t count) {
	const uint8_t oldCount = numPatchCables;
	if (count == oldCount) {
		return true;
	}
	PatchCable* storage = nullptr;
	if (count != 0) {
		storage = static_cast<PatchCable*>(deluge::memory::alloc_fast(sizeof(PatchCable) * count, alignof(PatchCable)));
		if (storage == nullptr && count > oldCount) {
			return false;
		}
	}
	if (storage == nullptr && count != 0) {
		// A shrink with no memory for the smaller storage drops the cables where they are: it never fails.
		{
			AudioExcludedSection section;
			deluge::noteStructuralEdit(deluge::StructuralContainer::PATCH_CABLES);
			if (count < numUsablePatchCables) {
				dropRouting();
				numUsablePatchCables = count;
			}
			numPatchCables = count;
		}
		for (int32_t c = count; c < oldCount; c++) {
			patchCables[c].~PatchCable();
		}
		return true;
	}
	PatchCable* old = patchCables;
	const uint8_t kept = std::min(count, oldCount);
	{
		// The render walks these cables and ticks their amounts, so they move and the new storage is published with it
		// excluded: it sees all of the old storage or all of the new.
		AudioExcludedSection section;
		deluge::noteStructuralEdit(deluge::StructuralContainer::PATCH_CABLES);
		if (kept != 0) {
			memcpy(static_cast<void*>(storage), old,
			       sizeof(PatchCable) * kept); // a move: the old copies are not destroyed
		}
		for (int32_t c = kept; c < count; c++) {
			new (&storage[c]) PatchCable();
		}
		if (count < numUsablePatchCables) {
			// The Destinations may refer to a dropped cable. No patching until setupPatching() runs again.
			dropRouting();
			numUsablePatchCables = count;
		}
		patchCables = storage;
		numPatchCables = count;
	}
	for (int32_t c = kept; c < oldCount; c++) {
		old[c].~PatchCable();
	}
	deluge::memory::dealloc(old);
	return true;
}

namespace {
/// The cable as a model list holds it.
deluge::project::DocCable docCableOf(const deluge::instruments::classic::patch::CableRecord& record) {
	return {.depth = {static_cast<uint32_t>(PatchCableSet::getParamId(record.target, record.source))},
	        .polarity = static_cast<uint8_t>(record.polarity)};
}

/// The cable a model list's entry names.
deluge::instruments::classic::patch::CableRecord recordOfDoc(const deluge::project::DocCable& cable) {
	deluge::instruments::classic::patch::CableTarget target;
	PatchSource source;
	PatchCableSet::dissectParamId(cable.depth.value, &target, &source);
	return {source, target, static_cast<deluge::instruments::classic::patch::CablePolarity>(cable.polarity)};
}
} // namespace

static_assert(deluge::project::kMaxRoutesPerSet == kMaxNumPatchCables);

std::vector<deluge::project::DocCable> PatchCableSet::listWithDerived() const {
	const std::vector<deluge::project::DocCable>& own = cables();
	std::vector<deluge::project::DocCable> list{own};
	if (baselineTable() == nullptr) {
		return list;
	}
	for (const auto& [depth, route] :
	     deluge::project::routes_lacking(*baselineTable(), baselineOwner(), own, deluge::bridge::depthOfCableWord)) {
		if (list.size() >= kMaxNumPatchCables) {
			model_log::debug("a set is full: its owner's route {:x} is not patched"_f, depth.value);
			continue;
		}
		list.push_back({.depth = {deluge::bridge::cableWordOf(depth)}, .polarity = route.polarity});
	}
	return list;
}

bool PatchCableSet::isDerived(PatchSource from, deluge::instruments::classic::patch::CableTarget target) const {
	const uint32_t id = static_cast<uint32_t>(getParamId(target, from));
	const auto named = [&](const deluge::project::DocCable& cable) { return cable.depth.value == id; };
	return std::ranges::none_of(cables(), named) && records_.find(from, target).has_value();
}

std::bitset<kNumParamsForPatching> PatchCableSet::followBaselines() {
	const std::vector<deluge::project::DocCable> list = listWithDerived();
	std::vector<deluge::project::DocCable> derived{list.begin() + static_cast<std::ptrdiff_t>(cables().size()),
	                                               list.end()};
	std::bitset<kNumParamsForPatching> marked;
	const auto mark_unmatched = [&](const std::vector<deluge::project::DocCable>& from,
	                                const std::vector<deluge::project::DocCable>& in) {
		for (const deluge::project::DocCable& cable : from) {
			if (std::ranges::find(in, cable) == in.end()) {
				const uint8_t param = recordOfDoc(cable).target.param_index();
				if (param < deluge::modulation::params::kNumParams) {
					marked.set(param);
				}
			}
		}
	};
	mark_unmatched(derived, derived_);
	mark_unmatched(derived_, derived);
	derived_ = std::move(derived);
	for (size_t p = 0; p < marked.size(); p++) {
		if (marked.test(p)) {
			markListChanged(static_cast<uint8_t>(p));
		}
	}
	return marked;
}

PatchCableSet* PatchCableSet::of(ParamCollection* collection) {
	return collection != nullptr && collection->getParamKind() == deluge::modulation::params::Kind::PatchCable
	           ? static_cast<PatchCableSet*>(collection)
			   : nullptr;
}

std::bitset<kNumParamsForPatching> PatchCableSet::paramsOutOfStep() const {
	const std::vector<deluge::project::DocCable> list = listWithDerived();
	std::vector<deluge::project::DocCable> played;
	for (size_t c = 0; c < records_.size(); c++) {
		played.push_back(docCableOf(records_[c]));
	}
	std::bitset<kNumParamsForPatching> out;
	const auto mark_unmatched = [&](const std::vector<deluge::project::DocCable>& from,
	                                const std::vector<deluge::project::DocCable>& in) {
		for (const deluge::project::DocCable& cable : from) {
			if (std::ranges::find(in, cable) == in.end()) {
				const uint8_t param = recordOfDoc(cable).target.param_index();
				if (param < deluge::modulation::params::kNumParams) {
					out.set(param);
				}
			}
		}
	};
	mark_unmatched(list, played);
	mark_unmatched(played, list);
	return out;
}

deluge::instruments::classic::CableRecords PatchCableSet::cableRecords(bool withDerived) const {
	deluge::instruments::classic::CableRecords records;
	for (const deluge::project::DocCable& cable : withDerived ? listWithDerived() : cables()) {
		(void)records.append(recordOfDoc(cable));
	}
	return records;
}

std::vector<deluge::project::DocCable>::iterator
PatchCableSet::listEntry(PatchSource from, deluge::instruments::classic::patch::CableTarget target) {
	const uint32_t id = static_cast<uint32_t>(getParamId(target, from));
	std::vector<deluge::project::DocCable>& list = cables();
	return std::ranges::find(list, id, [](const deluge::project::DocCable& cable) { return cable.depth.value; });
}

PatchCable* PatchCableSet::addCable() {
	if (numPatchCables >= kMaxNumPatchCables || !resizeCables(numPatchCables + 1)) {
		return nullptr;
	}
	return &patchCables[numPatchCables - 1];
}

void PatchCableSet::truncateCables(uint8_t count) {
	count = std::min(count, numPatchCables);
	// A dropped cable's lane goes with it, unless a kept cable has the same identity (a removal moves the last cable
	// over the removed one, so for a moment both slots hold it).
	for (int32_t c = count; c < numPatchCables; c++) {
		const auto same = [&](const PatchCable& kept) {
			return kept.from == patchCables[c].from && kept.destination == patchCables[c].destination;
		};
		if (std::none_of(patchCables, patchCables + count, same)) {
			eraseLane(patchCables[c].from, patchCables[c].destination);
			if (const auto entry = listEntry(patchCables[c].from, patchCables[c].destination);
			    entry != cables().end()) {
				const EditGuard guard{ModelEdit::ParamStore};
				cables().erase(entry); // in place: the rest keep their edit order
			}
		}
	}
	(void)resizeCables(count); // a shrink never fails
	records_.truncate(count);
	publishRecords();
}

PatchCable* PatchCableSet::appendRuntime(const deluge::instruments::classic::patch::CableRecord& record) {
	PatchCable* cable = addCable();
	if (cable == nullptr) {
		return nullptr;
	}
	records_.append(record);
	publishRecords();
	cable->from = record.source;
	cable->destination = record.target;
	cable->polarity = static_cast<Polarity>(record.polarity);
	// Every cable has its lane from the start, so a lookup never grows the table under a lane already handed out.
	(void)laneFor(record.source, cable->destination);
	return cable;
}

PatchCable* PatchCableSet::appendCable(const deluge::instruments::classic::patch::CableRecord& record) {
	PatchCable* cable = appendRuntime(record);
	if (cable == nullptr) {
		return nullptr;
	}
	{
		const EditGuard guard{ModelEdit::ParamStore};
		std::vector<deluge::project::DocCable>& list = cables();
		list.reserve(kMaxNumPatchCables);
		list.push_back(docCableOf(record)); // an add appends: edit order
	}
	laneFor(record.source, cable->destination) = {};
	return cable;
}

PatchCable* PatchCableSet::appendDefaultCable(PatchSource from, uint8_t to, int32_t amount) {
	PatchCable* cable = appendCable(
	    {from, deluge::instruments::classic::patch::CableTarget::param(to),
		 static_cast<deluge::instruments::classic::patch::CablePolarity>(PatchCable::getDefaultPolarity(from))});
	if (cable != nullptr) {
		cable->param.setBase(*docForParam(numPatchCables - 1), baselineOfCable(numPatchCables - 1), amount);
	}
	return cable;
}

void PatchCableSet::setPolarity(uint8_t c, Polarity polarity) {
	if (const auto entry = listEntry(patchCables[c].from, patchCables[c].destination); entry != cables().end()) {
		const EditGuard guard{ModelEdit::ParamStore};
		entry->polarity = static_cast<uint8_t>(polarity); // in place
	}
	records_.set_polarity(c, static_cast<deluge::instruments::classic::patch::CablePolarity>(polarity));
	publishRecords();
	patchCables[c].polarity = polarity;
}

void PatchCableSet::permuteCables(std::span<const uint8_t> order) {
	bool moves = false;
	for (size_t c = 0; c < order.size(); c++) {
		moves = moves || order[c] != c;
	}
	if (!moves) {
		return; // the order they are in: nothing moves, nothing to republish
	}
	records_.permute(order);
	publishRecords();
	// cur[c]: the original index of the cable now at c; where[o]: where original cable o now is.
	std::array<uint8_t, kMaxNumPatchCables> cur{};
	std::array<uint8_t, kMaxNumPatchCables> where{};
	for (size_t c = 0; c < order.size(); c++) {
		cur[c] = where[c] = static_cast<uint8_t>(c);
	}
	for (size_t c = 0; c < order.size(); c++) {
		const uint8_t p = where[order[c]];
		if (p == c) {
			continue;
		}
		swapCables(static_cast<int32_t>(c), p);
		const uint8_t displaced = cur[c];
		cur[p] = displaced;
		where[displaced] = p;
		cur[c] = order[c];
		where[order[c]] = static_cast<uint8_t>(c);
	}
}

deluge::project::DocAutoParam& PatchCableSet::laneFor(PatchSource from,
                                                      deluge::instruments::classic::patch::CableTarget target) {
	if (deluge::memory::onRenderTier()) {
		return *deluge::modulation::renderFaultLane(); // before the set makes a lane of its own
	}
	deluge::modulation::markLanesChanged(*this);
	const deluge::plugin::ParamId id = deluge::bridge::cable_depth(from, target);
	std::vector<deluge::project::DocCableDepth>& table = depths();
	for (deluge::project::DocCableDepth& lane : table) {
		if (lane.depth == id) {
			return lane.amount;
		}
	}
	const auto derived = std::ranges::find(derivedDepths_, id, &deluge::project::DocCableDepth::depth);
	if (listEntry(from, target) == cables().end()) {
		// A derived cable's lane (offset 0: it plays its owner's route) is the set's own, never the model's
		if (derived != derivedDepths_.end()) {
			return derived->amount;
		}
		const EditGuard guard{ModelEdit::ParamStore};
		// Room for a lane per route the set derives, in one allocation, not a full set's worth per set
		derivedDepths_.reserve(std::max(derived_.size(), derivedDepths_.size() + 1));
		derivedDepths_.push_back({.depth = id, .amount = {}});
		return derivedDepths_.back().amount;
	}
	const EditGuard guard{ModelEdit::ParamStore};
	// A cable the list now holds takes its derived lane with it
	table.push_back(
	    {.depth = id,
		 .amount = derived != derivedDepths_.end() ? std::move(derived->amount) : deluge::project::DocAutoParam{}});
	if (derived != derivedDepths_.end()) {
		derivedDepths_.erase(derived);
	}
	return table.back().amount;
}

void PatchCableSet::eraseLane(PatchSource from, deluge::instruments::classic::patch::CableTarget target) {
	deluge::modulation::markLanesChanged(*this);
	const deluge::plugin::ParamId id = deluge::bridge::cable_depth(from, target);
	// The lane's nodes are moved out inside the store edit and freed after it.
	deluge::project::DocAutoParam dropped;
	const EditGuard guard{ModelEdit::ParamStore};
	std::vector<deluge::project::DocCableDepth>& table = depths();
	auto lane = std::ranges::find(table, id, &deluge::project::DocCableDepth::depth);
	if (lane != table.end()) {
		dropped = std::move(lane->amount);
		table.erase(lane);
	}
	if (auto derived = std::ranges::find(derivedDepths_, id, &deluge::project::DocCableDepth::depth);
	    derived != derivedDepths_.end()) {
		derivedDepths_.erase(derived);
	}
}

deluge::project::DocAutoParam* PatchCableSet::docForParam(int32_t c) {
	return &laneFor(patchCables[c].from, patchCables[c].destination);
}

void PatchCableSet::relocateDepthsInto(const deluge::bridge::ParamStoreHandle& store) {
	std::vector<deluge::project::DocCableDepth>* const slot = store.write_cable_depths();
	if (slot == nullptr) {
		return;
	}
	std::vector<deluge::project::DocCableDepth>& current = depths();
	const EditGuard guard{ModelEdit::ParamStore};
	if (&current != slot) {
		*slot = std::move(current);
		current.clear();
	}
	treeDepths_.emplace(store);
}

void PatchCableSet::bindCables(const deluge::bridge::ParamStoreHandle& store) {
	std::vector<deluge::project::DocCable>* const model = store.write_cables();
	if (model == nullptr) {
		return;
	}
	// The set's list is the truth, as its depth lanes are (relocateDepthsInto): the slot takes it, replacing what it
	// held, and the set's cables stay where the compile put them, so the routing still indexes them.
	std::vector<deluge::project::DocCable>& current = cables();
	const EditGuard guard{ModelEdit::ParamStore};
	if (&current != model) {
		model->reserve(kMaxNumPatchCables);
		*model = std::move(current);
		current.clear();
	}
	treeCables_.emplace(store);
}

bool PatchCableSet::rebuildFromList() {
	const std::vector<deluge::project::DocCable> list = listWithDerived();
	const auto matches = [&](size_t i, size_t c) { return docCableOf(records_[c]).depth.value == list[i].depth.value; };
	bool same = records_.size() == list.size();
	for (size_t i = 0; same && i < list.size(); i++) {
		same = matches(i, i) && static_cast<uint8_t>(records_[i].polarity) == list[i].polarity;
	}
	if (same) {
		return true;
	}
	AudioExcludedSection section; // the render never sees the set half-rebuilt
	if (!compiling_) {
		return takeListAdditions();
	}
	// The runtime cables a permutation of the list's: reorder them, keeping everything else.
	if (records_.size() == list.size()) {
		std::array<uint8_t, kMaxNumPatchCables> order{};
		std::bitset<kMaxNumPatchCables> taken;
		bool permutation = true;
		for (size_t i = 0; permutation && i < list.size(); i++) {
			permutation = false;
			for (size_t c = 0; c < records_.size(); c++) {
				if (!taken[c] && matches(i, c)) {
					order[i] = static_cast<uint8_t>(c);
					taken.set(c);
					permutation = true;
					break;
				}
			}
		}
		if (permutation) {
			permuteCables(std::span{order}.first(list.size()));
			for (size_t i = 0; i < list.size(); i++) {
				records_.set_polarity(
				    i, static_cast<deluge::instruments::classic::patch::CablePolarity>(list[i].polarity));
				patchCables[i].polarity = static_cast<Polarity>(list[i].polarity);
			}
			publishRecords();
			return true;
		}
	}
	// Otherwise built again: a cable the list no longer holds loses its lane, the rest keep theirs.
	for (int32_t c = 0; c < numPatchCables; c++) {
		const uint32_t id = docCableOf(records_[c]).depth.value;
		if (std::ranges::find(list, id, [](const deluge::project::DocCable& cable) { return cable.depth.value; })
		    == list.end()) {
			eraseLane(patchCables[c].from, patchCables[c].destination);
		}
	}
	records_.truncate(0);
	(void)resizeCables(0);
	publishRecords();
	for (const deluge::project::DocCable& cable : list) {
		if (appendRuntime(recordOfDoc(cable)) == nullptr) {
			return false;
		}
	}
	return true;
}

bool PatchCableSet::takeListAdditions() {
	// Outside a compile the routing indexes the cables where they stand: none moves or goes. A polarity is synced in
	// place and a cable new to the list appended; a reorder or a removal waits for the compile the edit marked.
	const std::vector<deluge::project::DocCable> list = listWithDerived();
	bool changed = false;
	for (const deluge::project::DocCable& cable : list) {
		const deluge::instruments::classic::patch::CableRecord record = recordOfDoc(cable);
		if (const std::optional<size_t> c = records_.find(record.source, record.target)) {
			if (records_[*c].polarity != record.polarity) {
				records_.set_polarity(*c, record.polarity);
				patchCables[*c].polarity = static_cast<Polarity>(cable.polarity);
				changed = true;
			}
			continue;
		}
		deluge::noteStructuralEdit(deluge::StructuralContainer::PATCH_CABLES);
		if (appendRuntime(record) == nullptr) {
			return false;
		}
	}
	if (changed) {
		publishRecords();
	}
	return true;
}

void PatchCableSet::bindDepthsExternal(const deluge::bridge::ParamStoreHandle& store) {
	const EditGuard guard{ModelEdit::ParamStore};
	ownDepths_.clear();
	treeDepths_.emplace(store);
}

void PatchCableSet::ownExternalStores() {
	if (treeDepths_) {
		const std::vector<deluge::project::DocCableDepth>* const external = treeDepthList();
		std::vector<deluge::project::DocCableDepth> own =
		    external != nullptr ? *external : std::vector<deluge::project::DocCableDepth>{};
		const EditGuard guard{ModelEdit::ParamStore};
		ownDepths_ = std::move(own);
		treeDepths_.reset();
	}
	if (treeCables_) {
		const std::vector<deluge::project::DocCable>* const external = treeCableList();
		std::vector<deluge::project::DocCable> own =
		    external != nullptr ? *external : std::vector<deluge::project::DocCable>{};
		ownCables_ = std::move(own);
		treeCables_.reset();
	}
}

namespace {
/// @brief What a list read on the render gives: nothing, the read counted as a fault.
template <typename T>
std::vector<T>& renderFault() {
	deluge::modulation::noteRenderModelRead();
	static std::vector<T> none;
	none.clear();
	return none;
}
} // namespace

std::vector<deluge::project::DocCable>& PatchCableSet::cables() {
	if (deluge::memory::onRenderTier()) {
		return renderFault<deluge::project::DocCable>();
	}
	std::vector<deluge::project::DocCable>* const list = writableCableList();
	return list != nullptr ? *list : ownCables_;
}

const std::vector<deluge::project::DocCable>& PatchCableSet::cables() const {
	if (deluge::memory::onRenderTier()) {
		return renderFault<deluge::project::DocCable>();
	}
	const std::vector<deluge::project::DocCable>* const list = treeCableList();
	return list != nullptr ? *list : ownCables_;
}

std::vector<deluge::project::DocCableDepth>& PatchCableSet::depths() {
	if (deluge::memory::onRenderTier()) {
		return renderFault<deluge::project::DocCableDepth>();
	}
	std::vector<deluge::project::DocCableDepth>* const list = writableDepthList();
	return list != nullptr ? *list : ownDepths_;
}

const std::vector<deluge::project::DocCableDepth>& PatchCableSet::depths() const {
	if (deluge::memory::onRenderTier()) {
		return renderFault<deluge::project::DocCableDepth>();
	}
	const std::vector<deluge::project::DocCableDepth>* const list = treeDepthList();
	return list != nullptr ? *list : ownDepths_;
}

const deluge::project::DocAutoParam* PatchCableSet::readDocParamForKey(int32_t paramId) const {
	PatchSource s;
	deluge::instruments::classic::patch::CableTarget desc;
	dissectParamId(paramId, &desc, &s);
	if (getPatchCableIndex(s, desc) == 255) {
		return nullptr;
	}
	const deluge::plugin::ParamId id = deluge::bridge::cable_depth(s, desc);
	for (const auto* table : {&depths(), &derivedDepths_}) {
		const auto lane = std::ranges::find(*table, id, &deluge::project::DocCableDepth::depth);
		if (lane != table->end()) {
			return &lane->amount;
		}
	}
	return nullptr;
}

void PatchCableSet::publishRecords() {
	deluge::modulation::markLanesChanged(*this); // the snapshot holds the records too
}

deluge::project::DocAutoParam* PatchCableSet::docParamForId(int32_t paramId) {
	PatchSource s;
	deluge::instruments::classic::patch::CableTarget desc;
	dissectParamId(paramId, &desc, &s);
	uint8_t c = getPatchCableIndex(s, desc);
	return (c == 255) ? nullptr : docForParam(c);
}

deluge::project::DocAutoParam* PatchCableSet::findDocParamForKey(int32_t paramId) {
	PatchSource s;
	deluge::instruments::classic::patch::CableTarget desc;
	dissectParamId(paramId, &desc, &s);
	if (getPatchCableIndex(s, desc) == 255) {
		return nullptr;
	}
	const deluge::plugin::ParamId id = deluge::bridge::cable_depth(s, desc);
	for (deluge::project::DocCableDepth& lane : depths()) {
		if (lane.depth == id) {
			return &lane.amount;
		}
	}
	for (deluge::project::DocCableDepth& lane : derivedDepths_) {
		if (lane.depth == id) {
			return &lane.amount;
		}
	}
	return nullptr;
}

bool PatchCableSet::isSourcePatchedToSomething(PatchSource s) {
	const uint32_t sourcesPatchedToSomething =
	    sourcesPatchedToAnything(deluge::instruments::classic::audio::matrix::Scope::Voice)
	    | sourcesPatchedToAnything(deluge::instruments::classic::audio::matrix::Scope::Sound);
	return sourcesPatchedToSomething & (1 << util::to_underlying(s));
}

// To be called when setupPatching() hasn't been called yet
bool PatchCableSet::isSourcePatchedToSomethingManuallyCheckCables(PatchSource s) {
	for (int32_t c = 0; c < numPatchCables; c++) {
		if (patchCables[c].from == s) {
			return true;
		}
	}

	return false;
}

bool PatchCableSet::doesParamHaveSomethingPatchedToIt(int32_t p) {
	return getDestinationForParam(p);
}

void PatchCableSet::swapCables(int32_t c1, int32_t c2) {
	char temp[sizeof(PatchCable)];

	memcpy(&temp, &patchCables[c1], sizeof(PatchCable));
	memcpy(&patchCables[c1], &patchCables[c2], sizeof(PatchCable));
	memcpy(&patchCables[c2], &temp, sizeof(PatchCable));
}

const deluge::instruments::classic::audio::matrix::RoutedDestination* PatchCableSet::getDestinationForParam(int32_t p) {
	const deluge::instruments::classic::audio::matrix::RoutedDestination* destinations =
	    (compiled_ != nullptr)
	        ? compiled_->destinations(deluge::instruments::classic::audio::matrix::scope_at(static_cast<uint8_t>(p)))
	        : nullptr;
	if (destinations == nullptr) {
		return nullptr;
	}

	const deluge::instruments::classic::patch::CableTarget target =
	    deluge::instruments::classic::patch::CableTarget::param(static_cast<uint8_t>(p));

	// TODO: don't just linear search. But then, there won't be more than like 4 Destinations usually....
	for (const deluge::instruments::classic::audio::matrix::RoutedDestination* destination = destinations;
	     destination->sources; destination++) {
		if (destination->target == target) {
			return destination;
		}
	}
	return nullptr;
}

void PatchCableSet::setupPatching(Sound& sound, ParamManager& paramManager) {
	// The compile starts from the list's order, never the last compile's; the render sees neither half alone.
	AudioExcludedSection section;
	if (!deluge::memory::onRenderTier()) {
		// The render re-patches only for a value crossing silence, which leaves the list as it is: it compiles from
		// the records it has
		compiling_ = true;
		(void)rebuildFromList();
		compiling_ = false;
	}
	const auto usable = deluge::instruments::classic::audio::matrix::usability_of(
	    records_.records(), [&](PatchSource s, deluge::instruments::classic::patch::CableTarget target) {
		    // A leftover range placeholder classifies as a global param, past the end of the global params.
		    if (target == deluge::instruments::classic::patch::CableTarget::param(params::PLACEHOLDER_RANGE)) {
			    return false;
		    }
		    return sound.maySourcePatchToParam(s, target.param_index(), &paramManager) == PatchCableAcceptance::ALLOWED;
	    });
	setupPatching(*paramManager.getPatchCableSetSummary(), usable);
}

#ifdef DELUGE_HOST
namespace {
uint32_t g_patchingCompiles = 0;
} // namespace

uint32_t PatchCableSet::patchingCompiles() {
	return g_patchingCompiles;
}
#endif

void PatchCableSet::markListChanged(uint8_t param) {
	listChanged_ = true;
	changedParams_.set(param);
	deluge::modulation::markLanesChanged(*this);
}

void PatchCableSet::recalculateFollowed(Sound& sound, ParamManager& paramManager,
                                        const std::bitset<kNumParamsForPatching>& params) {
	for (size_t p = 0; p < params.size(); p++) {
		if (params.test(p)) {
			sound.recalculatePatchingToParam(static_cast<uint8_t>(p), &paramManager);
		}
	}
}

std::bitset<kNumParamsForPatching> PatchCableSet::followList(Sound& sound, ParamManager& paramManager) {
	const std::bitset<kNumParamsForPatching> params = changedParams_;
	listChanged_ = false;
	changedParams_.reset();
	setupPatching(sound, paramManager);
	return params;
}

void PatchCableSet::setupPatching(ParamCollectionSummary& summary, std::bitset<kMaxNumPatchCables> usable) {
#ifdef DELUGE_HOST
	g_patchingCompiles++;
#endif
	// The render walks the cables by the Destinations' runs: reordering the one and rebuilding the other must not
	// interleave with it.
	AudioExcludedSection section;
	deluge::noteStructuralEdit(deluge::StructuralContainer::PATCH_CABLES);

	// The compile is the main thread's alone, and never nests.
	static deluge::instruments::classic::audio::matrix::RoutingBuild build;
	build = deluge::instruments::classic::audio::matrix::compile_routing(records_.records(), usable);
	if (compiled_ == nullptr || !compiled_->routes_as(build, numPatchCables)) {
		// A new routing, which the set's snapshot takes at the next publish; one that routes the same is kept, so a
		// recompile that changes nothing republishes nothing
		dropRouting();
		// Without the routing the cables cannot play, so none are installed
		const deluge::modulation::CompiledRouting* compiled =
		    deluge::modulation::CompiledRouting::make(build, numPatchCables);
		if (compiled == nullptr) {
			return;
		}
		compiled_ = compiled;
		deluge::modulation::markLanesChanged(*this);
	}
	permuteCables(std::span{build.order}.first(build.num_cables));
	numUsablePatchCables = build.num_usable;

	// The cables have moved, so which are automated is found again.
	summary.resetAutomationRecord(kNumUnsignedIntegersToRepPatchCables - 1);
	const bool render = deluge::memory::onRenderTier();
	for (int32_t c = 0; c < numUsablePatchCables; c++) {
		// The render reads the published lane, keyed by the cable's source and destination
		const int32_t key = getParamId(patchCables[c].destination, patchCables[c].from);
		const bool automated = render ? patchCables[c].param.isAutomated(playedLane(key))
		                              : patchCables[c].param.isAutomated(*docForParam(c));
		if (automated) {
			flagCable(summary.whichParamsAreAutomated, c);
		}
	}
}

// Searches unusable ones too
bool PatchCableSet::doesDestinationDescriptorHaveAnyCables(
    deluge::instruments::classic::patch::CableTarget destination) {
	for (int32_t c = 0; c < numPatchCables; c++) {
		if (patchCables[c].destination == destination) {
			return true;
		}
	}
	return false;
}

bool PatchCableSet::isSourcePatchedToDestinationDescriptorVolumeInspecific(
    PatchSource s, deluge::instruments::classic::patch::CableTarget destination) {
	if (destination.param_index() == params::GLOBAL_VOLUME_POST_FX) {

		if (getPatchCableIndex(s, destination) != 255) {
			return true;
		}

		destination = destination.with_param(params::GLOBAL_VOLUME_POST_REVERB_SEND);

		if (getPatchCableIndex(s, destination) != 255) {
			return true;
		}

		destination = destination.with_param(params::LOCAL_VOLUME);

		return (getPatchCableIndex(s, destination) != 255);
	}
	else {
		return (getPatchCableIndex(s, destination) != 255);
	}
}

bool PatchCableSet::isAnySourcePatchedToParamVolumeInspecific(
    deluge::instruments::classic::patch::CableTarget destination) {

	if (destination.param_index() == params::GLOBAL_VOLUME_POST_FX) {

		if (doesDestinationDescriptorHaveAnyCables(destination)) {
			return true;
		}

		destination = destination.with_param(params::GLOBAL_VOLUME_POST_REVERB_SEND);

		if (doesDestinationDescriptorHaveAnyCables(destination)) {
			return true;
		}

		destination = destination.with_param(params::LOCAL_VOLUME);

		return (doesDestinationDescriptorHaveAnyCables(destination));
	}
	else {
		return (doesDestinationDescriptorHaveAnyCables(destination));
	}
}

uint8_t PatchCableSet::getPatchCableIndex(PatchSource from,
                                          deluge::instruments::classic::patch::CableTarget destination) const {
	for (int32_t c = 0; c < numPatchCables; c++) {
		if (patchCables[c].from == from && patchCables[c].destination == destination) {
			return c;
		}
	}
	return 255;
}

void PatchCableSet::deletePatchCable(Sound& sound, ParamManager& paramManager, uint8_t c) {
	if (c >= numPatchCables) {
		return;
	}
	// Its automation goes with it, and there is nothing to record: the cable is gone. The list loses it in place;
	// the set is rebuilt from the list and compiled.
	eraseLane(patchCables[c].from, patchCables[c].destination);
	if (const auto entry = listEntry(patchCables[c].from, patchCables[c].destination); entry != cables().end()) {
		const EditGuard guard{ModelEdit::ParamStore};
		cables().erase(entry);
	}
	setupPatching(sound, paramManager);
}

void PatchCableSet::removeAllPatchingToParam(ModelStackWithParamCollection* modelStack, uint8_t p) {
	for (int32_t c = 0; c < numPatchCables; c++) {
		// The cables to the depths of p's cables go too.
		if (patchCables[c].destination.param_index() == p) {
			deletePatchCable(deluge::model::sound_of(modelStack->owner), *modelStack->paramManager, c);
		}
	}
}

#define FOR_EACH_FLAGGED_PARAM(whichParams)                                                                            \
	for (int32_t i = kNumUnsignedIntegersToRepPatchCables - 1; i >= 0; i--) {                                          \
		uint32_t whichParamsHere = whichParams[i];                                                                     \
		while (whichParamsHere) {                                                                                      \
			int32_t whichBit = 31 - std::countl_zero(whichParamsHere);                                                 \
			whichParamsHere &= ~((uint32_t)1 << whichBit);                                                             \
			int32_t c = whichBit + (i << 5);

#define FOR_EACH_PARAM_END                                                                                             \
	}                                                                                                                  \
	}

void PatchCableSet::setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)

	AutoParam* param = &patchCables[c].param;
	int32_t paramId = getParamId(patchCables[c].destination, patchCables[c].from);
	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(paramId, param);

	param->setPlayPos(pos, modelStackWithAutoParam, reversed);

	FOR_EACH_PARAM_END

	ParamCollection::setPlayPos(pos, modelStack, reversed);
}

void PatchCableSet::grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)

	AutoParam* param = &patchCables[c].param;
	int32_t paramId = getParamId(patchCables[c].destination, patchCables[c].from);
	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(paramId, param);
	// What played before the grab
	param->grabValueFromPos(pos, modelStackWithAutoParam, deluge::players::shownValue(*modelStackWithAutoParam));

	FOR_EACH_PARAM_END
}

bool PatchCableSet::isDormant(const deluge::project::DocCableDepth& lane) const {
	if (lane.amount.nodes().empty()) {
		return false;
	}
	// A usable cable's lane is the loop's; one past them (a controller of a route the clip lacks) plays nothing
	return std::ranges::none_of(std::span{patchCables, static_cast<std::size_t>(numUsablePatchCables)},
	                            [&](const PatchCable& cable) {
		                            return deluge::bridge::cable_depth(cable.from, cable.destination) == lane.depth;
	                            });
}

template <class Visit>
void PatchCableSet::forEachDormantDepth(Visit&& visit) {
	const EditGuard guard{ModelEdit::ParamStore};
	for (deluge::project::DocCableDepth& lane : depths()) {
		if (isDormant(lane)) {
			visit(lane.amount);
		}
	}
}

bool PatchCableSet::holdsDormantAutomation() const {
	return std::ranges::any_of(depths(), [&](const deluge::project::DocCableDepth& lane) { return isDormant(lane); });
}

void PatchCableSet::generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
                                    bool shouldPingpong) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)

	patchCables[c].param.generateRepeats(*docForParam(c), oldLength, newLength, shouldPingpong);

	FOR_EACH_PARAM_END

	forEachDormantDepth([&](deluge::project::DocAutoParam& lane) {
		deluge::project::generateRepeats(lane, oldLength, newLength, shouldPingpong);
	});
}

void PatchCableSet::trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack, bool maySetupPatching) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once

	bool anyStoppedBeingAutomated = false;

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)

	int32_t paramId = getParamId(patchCables[c].destination, patchCables[c].from);
	AutoParam* param = &patchCables[c].param;

	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(paramId, param);
	param->trimToLength(newLength, modelStackWithAutoParam);

	if (!param->isAutomated(*docForParam(c))) {
		anyStoppedBeingAutomated = true;
		unflagCable(modelStack->summary->whichParamsAreAutomated, c);
	}

	FOR_EACH_PARAM_END

	if (maySetupPatching && anyStoppedBeingAutomated) {
		// Some cables stopped being automated: refresh which are.
		setupPatching(deluge::model::sound_of(modelStack->owner), *modelStack->paramManager);
	}

	scheduleNow();
}

void PatchCableSet::shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount,
                                      int32_t effectiveLength) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once
	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)
	patchCables[c].param.shiftHorizontally(*docForParam(c), amount, effectiveLength);
	FOR_EACH_PARAM_END
	forEachDormantDepth([&](deluge::project::DocAutoParam& lane) {
		deluge::project::shiftHorizontally(lane, amount, effectiveLength);
	});
}

// Might return a ModelStack with NULL autoParam - check for that!
AutoParam* PatchCableSet::findAutoParam(int32_t paramId) {
	PatchSource s;
	deluge::instruments::classic::patch::CableTarget paramDescriptor;
	dissectParamId(paramId, &paramDescriptor, &s);
	const uint8_t index = getPatchCableIndex(s, paramDescriptor);
	return index == 255 ? nullptr : &patchCables[index].param;
}

ModelStackWithAutoParam* PatchCableSet::getAutoParamFromId(ModelStackWithParamId* modelStack, bool allowCreation) {
	PatchSource s;
	deluge::instruments::classic::patch::CableTarget paramDescriptor;
	dissectParamId(modelStack->paramId, &paramDescriptor, &s);
	uint8_t index = getPatchCableIndex(s, paramDescriptor);
	if (index == 255 && allowCreation && listChanged_) {
		// A cable an edit earlier in the job added to the list: the set takes it now, the compile waits for the publish
		(void)rebuildFromList();
		index = getPatchCableIndex(s, paramDescriptor);
	}
	if (index == 255 && allowCreation) {
		// A write to a missing cable's depth adds the cable to the model first (decision 4: a thin forward to the model
		// edit), recorded in the open Action so one undo takes back the write and the cable together. The set takes
		// it from the list at once so the depth exists; the compile waits for the publish.
		const deluge::instruments::classic::patch::CableTarget target{paramDescriptor.word};
		// Resolved before the list is touched: a sound in a song whose owner has no address gets no cable, rather
		// than one no undo would take back.
		const std::optional<deluge::project::ParamAddress> owner =
		    modelStack->song != nullptr ? deluge::edits::ownerAddressFor(*modelStack) : std::nullopt;
		if (modelStack->song != nullptr && !owner) {
			return modelStack->addAutoParam(nullptr);
		}
		const auto ensure = [&] {
			return deluge::edits::cables::ensure({.cables = cables(), .depths = depths()}, s, target);
		};
		if (std::optional<CableEdit> added =
		        owner ? deluge::edits::cableEditInStep(*modelStack->song, *owner,
		                                               deluge::instruments::classic::patch::CableRecord{s, target, {}},
		                                               ensure)
		              : ensure()) {
			if (owner) {
				deluge::edits::cables::mark_changed(*modelStack->song, *owner, *added);
				(void)rebuildFromList();
			}
			else {
				// A sound in no song (a preview) has no publish to follow at: it compiles now
				setupPatching(deluge::model::sound_of(modelStack->owner), *modelStack->paramManager);
			}
			index = getPatchCableIndex(s, paramDescriptor);
		}
	}
	return modelStack->addAutoParam(index == 255 ? nullptr : &patchCables[index].param);
}

PatchCableSet::PatchCableSet(PatchCableSet const& other)
    : ParamCollection(other), numUsablePatchCables(other.numUsablePatchCables), numPatchCables(other.numPatchCables) {

	// This set's own cable storage, sized to fit. Nothing renders a set under construction, so no exclusion.
	if (numPatchCables != 0) {
		patchCables = static_cast<PatchCable*>(
		    deluge::memory::alloc_fast(sizeof(PatchCable) * numPatchCables, alignof(PatchCable)));
		if (patchCables == nullptr) {
			throw deluge::exception::BAD_ALLOC;
		}
	}

	// Real-copy every cable (deep-copies each cable's AutoParam nodes — may throw), the unusable ones too: a copy holds
	// the source's whole list, so a cable its sound can't use now comes back when it can. A throw destroys what was
	// built, as the destructor won't run for a constructor that throws.
	int32_t built = 0;
	try {
		for (; built < numPatchCables; built++) {
			new (&patchCables[built]) PatchCable(other.patchCables[built]);
		}
		// The clone owns a copy of its cables' lanes, whichever table `other` reads them from.
		for (int32_t c = 0; c < numPatchCables; c++) {
			const deluge::plugin::ParamId id =
			    deluge::bridge::cable_depth(patchCables[c].from, patchCables[c].destination);
			for (const deluge::project::DocCableDepth& lane : other.depthStore()) {
				if (lane.depth == id) {
					ownDepths_.push_back(lane);
				}
			}
		}
		derivedDepths_ = other.derivedDepths_;
		derived_ = other.derived_;

		// The records are the source's compiled order; the list is its list, in edit order.
		records_ = other.records_;
		ownCables_ = other.cables();

		// The routing is immutable: the copy shares it. Last, so a throw has nothing more to undo.
		compiled_ = other.compiled_;
		if (compiled_ != nullptr) {
			compiled_->hold();
		}
	} catch (deluge::exception&) {
		for (int32_t c = 0; c < built; c++) {
			patchCables[c].~PatchCable();
		}
		deluge::memory::dealloc(patchCables);
		throw;
	}
}

Error PatchCableSet::clone(ParamCollection*& result, bool copyAutomation, int32_t reverseDirectionWithLength) const {
	void* mem = deluge::memory::alloc_fast(sizeof(PatchCableSet));
	if (mem == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	PatchCableSet* clone;
	try {
		clone = new (mem) PatchCableSet(*this);
	} catch (deluge::exception&) {
		delugeDealloc(mem);
		return Error::INSUFFICIENT_RAM;
	}
	if (!copyAutomation) {
		clone->stripAutomation();
	}
	else if (reverseDirectionWithLength != 0) {
		try {
			clone->flattenReverseAutomation(reverseDirectionWithLength);
		} catch (deluge::exception&) {
			clone->~PatchCableSet();
			delugeDealloc(mem);
			return Error::INSUFFICIENT_RAM;
		}
	}
	result = clone;
	return Error::NONE;
}

void PatchCableSet::stripAutomation() {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once
	for (int32_t c = 0; c < numPatchCables; c++) {
		deluge::project::DocAutoParam& lane = *docForParam(c);
		if (!lane.nodes().empty()) {
			// it keeps the depth it plays, read before its nodes go; an unusable cable plays nothing, and keeps its
			// lane's value
			const int32_t key = getParamId(patchCables[c].destination, patchCables[c].from);
			const int32_t baseline = baselineOf(key);
			const int32_t playing = c < numUsablePatchCables ? deluge::players::shownValue(*this, key)
			                                                 : deluge::project::base_value(baseline, lane);
			lane.clear_nodes();
			deluge::project::set_base(lane, baseline, playing);
		}
	}
}

void PatchCableSet::flattenReverseAutomation(int32_t reverseDirectionWithLength) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once
	for (int32_t c = 0; c < numPatchCables; c++) {
		patchCables[c].param.flattenReverse(*docForParam(c), reverseDirectionWithLength);
	}
}

void PatchCableSet::writePatchCablesToFile(Serializer& writer, bool writeAutomation) {
	if (!numPatchCables) {
		return;
	}

	// The cables in the list's order (edit order), as the save writes them.
	std::array<int32_t, kMaxNumPatchCables> walk{};
	int32_t walked = 0;
	for (const deluge::project::DocCable& cable : cables()) {
		const deluge::instruments::classic::patch::CableRecord record = recordOfDoc(cable);
		if (const uint8_t c = getPatchCableIndex(record.source, record.target); c != 255) {
			walk[walked++] = c;
		}
	}

	// Patch cables
	writer.writeArrayStart("patchCables");
	for (int32_t w = 0; w < walked; w++) {
		const int32_t c = walk[w];
		if (!patchCables[c].destination.is_param()) {
			continue; // If it's a depth-controlling cable, we'll deal with that separately, below.
		}

		writer.writeOpeningTagBeginning("patchCable", true);
		writer.writeAttribute("source", sourceToString(patchCables[c].from));
		writer.writeAttribute("destination", params::paramNameForFile(params::Kind::UnpatchedSound,
		                                                              patchCables[c].destination.param_index()));
		writer.writeAttribute("polarity", polarityToString(patchCables[c].polarity).data());
		writer.insertCommaIfNeeded();
		writer.write("\n");
		writer.printIndents();
		writer.writeTagNameAndSeperator("amount");
		writer.write("\"");
		patchCables[c].param.writeToFile(
		    *docForParam(c), baselineOfCable(c), writer, writeAutomation,
		    deluge::players::shownValue(*this, getParamId(patchCables[c].destination, patchCables[c].from)));
		writer.write("\"");

		// See if another cable(s) controls the range/depth of this cable
		deluge::instruments::classic::patch::CableTarget paramDescriptor = patchCables[c].destination;
		paramDescriptor = paramDescriptor.add_source(patchCables[c].from);
		bool anyDepthControllingCablesFound = false;
		for (int32_t v = 0; v < walked; v++) {
			const int32_t d = walk[v];
			if (patchCables[d].destination == paramDescriptor) {
				if (!anyDepthControllingCablesFound) {
					anyDepthControllingCablesFound = true;
					writer.writeOpeningTagEnd();
					writer.writeArrayStart("depthControlledBy");
				}

				writer.writeOpeningTagBeginning("patchCable", true);
				writer.writeAttribute("source", sourceToString(patchCables[d].from));
				writer.writeAttribute("polarity", polarityToString(patchCables[d].polarity).data());
				writer.insertCommaIfNeeded();
				writer.write("\n");
				writer.printIndents();
				writer.writeTagNameAndSeperator("amount");
				writer.write("\"");
				patchCables[d].param.writeToFile(
				    *docForParam(d), baselineOfCable(d), writer, writeAutomation,
				    deluge::players::shownValue(*this, getParamId(patchCables[d].destination, patchCables[d].from)));
				writer.write("\"");
				writer.closeTag(true);
			}
		}

		if (anyDepthControllingCablesFound) {
			writer.writeArrayEnding("depthControlledBy");
			writer.writeClosingTag("patchCable", true, true);
		}
		else {
			writer.closeTag(true);
		}
	}
	writer.writeArrayEnding("patchCables");
}

int32_t PatchCableSet::getParamId(deluge::instruments::classic::patch::CableTarget destination, PatchSource s) {
	destination = destination.add_source(s);
	return destination.word;
}

void PatchCableSet::dissectParamId(uint32_t paramId, deluge::instruments::classic::patch::CableTarget* destination,
                                   PatchSource* s) {
	const deluge::instruments::classic::patch::CableTarget paramDescriptor{static_cast<uint32_t>(paramId)};

	*destination = paramDescriptor.modulated();
	*s = paramDescriptor.bottom_source();
}

// Watch the heck out! This might delete the PatchCable, and AutoParam, in question.
void PatchCableSet::deleteAllAutomation(ModelStackWithParamCollection* modelStack) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once
	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)

	int32_t paramId = getParamId(patchCables[c].destination, patchCables[c].from);
	AutoParam* autoParam = &patchCables[c].param;
	ModelStackWithAutoParam* modelStackWithParam = modelStack->addAutoParam(paramId, autoParam);
	autoParam->deleteAutomation(modelStackWithParam, false);

	FOR_EACH_PARAM_END

	modelStack->summary->resetAutomationRecord(kNumUnsignedIntegersToRepPatchCables - 1);
}

void PatchCableSet::grabVelocityToLevelFromMIDIInput(LearnedMIDI* midiInput) {
	if (midiInput->containsSomething() && midiInput->cable) {
		deluge::midi::Device* cable = midiInput->cable;
		if (cable->settings().velocity_to_level != 0) {

			grabVelocityToLevelFromMIDICable(*cable);
		}
	}
}

void PatchCableSet::grabVelocityToLevelFromMIDICable(deluge::midi::Device& cable) {

	PatchCable* patchCable = getPatchCableFromVelocityToLevel();
	if (!patchCable) {
		return;
	}

	const uint8_t c = static_cast<uint8_t>(patchCable - patchCables);
	patchCable->param.setBase(*docForParam(c), baselineOfCable(c), cable.settings().velocity_to_level);
}

PatchCable* PatchCableSet::getPatchCableFromVelocityToLevel() {
	deluge::instruments::classic::patch::CableTarget paramDescriptor =
	    deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_VOLUME);

	// A new cable is placed by the setupPatching() the MIDI learn's callers run after it.
	int32_t i = getPatchCableIndex(PatchSource::Velocity, paramDescriptor);
	if (i == 255 && appendDefaultCable(PatchSource::Velocity, params::LOCAL_VOLUME, 0) != nullptr) {
		i = numPatchCables - 1;
	}
	if (i == 255) {
		return nullptr;
	}
	return &patchCables[i];
}

void PatchCableSet::forEachAppendedKey(ParamCollection& other, const ParamCollectionSummary& otherSummary,
                                       deluge::base::function_ref<void(int32_t)> visit) {
	// Each cable of this set whose cable in the other set, from the same source to the same destination, is automated
	auto& otherSet = static_cast<PatchCableSet&>(other);
	for (int32_t c = 0; c < numPatchCables; c++) {
		const int32_t o = otherSet.getPatchCableIndex(patchCables[c].from, patchCables[c].destination);
		if (o != 255 && (otherSummary.whichParamsAreAutomated[o >> 5] & (1u << (o & 31))) != 0) {
			visit(getParamId(patchCables[c].destination, patchCables[c].from));
		}
	}
}

deluge::modulation::CableStructure PatchCableSet::cableStructure() const {
	return {.routing = compiled_, .records = records_.records()};
}

void PatchCableSet::forEachStoredLane(
    deluge::base::function_ref<void(int32_t, const deluge::project::DocAutoParam&)> visit) {
	// Each cable's depth lane, the depth lists looked up once, so @p visit must not write them
	const std::array<const std::vector<deluge::project::DocCableDepth>*, 2> tables{&depths(), &derivedDepths_};
	for (int32_t c = 0; c < numPatchCables; c++) {
		const deluge::plugin::ParamId id = deluge::bridge::cable_depth(patchCables[c].from, patchCables[c].destination);
		for (const std::vector<deluge::project::DocCableDepth>* table : tables) {
			const auto lane = std::ranges::find(*table, id, &deluge::project::DocCableDepth::depth);
			if (lane != table->end()) {
				visit(getParamId(patchCables[c].destination, patchCables[c].from), lane->amount);
				break;
			}
		}
	}
}

void PatchCableSet::refreshAutomationFlags(ParamCollectionSummary& summary) {
	summary.resetAutomationRecord(kNumUnsignedIntegersToRepPatchCables - 1);
	for (int32_t c = 0; c < numUsablePatchCables; c++) {
		if (patchCables[c].param.isAutomated(*docForParam(c))) {
			flagCable(summary.whichParamsAreAutomated, c);
		}
	}
}

void PatchCableSet::noteCableAutomation(ParamCollectionSummary& summary, int32_t paramId, bool automatedBefore,
                                        bool automatedNow) {
	if (automatedBefore == automatedNow) {
		return;
	}
	PatchSource s;
	deluge::instruments::classic::patch::CableTarget destination;
	dissectParamId(paramId, &destination, &s);
	const int32_t c = getPatchCableIndex(s, destination);
	if (automatedNow) {
		flagCable(summary.whichParamsAreAutomated, c);
	}
	else {
		unflagCable(summary.whichParamsAreAutomated, c);
	}
}
