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

#include "modulation/params/param_set.h"
#include "deluge/model/settings/runtime_feature_settings.h"
#include "gui/views/automation_view.h"
#include "gui/views/view.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/fx/song_stutter.h"
#include "model/instrument/expression_receiver.h"
#include "model/instrument/instrument.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_projection.h"
#include "model/project_bridge/param_serialization.h"
#include "model/song/song.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "plugin/types/param.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/player_block.h"
#include "processing/players/player_commands.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound.h"
#include "project/edit_guard.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include "util/exceptions.h"
#include "util/functions.h"
#include <bit>
#include <new>

namespace params = deluge::modulation::params;

namespace {
deluge::plugin::MappingKind knobMapping(ParamSet& set, ModelStackWithAutoParam const* modelStack) {
	const deluge::plugin::ParamInfo* info =
	    modelStack != nullptr ? params::paramInfoFor(set.getParamKind(), modelStack->paramId) : nullptr;
	return info != nullptr ? info->mapping : deluge::plugin::MappingKind::STANDARD;
}
} // namespace

int32_t ParamSet::paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack) {
	return deluge::plugin::to_knob(knobMapping(*this, modelStack), paramValue);
}

int32_t ParamSet::knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack) {
	return deluge::plugin::from_knob(knobMapping(*this, modelStack), knobPos);
}

void setParamsToDefaults(ParamSet& set, params::Kind kind, std::initializer_list<int32_t> paramIds) {
	for (int32_t p : paramIds) {
		set.params[p].setBase(*set.docForParam(p), params::paramInfoFor(kind, p)->default_value);
	}
}

ParamSet::ParamSet(int32_t newObjectSize, ParamCollectionSummary* summary)
    : ParamCollection(newObjectSize, summary), numParams_(0), params(nullptr), topUintToRepParams(1) {
}

// A cloned set that was bound gets its OWN deep copy of the DOM store, so it carries the source's
// automation without any AutoParam holding a cross-set pointer (the params' element-wise copy carries only their
// empty inline ownDoc_; the nodes live in the store). No aliasing: the clone owns an independent DocParamSet.
// An unbound source clones unbound (domStoreRef_ null via the default member init) and the params' ownDoc_ carry
// the nodes. The subclass copy-ctors re-point `params` at their own array.
ParamSet::ParamSet(ParamSet const& other)
    : ParamCollection(other), numParams_(other.numParams_), params(other.params),
      topUintToRepParams(other.topUintToRepParams) {
	if (other.domStoreRef_ != nullptr) {
		domStore_ = std::make_unique<deluge::project::DocParamSet>(*other.domStoreRef_);
		domStoreRef_ = domStore_.get();
	}
}

// Out-of-line so the unique_ptr<DocParamSet> member is destroyed where DocParamSet is complete.
ParamSet::~ParamSet() = default;

void ParamSet::bindDomStore() {
	// Binding is just "ensure a store exists": docForParam lazily creates + binds the set's own store
	// (deserialize and edits land in the store directly).
	if (domStoreRef_ == nullptr && numParams_ > 0) {
		(void)docForParam(0);
	}
}

void ParamSet::bindDomStoreExternal(deluge::project::DocParamSet* ext) {
	// The render resolves this set's lanes through domStoreRef_: it sees the old store or the external one, never
	// neither. A lazily-created own store is freed when this returns: after the section, or inside a caller's.
	std::unique_ptr<deluge::project::DocParamSet> dropped;
	deluge::project::EditGuard guard{deluge::project::ModelEdit::PARAM_STORE};
	dropped = std::move(domStore_);
	domStoreRef_ = ext; // owner-resolution points at the externally-owned store (not ours to free)
	deluge::modulation::markLanesChanged(*this);
}

void ParamSet::ownExternalStore() {
	if (domStoreRef_ == nullptr || domStoreRef_ == domStore_.get()) {
		return;
	}
	auto own = std::make_unique<deluge::project::DocParamSet>(*domStoreRef_);
	// The render resolves this set's lanes through domStoreRef_: it sees the old store or the copy, never neither.
	deluge::project::EditGuard guard{deluge::project::ModelEdit::PARAM_STORE};
	domStore_ = std::move(own);
	domStoreRef_ = domStore_.get();
}

deluge::project::DocParamSet* ParamSet::domStore() {
	return domStoreRef_;
}

void ParamSet::projectFromStoreAfterRead(ParamCollectionSummary* summary) {
	for (int32_t p = 0; p < getNumParams(); p++) {
		const deluge::project::DocAutoParam* lane = findDocParamForKey(p);
		if (lane == nullptr) {
			continue;
		}
		params[p].playBase(*lane);
		if (params[p].isAutomated(*lane)) {
			paramHasAutomationNow(summary, p);
		}
	}
}

deluge::project::DocAutoParam* ParamSet::docForParam(int32_t p) {
	deluge::modulation::markLanesChanged(*this);
	// A ParamSet ALWAYS resolves to a DOM store slot — never to inline AutoParam storage. If not yet bound
	// (e.g. mid-deserialize, or a fresh runtime set), lazily create this set's own store here so the first node
	// access binds it. Owner-resolution is then uniform and `AutoParam::ownDoc_` is unused by ParamSets.
	if (domStoreRef_ == nullptr) {
		auto own = std::make_unique<deluge::project::DocParamSet>();
		own->first = deluge::bridge::firstParamId(getParamKind());
		own->params.resize(numParams_);
		// The render reads an unbound set's lanes as the unheld lane, and a bound one's through domStoreRef_.
		deluge::project::EditGuard guard{deluge::project::ModelEdit::PARAM_STORE};
		domStore_ = std::move(own);
		domStoreRef_ = domStore_.get();
	}
	// The store holds its lanes in id order; p is the runtime's index
	return &domStoreRef_->params[*deluge::bridge::laneIndexOf(*domStoreRef_, getParamKind(), p)];
}

deluge::project::DocAutoParam* ParamSet::findDocParamForKey(int32_t index) {
	if (domStoreRef_ == nullptr) {
		return nullptr;
	}
	const std::optional<size_t> lane = deluge::bridge::laneIndexOf(*domStoreRef_, getParamKind(), index);
	return lane ? &domStoreRef_->params[*lane] : nullptr;
}

void ParamSet::takePlayedValuesFrom(const ParamSet& from) {
	for (int32_t p = 0; p < getNumParams(); p++) {
		params[p].setPlayed(deluge::players::shownValue(from, p));
	}
}

void ParamSet::stripAutomation() {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once
	int32_t numParams = getNumParams();
	for (int32_t p = 0; p < numParams; p++) {
		deluge::project::DocAutoParam& lane = *docForParam(p);
		if (!lane.nodes.empty()) {
			lane.nodes.clear();
			deluge::project::set_base(lane, params[p].played()); // it keeps the value it plays: its value now
		}
	}
}

void ParamSet::flattenReverseAutomation(int32_t reverseDirectionWithLength) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once
	int32_t numParams = getNumParams();
	for (int32_t p = 0; p < numParams; p++) {
		params[p].flattenReverse(*docForParam(p), reverseDirectionWithLength);
	}
}

void ParamSet::copyOverridingFrom(ParamSet* otherParamSet) {

	int32_t numParams = getNumParams();
	for (int32_t p = 0; p < numParams; p++) {
		params[p].copyOverridingFrom(&otherParamSet->params[p]);
	}
}

void ParamSet::notifyParamModifiedInSomeWay(const deluge::bridge::LaneTarget& lane, int32_t oldValue,
                                            bool automationChanged, bool automatedBefore, bool automatedNow) {
	if (automatedBefore != automatedNow) {
		if (automatedNow) {
			paramHasAutomationNow(lane.summary, lane.param_id);
		}
		else {
			paramHasNoAutomationNow(lane.summary, lane.param_id);
		}
	}
	ParamCollection::notifyParamModifiedInSomeWay(lane, oldValue, automationChanged, automatedBefore, automatedNow);
}

void ParamSet::shiftParamValues(int32_t p, int32_t offset) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once
	params[p].shiftValues(*docForParam(p), offset, deluge::players::shownValue(*this, p));
}

void ParamSet::paramHasAutomationNow(ParamCollectionSummary* summary, int32_t p) {
	summary->whichParamsAreAutomated[p >> 5] |= ((uint32_t)1 << (p & 31));
}

void ParamSet::paramHasNoAutomationNow(ParamCollectionSummary* summary, int32_t p) {
	uint32_t mask = ~((uint32_t)1 << (p & 31));
	summary->whichParamsAreAutomated[p >> 5] &= mask;
	summary->whichParamsAreInterpolating[p >> 5] &= mask;
}

#define FOR_EACH_FLAGGED_PARAM(whichParams)                                                                            \
	for (int32_t i = topUintToRepParams; i >= 0; i--) {                                                                \
		uint32_t whichParamsHere = whichParams[i];                                                                     \
		while (whichParamsHere) {                                                                                      \
			int32_t whichBit = 31 - std::countl_zero(whichParamsHere);                                                 \
			whichParamsHere &= ~((uint32_t)1 << whichBit);                                                             \
			int32_t p = whichBit + (i << 5);

#define FOR_EACH_PARAM_END                                                                                             \
	}                                                                                                                  \
	}

inline void ParamSet::checkWhetherParamHasInterpolationNow(ModelStackWithParamCollection const* modelStack, int32_t p) {
	if (params[p].hasInterpolationIncrement()) {
		modelStack->summary->whichParamsAreInterpolating[p >> 5] |= ((uint32_t)1 << (p & 31));
	}
}

void ParamSet::processCurrentPos(ModelStackWithParamCollection* modelStack, int32_t posIncrement, bool reversed,
                                 bool didPingpong, bool mayInterpolate) {

	ticksTilNextEvent -= posIncrement;

	if (ticksTilNextEvent <= 0) {
		ticksTilNextEvent = 2147483647;

		modelStack->summary->resetInterpolationRecord(topUintToRepParams);

		FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

		AutoParam* param = &params[p];
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);
		int32_t ticksTilNextEventThisParam =
		    param->processCurrentPos(modelStackWithAutoParam, reversed, didPingpong, mayInterpolate);
		ticksTilNextEvent = std::min(ticksTilNextEvent, ticksTilNextEventThisParam);

		checkWhetherParamHasInterpolationNow(modelStack, p);

		FOR_EACH_PARAM_END
	}
}

void ParamSet::tickSamples(int32_t numSamples, ModelStackWithParamCollection* modelStack) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreInterpolating);

	AutoParam* param = &params[p];

	deluge::players::noteManagerTick(*this);
	int32_t oldValue = param->getCurrentValue();
	bool shouldNotify = param->tickSamples(numSamples);
	if (shouldNotify) { // Should always actually be true...
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);
		deluge::bridge::notify_modified(*modelStackWithAutoParam, oldValue, false, true, true);
	}

	FOR_EACH_PARAM_END
}
void ParamSet::tickTicks(int32_t numTicks, ModelStackWithParamCollection* modelStack) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreInterpolating);

	AutoParam* param = &params[p];

	deluge::players::noteManagerTick(*this);
	int32_t oldValue = param->getCurrentValue();
	bool shouldNotify = param->tickTicks(numTicks);
	if (shouldNotify) { // Should always actually be true...
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);
		deluge::bridge::notify_modified(*modelStackWithAutoParam, oldValue, false, true, true);
	}

	FOR_EACH_PARAM_END
}

void ParamSet::setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) {
	modelStack->summary->resetInterpolationRecord(topUintToRepParams);

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	AutoParam* param = &params[p];
	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);

	param->setPlayPos(pos, modelStackWithAutoParam, reversed); // May change interpolation state

	checkWhetherParamHasInterpolationNow(modelStack, p);

	FOR_EACH_PARAM_END

	ParamCollection::setPlayPos(pos, modelStack, reversed);
}

void ParamSet::writeParamAsAttribute(Serializer& writer, char const* name, int32_t p, bool writeAutomation,
                                     bool onlyIfContainsSomething, int32_t* valuesForOverride) {
	if (onlyIfContainsSomething && !params[p].containsSomething(*docForParam(p))) {
		return;
	}

	int32_t* valueForOverride = valuesForOverride ? &valuesForOverride[p] : nullptr;
	writer.insertCommaIfNeeded();
	writer.write("\n");
	writer.printIndents();
	writer.writeTagNameAndSeperator(name);
	writer.write("\"");
	params[p].writeToFile(*docForParam(p), writer, writeAutomation, valueForOverride);
	writer.write("\"");
}

void ParamSet::readParam(Deserializer& reader, ParamCollectionSummary* summary, int32_t p,
                         int32_t readAutomationUpToPos) {
	params[p].readFromFile(*docForParam(p), reader, readAutomationUpToPos);
	if (params[p].isAutomated(*docForParam(p))) {
		paramHasAutomationNow(summary, p);
	}
}

void ParamSet::playbackHasEnded(ModelStackWithParamCollection* modelStack) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreInterpolating);
	params[p].resetInterpolationIncrement();
	FOR_EACH_PARAM_END

	modelStack->summary->resetInterpolationRecord(topUintToRepParams);
}

void ParamSet::grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	AutoParam* param = &params[p];

	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);
	const int32_t oldValue = deluge::players::shownValue(*modelStackWithAutoParam); // what played before the grab
	bool shouldNotify = param->grabValueFromPos(pos, modelStackWithAutoParam);
	if (shouldNotify) {
		deluge::bridge::notify_modified(*modelStackWithAutoParam, oldValue, false, true, true);
	}

	FOR_EACH_PARAM_END
}

void ParamSet::generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
                               bool shouldPingpong) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once
	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);
	params[p].generateRepeats(*docForParam(p), oldLength, newLength, shouldPingpong);
	FOR_EACH_PARAM_END
}

void ParamSet::trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack, Action* action,
                            bool maySetupPatching) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	AutoParam* param = &params[p];
	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);

	params[p].trimToLength(newLength, action, modelStackWithAutoParam);
	if (!params[p].isAutomated(*docForParam(p))) {
		paramHasNoAutomationNow(modelStack->summary, p);
	}

	FOR_EACH_PARAM_END

	scheduleNow();
}

void ParamSet::deleteAutomationForParamBasicForSetup(ModelStackWithParamCollection* modelStack, int32_t p) {
	params[p].deleteAutomationBasicForSetup(*docForParam(p));
	paramHasNoAutomationNow(modelStack->summary, p);
}

void ParamSet::shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount, int32_t effectiveLength) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	params[p].shiftHorizontally(*docForParam(p), amount, effectiveLength);

	FOR_EACH_PARAM_END
}

void ParamSet::deleteAllAutomation(Action* action, ModelStackWithParamCollection* modelStack) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	ModelStackWithAutoParam* modelStackWithParam = modelStack->addAutoParam(p, &params[p]);
	params[p].deleteAutomation(action, modelStackWithParam, false);

	FOR_EACH_PARAM_END

	for (int32_t i = 0; i <= topUintToRepParams; i++) {
		modelStack->summary->whichParamsAreAutomated[i] = 0;
	}

	modelStack->summary->resetInterpolationRecord(topUintToRepParams);
}

/// this is used in arranger view to insert time between automation nodes (shift = <>)
void ParamSet::insertTime(ModelStackWithParamCollection* modelStack, int32_t pos, int32_t lengthToInsert) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	params[p].insertTime(*docForParam(p), pos, lengthToInsert);

	FOR_EACH_PARAM_END
}

/// this is used in arranger view to delete time between automation nodes (shift + <>)
void ParamSet::deleteTime(ModelStackWithParamCollection* modelStack, int32_t startPos, int32_t lengthToDelete) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, &params[p]);
	params[p].deleteTime(startPos, lengthToDelete, modelStackWithAutoParam);
	if (!params[p].isAutomated(*docForParam(p))) {
		paramHasNoAutomationNow(modelStack->summary, p);
	}

	FOR_EACH_PARAM_END
}

void ParamSet::nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop, Action* action,
                                               ModelStackWithParamCollection* modelStack) {
	deluge::modulation::endTake(*this); // a take ends for lanes edited all at once

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	AutoParam* param = &params[p];
	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);

	param->nudgeNonInterpolatingNodesAtPos(pos, offset, lengthBeforeLoop, action, modelStackWithAutoParam);

	if (!params[p].isAutomated(*docForParam(p))) {
		paramHasNoAutomationNow(modelStack->summary, p);
	}

	FOR_EACH_PARAM_END
}

void ParamSet::backUpAllAutomatedParamsToAction(Action* action, ModelStackWithParamCollection* modelStack) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	backUpParamToAction(p, action, modelStack);

	FOR_EACH_PARAM_END
}

void ParamSet::backUpParamToAction(int32_t p, Action* action, ModelStackWithParamCollection* modelStack) {
	AutoParam* param = &params[p];
	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);
	action->recordParamChangeIfNotAlreadySnapshotted(modelStackWithAutoParam, false);
}

ModelStackWithAutoParam* ParamSet::getAutoParamFromId(ModelStackWithParamId* modelStack, bool allowCreation) {
	// An ID meant for another kind of collection (or a stale one) mustn't index past params - return "no param"
	if (modelStack->paramId < 0 || modelStack->paramId >= numParams_) {
		return modelStack->addAutoParam(nullptr);
	}
	return modelStack->addAutoParam(&params[modelStack->paramId]);
}

void ParamSet::notifyPingpongOccurred(ModelStackWithParamCollection* modelStack) {

	ParamCollection::notifyPingpongOccurred(modelStack);

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreInterpolating);

	params[p].notifyPingpongOccurred();

	FOR_EACH_PARAM_END
}

// UnpatchedParamSet --------------------------------------------------------------------------------------------

UnpatchedParamSet::UnpatchedParamSet(ParamCollectionSummary* summary) : ParamSet(sizeof(UnpatchedParamSet), summary) {
	params = params_.data();
	numParams_ = static_cast<int32_t>(params_.size());
	topUintToRepParams = (numParams_ - 1) >> 5;
}

// clone() copy-constructs (deep-copying the AutoParams), then strips or reverse-flattens the automation as
// requested. The copy ctor copy-constructs the inline params_ array and re-points `params` to it (the base
// ParamSet copy leaves `params` pointing at the source).

UnpatchedParamSet::UnpatchedParamSet(UnpatchedParamSet const& other)
    : ParamSet(other), kind(other.kind), params_(other.params_) {
	params = params_.data();
}

Error UnpatchedParamSet::clone(ParamCollection*& result, bool copyAutomation,
                               int32_t reverseDirectionWithLength) const {
	void* mem = deluge::memory::alloc_fast(sizeof(UnpatchedParamSet));
	if (mem == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	UnpatchedParamSet* clone;
	try {
		clone = new (mem) UnpatchedParamSet(*this);
	} catch (deluge::exception&) {
		delugeDealloc(mem);
		return Error::INSUFFICIENT_RAM;
	}
	clone->takePlayedValuesFrom(*this);
	if (!copyAutomation) {
		clone->stripAutomation();
	}
	else if (reverseDirectionWithLength != 0) {
		try {
			clone->flattenReverseAutomation(reverseDirectionWithLength);
		} catch (deluge::exception&) {
			clone->~UnpatchedParamSet();
			delugeDealloc(mem);
			return Error::INSUFFICIENT_RAM;
		}
	}
	result = clone;
	return Error::NONE;
}

PatchedParamSet::PatchedParamSet(PatchedParamSet const& other) : ParamSet(other), params_(other.params_) {
	params = params_.data();
}

Error PatchedParamSet::clone(ParamCollection*& result, bool copyAutomation, int32_t reverseDirectionWithLength) const {
	void* mem = deluge::memory::alloc_fast(sizeof(PatchedParamSet));
	if (mem == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	PatchedParamSet* clone;
	try {
		clone = new (mem) PatchedParamSet(*this);
	} catch (deluge::exception&) {
		delugeDealloc(mem);
		return Error::INSUFFICIENT_RAM;
	}
	clone->takePlayedValuesFrom(*this);
	if (!copyAutomation) {
		clone->stripAutomation();
	}
	else if (reverseDirectionWithLength != 0) {
		try {
			clone->flattenReverseAutomation(reverseDirectionWithLength);
		} catch (deluge::exception&) {
			clone->~PatchedParamSet();
			delugeDealloc(mem);
			return Error::INSUFFICIENT_RAM;
		}
	}
	result = clone;
	return Error::NONE;
}

ExpressionParamSet::ExpressionParamSet(ExpressionParamSet const& other)
    : ParamSet(other), bendRanges{other.bendRanges[0], other.bendRanges[1]}, params_(other.params_) {
	params = params_.data();
}

Error ExpressionParamSet::clone(ParamCollection*& result, bool copyAutomation,
                                int32_t reverseDirectionWithLength) const {
	void* mem = deluge::memory::alloc_fast(sizeof(ExpressionParamSet));
	if (mem == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	ExpressionParamSet* clone;
	try {
		clone = new (mem) ExpressionParamSet(*this);
	} catch (deluge::exception&) {
		delugeDealloc(mem);
		return Error::INSUFFICIENT_RAM;
	}
	clone->takePlayedValuesFrom(*this);
	if (!copyAutomation) {
		clone->stripAutomation();
	}
	else if (reverseDirectionWithLength != 0) {
		try {
			clone->flattenReverseAutomation(reverseDirectionWithLength);
		} catch (deluge::exception&) {
			clone->~ExpressionParamSet();
			delugeDealloc(mem);
			return Error::INSUFFICIENT_RAM;
		}
	}
	result = clone;
	return Error::NONE;
}

bool UnpatchedParamSet::shouldInterpolateWithFloat(ModelStackWithParamId const* modelStack) {
	return interpolatesWithFloat(modelStack->paramId);
}

bool UnpatchedParamSet::interpolatesWithFloat(int32_t key) {
	return params::hasParamFlag(getParamKind(), key, deluge::plugin::ParamFlag::FLOAT_INTERPOLATION);
}

bool UnpatchedParamSet::shouldParamIndicateMiddleValue(ModelStackWithParamId const* modelStack) {
	if (modelStack->paramId == params::UNPATCHED_STUTTER_RATE) {
		return deluge::model::stutterRateIndicatesMiddle(
		    deluge::model::effects_owner_of(modelStack->owner)->effects().stutter, isUIModeActive(UI_MODE_STUTTERING));
	}
	return params::hasParamFlag(getParamKind(), modelStack->paramId, deluge::plugin::ParamFlag::MIDDLE_DETENT);
}

bool UnpatchedParamSet::shouldRecordUnautomatedParamChange(ModelStackWithParamId const* modelStack) {
	return !params::hasParamFlag(getParamKind(), modelStack->paramId, deluge::plugin::ParamFlag::NO_UNDO);
}

// PatchedParamSet --------------------------------------------------------------------------------------------

PatchedParamSet::PatchedParamSet(ParamCollectionSummary* summary) : ParamSet(sizeof(PatchedParamSet), summary) {
	params = params_.data();
	numParams_ = static_cast<int32_t>(params_.size());
	topUintToRepParams = (numParams_ - 1) >> 5;
}

void PatchedParamSet::notifyParamModifiedInSomeWay(const deluge::bridge::LaneTarget& lane, int32_t oldValue,
                                                   bool automationChanged, bool automatedBefore, bool automatedNow) {
	ParamSet::notifyParamModifiedInSomeWay(lane, oldValue, automationChanged, automatedBefore, automatedNow);

	// Because some patch cables are marked as "unusable" under certain circumstances, see if those circumstances have
	// changed. The model's crossing (its automation appearing or going, or a value written across silence), seen here
	// for a set a player plays too: a player's report of its played value cannot see automation appear
	switch (lane.param_id) {
	case params::LOCAL_OSC_A_VOLUME:
	case params::LOCAL_OSC_B_VOLUME:
	case params::LOCAL_DX7_LEVEL:
	case params::LOCAL_NOISE_VOLUME:
	case params::LOCAL_MODULATOR_0_VOLUME:
	case params::LOCAL_MODULATOR_1_VOLUME:
	case params::LOCAL_CARRIER_0_FEEDBACK:
	case params::LOCAL_CARRIER_1_FEEDBACK:
	case params::LOCAL_MODULATOR_0_FEEDBACK:
	case params::LOCAL_MODULATOR_1_FEEDBACK: {
		constexpr uint32_t kSilent = static_cast<uint32_t>(std::numeric_limits<int32_t>::min());
		const bool containsSomethingNow =
		    automatedNow || static_cast<uint32_t>(deluge::players::shownValue(*this, lane.param_id)) != kSilent;
		const bool containedSomethingBefore = AutoParam::containedSomethingBefore(automatedBefore, oldValue, kSilent);
		if (containedSomethingBefore != containsSomethingNow) {
			// Only this ParamManager's patching changes: its param preset value is the one that moved.
			lane.manager->getPatchCableSet()->setupPatching(deluge::model::sound_of(lane.owner), *lane.manager);
		}
		break;
	}
	default:
		break;
	}

	// A set a player plays: the player makes the Sound's reactions (Sound::playedValueChanged)
	if (binding() != nullptr) {
		return;
	}
	// If the Clip is active (or there isn't one)...
	if (lane.timeline == nullptr || static_cast<Clip*>(lane.timeline)->isActiveOnOutput()) {
		int32_t current_value = lane.auto_param->getCurrentValue();
		if (oldValue != current_value) {
			(&deluge::model::sound_of(lane.owner))
			    ->notifyValueChangeViaLPF(lane.param_id, true, lane, oldValue, current_value, false);
		}

		if (!automatedNow) {
			if (lane.param_id == params::GLOBAL_REVERB_AMOUNT) {
				AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
			}
		}
	}
}

bool PatchedParamSet::shouldParamIndicateMiddleValue(ModelStackWithParamId const* modelStack) {
	return params::hasParamFlag(params::Kind::PATCHED, modelStack->paramId, deluge::plugin::ParamFlag::MIDDLE_DETENT);
}

// ExpressionParamSet --------------------------------------------------------------------------------------------
ExpressionParamSet::ExpressionParamSet(ParamCollectionSummary* summary, bool forDrum)
    : ParamSet(sizeof(ExpressionParamSet), summary) {
	params = params_.data();
	numParams_ = static_cast<int32_t>(params_.size());
	topUintToRepParams = (numParams_ - 1) >> 5;
	bendRanges[BEND_RANGE_MAIN] = FlashStorage::defaultBendRange[BEND_RANGE_MAIN];

	bendRanges[BEND_RANGE_FINGER_LEVEL] =
	    forDrum ? bendRanges[BEND_RANGE_MAIN] : FlashStorage::defaultBendRange[BEND_RANGE_FINGER_LEVEL];
}

void ExpressionParamSet::notifyParamModifiedInSomeWay(const deluge::bridge::LaneTarget& lane, int32_t oldValue,
                                                      bool automationChanged, bool automatedBefore, bool automatedNow) {
	ParamSet::notifyParamModifiedInSomeWay(lane, oldValue, automationChanged, automatedBefore, automatedNow);

	if (lane.timeline == nullptr) {
		// Expression lanes live only in a clip's or a note row's params.
		FREEZE_WITH_ERROR("E476");
		return;
	}
	auto* clip = static_cast<InstrumentClip*>(lane.timeline);
	if (!clip->isActiveOnOutput()) {
		return;
	}
	// A set a player plays reacts from its player (ExpressionPlayer), once per change it plays
	if (binding() != nullptr) {
		return;
	}
#if ALPHA_OR_BETA_VERSION
	deluge::players::expressionManagerReactions++;
#endif

	NoteRow* noteRow = lane.note_row;
	int32_t current_value = lane.auto_param->getCurrentValue();
	deluge::model::ExpressionReceiver receiver = deluge::model::expressionReceiverOf(*clip, noteRow);
	if (receiver.drum != nullptr) {
		if (oldValue != current_value) {
			receiver.drum->polyphonicExpressionEventOnChannelOrNote(current_value, lane.param_id, noteRow->y(),
			                                                        MIDICharacteristic::NOTE);
		}
	}
	else if (receiver.melodic != nullptr
	         && receiver.melodic->expressionChangeMatters(oldValue, current_value, lane.param_id)) {
		if (noteRow != nullptr) {
			receiver.melodic->polyphonicExpressionEventOnChannelOrNote(current_value, lane.param_id, noteRow->y(),
			                                                           MIDICharacteristic::NOTE);
		}
		else {
			receiver.melodic->monophonicExpressionEvent(current_value, lane.param_id);
		}
	}
}

/// mono expression only - used just for knobs in midi clips currently. If mpe expression ever gets modified to call
/// this, the expression set needs to be made MPE aware to treat Y_SLIDE_TIMBRE as bipolar
int32_t ExpressionParamSet::knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack) {
	// mono pitch bend is still bipolar and gets handled by parent from here
	if (modelStack->paramId == X_PITCH_BEND) {
		return ParamSet::knobPosToParamValue(knobPos, modelStack);
	}

	return deluge::plugin::from_knob(deluge::plugin::MappingKind::UNIPOLAR, knobPos);
}

/// mono expression only - used just for knobs in midi clips currently. If mpe expression ever gets modified to call
/// this, the expression set needs to be made MPE aware to treat Y_SLIDE_TIMBRE as bipolar
int32_t ExpressionParamSet::paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack) {
	// mono pitch bend is still bipolar and gets handled by parent from here
	if (modelStack->paramId == X_PITCH_BEND) {
		return ParamSet::paramValueToKnobPos(paramValue, modelStack);
	}

	return deluge::plugin::to_knob(deluge::plugin::MappingKind::UNIPOLAR, paramValue);
}

bool ExpressionParamSet::writeToFile(Serializer& writer, bool mustWriteOpeningTagEndFirst) {
	// Serialize from the value DOM (deluge::project).
	deluge::project::DocParamSet doc = deluge::bridge::toDocParamSetFromStore(*this);
	return deluge::bridge::serializeExpressionParams(doc, writer, mustWriteOpeningTagEndFirst,
	                                                 /*writeAutomation=*/true);
}

void ExpressionParamSet::readFromFile(Deserializer& reader, ParamCollectionSummary* summary,
                                      int32_t readAutomationUpToPos) {

	// Read MPE params INTO the DOM store (defaults are zero, so an unwritten store slot
	// is already correct), then project each engine RT cursor from the store — the DOM holds the authoritative
	// current_value, not just the nodes. The <channelPressure> legacy alias is folded into the DOM reader.
	bindDomStore();
	deluge::project::DocParamSet* store = domStore();
	char const* tagName;
	reader.match('{'); // descend into <expressionData> (needed for JSON; a no-op in XML)
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (deluge::bridge::readExpressionParamTagToDoc(reader, tagName, *store, readAutomationUpToPos)) {}
		else {
			reader.exitTag();
		}
	}
	reader.match('}');
	projectFromStoreAfterRead(summary);
}

void ExpressionParamSet::moveRegionHorizontally(ModelStackWithParamCollection* modelStack, int32_t pos, int32_t length,
                                                int32_t offset, int32_t lengthBeforeLoop, Action* action) {

	// Because this is just for ExpressionParamSet, which only has 3 params, let's just do it for all of them rather
	// than our other optimization.
	for (int32_t p = 0; p < kNumExpressionDimensions; p++) {
		AutoParam* param = &params[p];
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);
		param->moveRegionHorizontally(modelStackWithAutoParam, pos, length, offset, lengthBeforeLoop, action);
	}
}

void ExpressionParamSet::clearValues(ModelStackWithParamCollection const* modelStack) {
	for (int32_t p = 0; p < kNumExpressionDimensions; p++) {
		AutoParam* param = &params[p];
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);
		param->setCurrentValueWithNoReversionOrRecording(modelStackWithAutoParam, 0);
	}
}

void ExpressionParamSet::cancelAllOverriding() {
	for (int32_t p = 0; p < kNumExpressionDimensions; p++) {
		AutoParam* param = &params[p];
		param->cancelOverriding();
		// A note's release: where a player plays the row, it lets go there (the lane is retaken at the next step)
		deluge::players::postPlayed(*this, p, deluge::players::PlayerCommand::Kind::CANCEL_OVERRIDES, 0);
	}
}

void ExpressionParamSet::deleteAllAutomation(Action* action, ModelStackWithParamCollection* modelStack) {
	ParamSet::deleteAllAutomation(action, modelStack);

	clearValues(modelStack);
}

/*
 *
 *
 * For interpolating params
    if (whichParamHasInterpolationActive == 127) return;

    // If many params interpolating
    else if (whichParamHasInterpolationActive >= 128) {
        int32_t endInterpolatingParams = (whichParamHasInterpolationActive & 127);
        for (int32_t p = 0; p <= endInterpolatingParams; p++) {
        }
    }

    // If just one param interpolating
    else {
    }
 */

/*
 *
 * For all automated params
 *
        if (whichParamHasAutomation != 127) {
            // Many params automated
            if (whichParamHasAutomation >= 128) {
                int32_t endAutomatedParams = (whichParamHasAutomation & 127);
                for (int32_t p = 0; p <= endAutomatedParams; p++) {
                    if (params[p].isAutomated(*docForParam(p))) {

                        params[p].

                    }
                }
            }

            // One param automated
            else {
                params[whichParamHasAutomation].
            }
        }

 */

void ParamSet::forEachAppendedKey(ParamCollection& /*other*/, const ParamCollectionSummary& otherSummary,
                                  deluge::base::function_ref<void(int32_t)> visit) {
	// Each param the other set automates
	for (int32_t p = 0; p < numParams_; p++) {
		if ((otherSummary.whichParamsAreAutomated[p >> 5] & (1u << (p & 31))) != 0) {
			visit(p);
		}
	}
}

deluge::project::DocAutoParam* ParamSet::laneToAppendTo(int32_t paramId) {
	return paramId >= 0 && paramId < numParams_ ? docForParam(paramId) : nullptr;
}

void ParamSet::forEachStoredLane(
    deluge::base::function_ref<void(int32_t, const deluge::project::DocAutoParam&)> visit) {
	// The lanes the render's lookup finds: the bound store's, or an unbound set's params' own
	for (int32_t p = 0; p < numParams_; p++) {
		const deluge::project::DocAutoParam* lane = findDocParamForKey(p);
		if (lane != nullptr) {
			visit(p, *lane);
		}
	}
}
