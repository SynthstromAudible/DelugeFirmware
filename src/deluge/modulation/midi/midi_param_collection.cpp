/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "modulation/midi/midi_param_collection.h"
#include "base/function_ref.h"
#include "definitions_cxx.hpp"
#include "io/midi/midi_engine.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/midi_cc_model.h"
#include "model/edits/param_address_for.h"
#include "model/instrument/instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_projection.h"
#include "model/project_bridge/param_serialization.h"
#include "model/project_bridge/param_store_handle.h"
#include "model/song/song.h"
#include "modulation/automation/working_copies.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_vector.h"
#include "modulation/params/lane_publication.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/binding.h"
#include "processing/players/playing_value.h"
#include "processing/players/unplayed_reactions.h"
#include "project/edit_guard.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "storage/storage_manager.h"
#include "util/exceptions.h"
import std.compat;
#include <cstddef>

using deluge::project::EditGuard;
using deluge::project::ModelEdit;

MIDIParamCollection::MIDIParamCollection(ParamCollectionSummary* summary)
    : ParamCollection(sizeof(MIDIParamCollection), summary) {

	// Just to indicate there could be some automation, cos we don't actually use this variable properly.
	// TODO: at least make this go to 0 when no MIDIParams present.
	summary->whichParamsAreAutomated[0] = 1;
}

// domStore_ / treeMidi_ are intentionally left empty: a cloned collection starts unbound (owns its nodes) until
// separately bound.
MIDIParamCollection::MIDIParamCollection(MIDIParamCollection const& other)
    : ParamCollection(other), params(other.params), unsentSinceLoad_(other.unsentSinceLoad_) {
	// If `other` reads its live nodes from an external tree store, its inline nodes_ is stale (edits went to the
	// tree). Copy the current tree nodes so this clone starts self-owned with correct automation, as
	// PatchCableSet's copy-ctor does.
	if (other.readList() != nullptr) {
		for (MIDIParam& midiParam : params) {
			if (const deluge::project::DocAutoParam* live = other.readDomMidiNodes(midiParam.cc)) {
				midiParam.nodes_ = *live;
			}
		}
	}
}

MIDIParamCollection::~MIDIParamCollection() {
	deleteAllParams(NULL, false);
}

// The MIDIParamVector is ordered by CC and reorders/relocates on insert, so an owner store resolved by index cannot
// stay in sync (a bound param would resolve to the wrong slot after a CC is learned). Each CC's nodes therefore
// live inline in its MIDIParam's nodes_, which rides with the param through the vector's moves. Binding to a shared
// positional store is a no-op for this collection; owner-resolution returns the inline store.
void MIDIParamCollection::bindDomStore() {
}

deluge::project::DocParamSet* MIDIParamCollection::domStore() {
	return nullptr; // never bound to a shared store (see bindDomStore)
}

deluge::project::DocAutoParam* MIDIParamCollection::docForParam(int32_t i) {
	deluge::modulation::markLanesChanged(*this);
	// When bound to the clip's project-tree CC store, resolve this CC's nodes from the tree entry matching its cc,
	// so save and runtime edits share the persistent store (the inline nodes_ is then unused). Unbound, the CC owns
	// its store inline and rides with the MIDIParam through the vector's reorders.
	if (readList() != nullptr) {
		// The collection follows the list, so a CC it holds is listed; one that is not (a list changed by a model edit
		// the collection has not followed yet) reads its inline lane until it follows, and is never made here.
		if (deluge::project::DocMidiParam* entry = findDomMidi(params[i].cc)) {
			return &entry->param;
		}
	}
	return &params[i].nodes_;
}

const deluge::project::DocMidiParam* MIDIParamCollection::readDomMidi(uint8_t cc) const {
	const std::vector<deluge::project::DocMidiParam>* const list = readList();
	if (list == nullptr) {
		return nullptr;
	}
	const auto found = std::ranges::find(*list, cc, &deluge::project::DocMidiParam::cc);
	return found != list->end() ? &*found : nullptr;
}

deluge::project::DocMidiParam* MIDIParamCollection::findDomMidi(uint8_t cc) {
	if (readDomMidi(cc) == nullptr) {
		return nullptr; // never takes a list to write for a CC it lacks
	}
	for (deluge::project::DocMidiParam& entry : *boundList()) {
		if (entry.cc == cc) {
			return &entry;
		}
	}
	return nullptr;
}

void MIDIParamCollection::takeListAdditions() {
	const std::vector<deluge::project::DocMidiParam>* const list = readList();
	if (list == nullptr) {
		return;
	}
	const std::size_t lanesBefore = params.size();
	for (const deluge::project::DocMidiParam& entry : *list) {
		(void)params.getOrCreateParamFromCC(entry.cc, 0);
	}
	if (params.size() != lanesBefore) {
		deluge::modulation::markLanesChanged(*this);
		if (binding() != nullptr) {
			binding()->keys_changed(*this); // a lane made while a player plays the set: it plays it from now
		}
	}
}

void MIDIParamCollection::withdrawPresetValues(std::span<const std::pair<uint8_t, int32_t>> given) {
	std::vector<deluge::project::DocMidiParam>* const list = boundList();
	if (list == nullptr || given.empty()) {
		return;
	}
	{
		const EditGuard guard{ModelEdit::ParamStore};
		for (const auto& [cc, value] : given) {
			const auto at = std::ranges::lower_bound(*list, cc, {}, &deluge::project::DocMidiParam::cc);
			if (at != list->end() && at->cc == cc && at->param.nodes().empty()
			    && int64_t{baselineOf(cc)} + at->param.clip_offset == value) {
				list->erase(at);
			}
		}
	}
	followList();
}

void MIDIParamCollection::followList() {
	if (readList() == nullptr) {
		return;
	}
	bool removed = false;
	for (int32_t i = static_cast<int32_t>(params.size()) - 1; i >= 0; i--) {
		if (readDomMidi(params[i].cc) == nullptr) {
			params.deleteAtKey(params[i].cc);
			removed = true;
		}
	}
	if (removed) {
		deluge::modulation::markLanesChanged(*this);
		if (binding() != nullptr) {
			binding()->keys_changed(*this); // a lane gone while a player plays the set
		}
	}
	takeListAdditions();
}

void MIDIParamCollection::bindTreeMidi(const deluge::bridge::ParamStoreHandle& store) {
	const EditGuard guard{ModelEdit::ParamStore};
	treeMidi_.emplace(store);
	deluge::modulation::markLanesChanged(*this);
}

deluge::project::DocAutoParam* MIDIParamCollection::findDomMidiNodes(uint8_t cc) {
	deluge::project::DocMidiParam* const entry = findDomMidi(cc);
	return entry != nullptr ? &entry->param : nullptr;
}

const deluge::project::DocAutoParam* MIDIParamCollection::readDomMidiNodes(uint8_t cc) const {
	const deluge::project::DocMidiParam* const entry = readDomMidi(cc);
	return entry != nullptr ? &entry->param : nullptr;
}

deluge::project::DocAutoParam* MIDIParamCollection::docParamForId(int32_t paramId) {
	int32_t i = params.firstAtOrAfter(paramId); // paramId == CC; the vector is ordered by CC
	if (i < std::ssize(params) && params[i].cc == paramId) {
		return docForParam(i);
	}
	return nullptr;
}

deluge::project::DocAutoParam* MIDIParamCollection::findDocParamForKey(int32_t paramId) {
	int32_t i = params.firstAtOrAfter(paramId);
	if (i >= std::ssize(params) || params[i].cc != paramId) {
		return nullptr;
	}
	return (readList() != nullptr) ? findDomMidiNodes(params[i].cc) : &params[i].nodes_;
}

const deluge::project::DocAutoParam* MIDIParamCollection::readDocParamForKey(int32_t paramId) const {
	const int32_t i = params.firstAtOrAfter(paramId);
	if (i >= std::ssize(params) || params[i].cc != paramId) {
		return nullptr;
	}
	return (readList() != nullptr) ? readDomMidiNodes(params[i].cc) : &params[i].nodes_;
}

void MIDIParamCollection::deleteAllParams(Action* action, bool deleteStorageToo) {
	if (action) {
		for (int32_t i = 0; i < std::ssize(params); i++) {
			params[i].param.deleteAutomationBasicForSetup(*docForParam(i));
		}
	}
	params.clear(); // Destructs the params (the deleteStorageToo distinction is moot now this does both)
}

Error MIDIParamCollection::clone(ParamCollection*& result, bool copyAutomation,
                                 int32_t reverseDirectionWithLength) const {
	// params is a value member (MIDIParamVector), so the copy ctor deep-copies it (and each embedded AutoParam);
	// no pointer re-pointing is needed.
	void* mem = deluge::memory::alloc_fast(sizeof(MIDIParamCollection));
	if (mem == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	MIDIParamCollection* clone;
	try {
		clone = new (mem) MIDIParamCollection(*this);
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
			clone->~MIDIParamCollection();
			delugeDealloc(mem);
			return Error::INSUFFICIENT_RAM;
		}
	}
	result = clone;
	return Error::NONE;
}

// Every automation op below resolves the CC's node store via docForParam(i): the bound tree entry when bound
// (where doc()/playback also read/write), the inline nodes_ otherwise. Reading nodes_ directly would operate on the
// stale inline store once the collection is bound, diverging from the live tree.
void MIDIParamCollection::stripAutomation() {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once
	for (int32_t i = 0; i < std::ssize(params); i++) {
		deluge::project::DocAutoParam& lane = *docForParam(i);
		if (!lane.nodes().empty()) {
			const int32_t playing = deluge::players::shownValue(*this, params[i].cc); // the value it plays, read first
			lane.clear_nodes();
			deluge::project::set_base(lane, baselineOf(params[i].cc), playing);
		}
	}
}

void MIDIParamCollection::flattenReverseAutomation(int32_t reverseDirectionWithLength) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once
	for (int32_t i = 0; i < std::ssize(params); i++) {
		params[i].param.flattenReverse(*docForParam(i), reverseDirectionWithLength);
	}
}

void MIDIParamCollection::setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) {

	// Bend param is the only one which is actually gonna maybe want to set up some interpolation -
	// but for the other ones we still need to initialize them and crucially make sure automation overriding is
	// switched off
	for (MIDIParam& midiParam : params) {
		AutoParam* param = &midiParam.param;
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(midiParam.cc, param);

		param->setPlayPos(pos, modelStackWithAutoParam, reversed);
	}
	// A start that cannot send them leaves them for the next
	if (unsentSinceLoad_ && modelStack->timelineCounterIsSet()
	    && sendAutomatedValues(*static_cast<Clip*>(modelStack->getTimelineCounter()), *modelStack->song)) {
		unsentSinceLoad_ = false;
	}

	ParamCollection::setPlayPos(pos, modelStack, reversed);
}

bool MIDIParamCollection::sendAutomatedValues(Clip& clip, Song& song) {
	if (clip.output == nullptr || clip.output->type != OutputType::MIDI_OUT || !clip.isActiveOnOutput()
	    || !song.isOutputActiveInArrangement(clip.output)) {
		return false;
	}
	auto& instrument = *static_cast<MIDIInstrument*>(clip.output);
	bool sent = false;
	// A song swapped in at a launch event starts on the render, which reads the lanes published to it.
	const bool onRender = deluge::memory::onRenderTier();
	for (int32_t i = 0; i < std::ssize(params); i++) {
		AutoParam& param = params[i].param;
		if (onRender ? param.isAutomated(playedLane(params[i].cc)) : param.isAutomated(*docForParam(i))) {
			instrument.sendCcValue(params[i].cc, deluge::players::shownValue(*this, params[i].cc));
			sent = true;
		}
	}
	return sent;
}

void MIDIParamCollection::generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength,
                                          uint32_t newLength, bool shouldPingpong) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once
	for (int32_t i = 0; i < std::ssize(params); i++) {
		params[i].param.generateRepeats(*docForParam(i), oldLength, newLength, shouldPingpong);
	}
}

void MIDIParamCollection::trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack,
                                       bool maySetupPatching) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once
	for (MIDIParam& midiParam : params) {
		AutoParam* param = &midiParam.param;
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(midiParam.cc, param);

		param->trimToLength(newLength, modelStackWithAutoParam);
	}
}

void MIDIParamCollection::shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount,
                                            int32_t effectiveLength) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once
	for (int32_t i = 0; i < std::ssize(params); i++) {
		params[i].param.shiftHorizontally(*docForParam(i), amount, effectiveLength);
	}
}

void MIDIParamCollection::deleteAllAutomation(ModelStackWithParamCollection* modelStack) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once

	for (int32_t i = 0; i < std::ssize(params); i++) {
		if (params[i].param.isAutomated(*docForParam(i))) {
			ModelStackWithAutoParam* modelStackWithParam = modelStack->addAutoParam(params[i].cc, &params[i].param);
			params[i].param.deleteAutomation(modelStackWithParam, false);
		}
	}
}

AutoParam* MIDIParamCollection::findAutoParam(int32_t paramId) {
	MIDIParam* midiParam = params.getParamFromCC(paramId);
	return midiParam != nullptr ? &midiParam->param : nullptr;
}

AutoParam* MIDIParamCollection::laneForCC(int32_t cc, bool allowCreation) {
	const std::size_t lanesBefore = params.size();
	MIDIParam* midiParam = params.getOrCreateParamFromCC(cc, 0, allowCreation);
	if (params.size() != lanesBefore && binding() != nullptr) {
		binding()->keys_changed(*this); // a lane made while a player plays the set: it plays it from now
	}
	return midiParam != nullptr ? &midiParam->param : nullptr;
}

ModelStackWithAutoParam* MIDIParamCollection::getAutoParamFromId(ModelStackWithParamId* modelStack,
                                                                 bool allowCreation) {
	const int32_t cc = modelStack->paramId;
	if (!allowCreation || modelStack->song == nullptr || findAutoParam(cc) != nullptr || cc < 0
	    || cc >= static_cast<int32_t>(kMaxNumMIDIParams)) {
		// A collection in no song (a clipboard's) makes its own lane, as it has no model list to add to
		return modelStack->addAutoParam(laneForCC(cc, allowCreation));
	}
	// A thin forward to the model edit (decision 5): the CC joins the clip's list, recorded in the open Action, and
	// this collection takes it at once. Resolved before the list is touched: a clip in a song whose owner has no
	// address gets no CC, rather than one no undo would take back.
	const std::optional<deluge::project::ParamAddress> owner = deluge::edits::ownerAddressFor(*modelStack);
	if (owner) {
		(void)deluge::edits::midi_ccs::ensure(*modelStack->song, *owner, static_cast<uint8_t>(cc));
	}
	return modelStack->addAutoParam(findAutoParam(cc));
}

int32_t MIDIParamCollection::autoparamValueToCC(int32_t newValue) {
	int32_t rShift = 25;
	int32_t roundingAmountToAdd = 1 << (rShift - 1);
	int32_t maxValue = 2147483647 - roundingAmountToAdd;

	if (newValue > maxValue) {
		newValue = maxValue;
	}
	return (newValue + roundingAmountToAdd) >> rShift;
}

void MIDIParamCollection::grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) {
	for (int32_t i = 0; i < std::ssize(params); i++) {

		AutoParam* param = &params[i].param;

		// With MIDI, we only want to send these out if the param is actually automated and the value is
		// actually different
		if (param->isAutomated(playedLane(params[i].cc))) {

			ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(params[i].cc, param);
			// What played before the grab
			param->grabValueFromPos(pos, modelStackWithAutoParam,
			                        deluge::players::shownValue(*modelStackWithAutoParam));
		}
	}
}

void MIDIParamCollection::writeToFile(Serializer& writer) {
	// Serialize from the value DOM (deluge::project). toDocMidiParams reads each CC's live nodes via docForParam (the
	// bound tree entry when bound).
	deluge::bridge::serializeMidiParams(
	    deluge::bridge::toDocMidiParams(*this, writer.writesLayers() ? deluge::bridge::CopyFrame::KEPT
		                                                             : deluge::bridge::CopyFrame::UNOWNED),
	    writer, true);
}

/*
    for (int32_t i = 0; i < params.getNumElements(); i++) {
        MIDIParam* midiParam = params.getElement(i);

    }
*/

void MIDIParamCollection::forEachAppendedKey(ParamCollection& other, const ParamCollectionSummary& /*otherSummary*/,
                                             deluge::base::function_ref<void(int32_t)> visit) {
	// Each CC of this collection the other collection has a lane for
	auto& otherCollection = static_cast<MIDIParamCollection&>(other);
	for (const MIDIParam& param : params) {
		if (otherCollection.readDocParamForKey(param.cc) != nullptr) {
			visit(param.cc);
		}
	}
}

void MIDIParamCollection::forEachStoredLane(
    deluge::base::function_ref<void(int32_t, const deluge::project::DocAutoParam&)> visit) {
	// The CC list resolved once, so @p visit must not write it
	const std::vector<deluge::project::DocMidiParam>* const list = readList();
	for (int32_t i = 0; i < std::ssize(params); i++) {
		const int32_t cc = params[i].cc;
		const deluge::project::DocAutoParam* lane = &params[i].nodes_;
		if (list != nullptr) {
			const auto found = std::ranges::find(*list, cc, &deluge::project::DocMidiParam::cc);
			lane = found != list->end() ? &found->param : nullptr;
		}
		if (lane != nullptr) {
			visit(cc, *lane);
		}
	}
}
