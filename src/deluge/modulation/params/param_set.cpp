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
#include "model/instrument/instrument.h"
#include "model/instrument/melodic_instrument.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param_snapshot.h"
#include "modulation/params/param.h"
#include "modulation/params/param_control.h"
#include "modulation/params/param_control_value.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_instrument.h"
#include "storage/flash_storage.h"
#include "storage/preset_save_values.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace params = deluge::modulation::params;

ParamSet::ParamSet(int32_t newObjectSize, ParamCollectionSummary* summary)
    : ParamCollection(newObjectSize, summary), numParams_(0), params(nullptr), clip_values_(nullptr),
      topUintToRepParams(1) {
}

int32_t ParamSet::getValueForControl(int32_t p, ModelStackWithThreeMainThings const* modelStack) {
	auto layer = params::controlLayer(getParamKind(), true, controlsEditClipValue(modelStack),
	                                  getLinkedOutput(modelStack, getParamKind(), p) != nullptr);
	return params::readControlValue(layer, &clip_values_[p],
	                                layer == params::ControlLayer::LIVE ? &params[p].data() : nullptr);
}

void ParamSet::bindAutomationValues() const {
	for (int32_t p = 0; p < numParams_; ++p) {
		params[p].bindClipValue(&clip_values_[p]);
	}
}

PLACE_SDRAM_TEXT void ParamSet::bindPresetValues(const int32_t* values) const {
	for (int32_t p = 0; p < numParams_; ++p) {
		clip_values_[p].bindPreset(values != nullptr ? &values[p] : nullptr);
	}
}

void refreshRenderValues(const ParamCollectionSummary& summary) {
	static_cast<const ParamSet*>(summary.paramCollection)->renderSource(summary).refresh();
	summary.paramCollection->noteValues(0);
}

#ifdef PARAMETER_RESOLVED_VERIFY
void verifyRenderValue(const ParamCollectionSummary& summary, int32_t p, int32_t value) {
	auto source = static_cast<const ParamSet*>(summary.paramCollection)->renderSource(summary);
	parameterVerifyReads = parameterVerifyReads + 1;
	// A ramp the collection holds in this slot is the parameter's value by definition, and every tick checks it
	// against its curve (AutoParam::verifyHeldRamp()). It's left held: resolving it from the layers would store it
	// back, and a build which verifies every read would then hardly ever advance a held ramp.
	if (source.params[p].holdsRampIn(&source.values[p])) {
		parameterVerifyHeldReads = parameterVerifyHeldReads + 1;
		return;
	}
	if (value != source.resolve(p)) {
		parameterVerifyMismatches = parameterVerifyMismatches + 1;
		parameterVerifyLastMismatch = (static_cast<uint32_t>(source.count) << 16) | static_cast<uint32_t>(p);
	}
}
#endif

void ParamSet::clipValueChanged(ModelStackWithAutoParam const* modelStack) {
	modelStack->autoParam->clipValueChangedLocally(resolvedValueSlot(modelStack->paramId));
}

// An overdub's clone calls this at a loop point (ParamManager::cloneParamCollectionsFrom()), so it stays in
// internal RAM.
void ParamSet::beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) {
	// The source's ramps stay with it.
	forgetRampSteps();
	bindAutomationValues();
	int32_t numParams = getNumParams();
	bool automated = false;
	for (int32_t p = 0; p < numParams; p++) {
		params[p].beenCloned(copyAutomation, reverseDirectionWithLength);
		automated = automated || params[p].isAutomated();
	}
	if (automated) {
		prepareRampSteps(numParams_);
	}
}

void ParamSet::copyOverridingFrom(ParamSet* otherParamSet) {

	int32_t numParams = getNumParams();
	for (int32_t p = 0; p < numParams; p++) {
		params[p].copyOverridingFrom(&otherParamSet->params[p]);
	}
}

void ParamSet::notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue, int32_t newValue,
                                        bool automationChanged, bool automatedBefore, bool automatedNow) {
	if (automatedBefore != automatedNow) {
		if (automatedNow) {
			paramHasAutomationNow(modelStack->summary, modelStack->paramId);
		}
		else {
			paramHasNoAutomationNow(modelStack, modelStack->paramId);
		}
	}
	ParamCollection::notifyParamValueModified(modelStack, oldValue, newValue, automationChanged, automatedBefore,
	                                          automatedNow);
}

void ParamSet::shiftParamValues(int32_t p, int32_t offset) {
	params[p].shiftValues(offset);
}

void ParamSet::shiftParamVolumeByDB(int32_t p, float offset) {
	params[p].shiftParamVolumeByDB(offset);
}

void ParamSet::paramHasAutomationNow(ParamCollectionSummary* summary, int32_t p) {
	summary->whichParamsAreAutomated[p >> 5] |= ((uint32_t)1 << (p & 31));
	prepareRampSteps(numParams_);
	parameterValuesChanged();
}

void ParamSet::paramHasNoAutomationNow(ModelStackWithParamCollection const* modelStack, int32_t p) {
	params[p].clearAutomationOffset();
	if (params::AutomationTransition{.before = true, .after = false}.refreshTempo(
	        modelStack->getTimelineCounterAllowNull() == modelStack->song, getParamKind(), p)) {
		modelStack->song->updateBPMFromAutomation(true);
	}

	uint32_t mask = ~((uint32_t)1 << (p & 31));
	modelStack->summary->whichParamsAreAutomated[p >> 5] &= mask;
	modelStack->summary->whichParamsAreInterpolating[p >> 5] &= mask;
	parameterValuesChanged();
}

#define FOR_EACH_FLAGGED_PARAM(whichParams)                                                                            \
	for (int32_t i = topUintToRepParams; i >= 0; i--) {                                                                \
		uint32_t whichParamsHere = whichParams[i];                                                                     \
		while (whichParamsHere) {                                                                                      \
			int32_t whichBit = 31 - clz(whichParamsHere);                                                              \
			whichParamsHere &= ~((uint32_t)1 << whichBit);                                                             \
			int32_t p = whichBit + (i << 5);

#define FOR_EACH_PARAM_END                                                                                             \
	}                                                                                                                  \
	}

inline void ParamSet::checkWhetherParamHasInterpolationNow(ModelStackWithParamCollection const* modelStack, int32_t p) {
	if (params[p].hasInterpolationIncrement(shouldInterpolateWithFloat(modelStack->addParamId(p)))) {
		modelStack->summary->whichParamsAreInterpolating[p >> 5] |= ((uint32_t)1 << (p & 31));
	}
}

void ParamSet::processCurrentPos(ModelStackWithParamCollection* modelStack, int32_t posIncrement, bool reversed,
                                 bool didPingpong, bool mayInterpolate, int32_t paramAtEveryNode) {

	ticksTilNextEvent -= posIncrement;

	if (ticksTilNextEvent <= 0) {
		ticksTilNextEvent = 2147483647;

		modelStack->summary->resetInterpolationRecord(topUintToRepParams);

		FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

		AutoParam* param = &params[p];
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);
		ParameterPlaybackScope scope(param->data(), resolvedSlot(p));
		int32_t ticksTilNextEventThisParam = param->processCurrentPos(modelStackWithAutoParam, reversed, didPingpong,
		                                                              mayInterpolate, p == paramAtEveryNode);
		ticksTilNextEvent = std::min(ticksTilNextEvent, ticksTilNextEventThisParam);

		checkWhetherParamHasInterpolationNow(modelStack, p);

		FOR_EACH_PARAM_END
	}
}

void ParamSet::tickSamples(int32_t numSamples, ModelStackWithParamCollection* modelStack) {
	uint32_t inverse = playbackHandler.getTimePerInternalTickInverse();
	// Ramps held in parameters were started against the baselines of the last tick.
	uint32_t baseline_epoch = parameter_baseline_epoch;
	bool baselines_unchanged = tickedBaselineEpoch_ == baseline_epoch;
	// Never allocates; may be null, which plays ramps from their curves, slightly slower (see allocatedRampSteps()).
	int32_t* ramps = allocatedRampSteps();

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreInterpolating);

	AutoParam* param = &params[p];

	AutomationStep step;
	bool should_notify = param->tickSamples(numSamples, inverse, shouldInterpolateWithFloat(modelStack->addParamId(p)),
	                                        baselines_unchanged && parameter_baseline_epoch == baseline_epoch, step,
	                                        resolvedSlot(p), (ramps != nullptr) ? &ramps[p] : nullptr);
	if (should_notify) { // Should always actually be true...
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);
		notifyParamValueModified(modelStackWithAutoParam, step.oldValue, step.newValue, false, true, true);
	}

	FOR_EACH_PARAM_END
	tickedBaselineEpoch_ = baseline_epoch;
}
void ParamSet::tickTicks(int32_t numTicks, ModelStackWithParamCollection* modelStack) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreInterpolating);

	AutoParam* param = &params[p];

	AutomationStep step;
	bool should_notify =
	    param->tickTicks(numTicks, shouldInterpolateWithFloat(modelStack->addParamId(p)), step, resolvedSlot(p));
	if (should_notify) { // Should always actually be true...
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);
		notifyParamValueModified(modelStackWithAutoParam, step.oldValue, step.newValue, false, true, true);
	}

	FOR_EACH_PARAM_END
}

void ParamSet::setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) {
	modelStack->summary->resetInterpolationRecord(topUintToRepParams);

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	AutoParam* param = &params[p];
	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);

	int32_t oldValue = param->getCurrentValue();
	{
		ParameterPlaybackScope scope(param->data(), resolvedSlot(p));
		param->setPlayPos(pos, modelStackWithAutoParam, reversed); // May change interpolation state
	}

	checkWhetherParamHasInterpolationNow(modelStack, p);

	FOR_EACH_PARAM_END

	ParamCollection::setPlayPos(pos, modelStack, reversed);
}

void ParamSet::writeParamAsAttribute(Serializer& writer, char const* name, int32_t p, bool writeAutomation,
                                     bool onlyIfContainsSomething, int32_t* valuesForOverride) {
	if (onlyIfContainsSomething && !params[p].containsSomething()) {
		if (!writeAutomation) {
			// Loading the preset leaves an omitted parameter at the neutral value it holds now.
			PresetSaveValues::record(this, p, params[p].getCurrentValue());
		}
		return;
	}

	int32_t* valueForOverride = valuesForOverride ? &valuesForOverride[p] : nullptr;
	writer.insertCommaIfNeeded();
	writer.write("\n");
	writer.printIndents();
	writer.writeTagNameAndSeperator(name);
	writer.write("\"");
	int32_t written = params[p].writeToFile(writer, writeAutomation, valueForOverride);
	if (!writeAutomation) {
		PresetSaveValues::record(this, p, written);
	}
	writer.write("\"");
}

void ParamSet::readParam(Deserializer& reader, ParamCollectionSummary* summary, int32_t p,
                         int32_t readAutomationUpToPos) {
	params[p].readFromFile(reader, readAutomationUpToPos);
	if (params[p].isAutomated()) {
		paramHasAutomationNow(summary, p);
	}
}

void ParamSet::readLayeredParam(Deserializer& reader, ParamCollectionSummary* summary, int32_t p,
                                int32_t readAutomationUpToPos) {
	// Without memory for all its nodes, the song fails to load, rather than losing the curve.
	if (params[p].readLayeredFromFile(reader, readAutomationUpToPos) == Error::INSUFFICIENT_RAM) {
		reader.reportError(Error::INSUFFICIENT_RAM);
	}
	if (params[p].isAutomated()) {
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

	int32_t oldValue = param->getCurrentValue();
	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);
	bool should_notify = false;
	{
		ParameterPlaybackScope scope(param->data(), resolvedSlot(p));
		should_notify = param->grabValueFromPos(pos, modelStackWithAutoParam);
	}
	if (should_notify) {
		notifyParamModifiedInSomeWay(modelStackWithAutoParam, oldValue, false, true, true);
	}

	FOR_EACH_PARAM_END
}

void ParamSet::generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
                               bool shouldPingpong) {
	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);
	params[p].generateRepeats(oldLength, newLength, shouldPingpong);
	FOR_EACH_PARAM_END
}

void ParamSet::appendParamCollection(ModelStackWithParamCollection* modelStack,
                                     ModelStackWithParamCollection* otherModelStack, int32_t oldLength,
                                     int32_t reverseThisRepeatWithLength, bool pingpongingGenerally) {
	ParamSet* otherParamSet = (ParamSet*)otherModelStack->paramCollection;

	FOR_EACH_FLAGGED_PARAM(
	    otherModelStack->summary->whichParamsAreAutomated); // Iterate through the *other* ParamManager's stuff
	params[p].appendParam(&otherParamSet->params[p], oldLength, reverseThisRepeatWithLength, pingpongingGenerally);
	FOR_EACH_PARAM_END

	ticksTilNextEvent = 0;
}

void ParamSet::trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack, Action* action,
                            bool maySetupPatching) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	AutoParam* param = &params[p];
	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);

	int32_t old_value = params[p].getCurrentValue();
	params[p].trimToLength(newLength, action, modelStackWithAutoParam);
	if (!params[p].isAutomated()) {
		notifyParamModifiedInSomeWay(modelStackWithAutoParam, old_value, true, true, false);
	}

	FOR_EACH_PARAM_END

	ticksTilNextEvent = 0;
}

void ParamSet::deleteAutomationForParamBasicForSetup(ModelStackWithParamCollection* modelStack, int32_t p) {
	params[p].deleteAutomationBasicForSetup();
	paramHasNoAutomationNow(modelStack, p);
}

void ParamSet::shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount, int32_t effectiveLength) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	params[p].shiftHorizontally(amount, effectiveLength);

	FOR_EACH_PARAM_END
}

void ParamSet::remotelySwapParamState(AutoParamState* state, ModelStackWithParamId* modelStack) {

	AutoParam* param = &params[modelStack->paramId];

	ModelStackWithAutoParam* modelStackWithParam = modelStack->addAutoParam(param);

	param->swapState(state, modelStackWithParam);
	int32_t oldValue = params[modelStack->paramId].getCurrentValue();
}

void ParamSet::deleteAllAutomation(Action* action, ModelStackWithParamCollection* modelStack) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	ModelStackWithAutoParam* modelStackWithParam = modelStack->addAutoParam(p, &params[p]);
	// Deleting automation reveals the clip value, which can change the audible value, so notify
	// sound/UI consumers.
	params[p].deleteAutomation(action, modelStackWithParam);

	FOR_EACH_PARAM_END

	for (int32_t i = 0; i <= topUintToRepParams; i++) {
		modelStack->summary->whichParamsAreAutomated[i] = 0;
	}

	modelStack->summary->resetInterpolationRecord(topUintToRepParams);
}

/// this is used in arranger view to insert time between automation nodes (shift = <>)
void ParamSet::insertTime(ModelStackWithParamCollection* modelStack, int32_t pos, int32_t lengthToInsert) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	params[p].insertTime(pos, lengthToInsert);

	FOR_EACH_PARAM_END
}

// Not const: it moves the nodes of the parameters the set owns.
// NOLINTNEXTLINE(readability-make-member-function-const)
PLACE_SDRAM_TEXT void ParamSet::removeInsertedTime(ModelStackWithParamCollection* modelStack, int32_t pos,
                                                   int32_t lengthInserted) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	params[p].removeInsertedTime(pos, lengthInserted);

	FOR_EACH_PARAM_END
}

/// this is used in arranger view to delete time between automation nodes (shift + <>)
PLACE_SDRAM_TEXT void ParamSet::deleteTime(ModelStackWithParamCollection* modelStack, int32_t startPos,
                                           int32_t lengthToDelete) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, &params[p]);
	int32_t old_value = params[p].getCurrentValue();
	params[p].deleteTime(startPos, lengthToDelete, modelStackWithAutoParam);
	if (!params[p].isAutomated()) {
		notifyParamModifiedInSomeWay(modelStackWithAutoParam, old_value, true, true, false);
	}

	FOR_EACH_PARAM_END
}

PLACE_SDRAM_TEXT void ParamSet::nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop,
                                                                Action* action,
                                                                ModelStackWithParamCollection* modelStack) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated);

	AutoParam* param = &params[p];
	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(p, param);

	int32_t old_value = params[p].getCurrentValue();
	param->nudgeNonInterpolatingNodesAtPos(pos, offset, lengthBeforeLoop, action, modelStackWithAutoParam);

	if (!params[p].isAutomated()) {
		notifyParamModifiedInSomeWay(modelStackWithAutoParam, old_value, true, true, false);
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

	params[p].notifyPingpongOccurred(shouldInterpolateWithFloat(modelStack->addParamId(p)));

	FOR_EACH_PARAM_END
}

// UnpatchedParamSet --------------------------------------------------------------------------------------------

UnpatchedParamSet::UnpatchedParamSet(ParamCollectionSummary* summary)
    : ParamSet(static_cast<int32_t>(sizeof(UnpatchedParamSet) + kResolvedBytes), summary) {
	std::fill_n(followingResolved(), params_.size(), 0);
	params = params_.data();
	setValueStorage(clipValues_.data(), followingResolved());
	numParams_ = static_cast<int32_t>(params_.size());
	topUintToRepParams = (numParams_ - 1) >> 5;
	bindAutomationValues();
}

// An overdub's clone calls this at a loop point, so it stays in internal RAM.
void UnpatchedParamSet::beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) {
	// Its values are after it, copied with it.
	params = params_.data();
	setValueStorage(clipValues_.data(), followingResolved());
	numParams_ = static_cast<int32_t>(params_.size());
	topUintToRepParams = (numParams_ - 1) >> 5;
	bindAutomationValues();

	ParamSet::beenCloned(copyAutomation, reverseDirectionWithLength);
}

bool UnpatchedParamSet::shouldInterpolateWithFloat(ModelStackWithParamId const* modelStack) {
	// Global
	if (modelStack->paramCollection->getParamKind() == deluge::modulation::params::Kind::UNPATCHED_GLOBAL) {
		switch (modelStack->paramId) {
		case params::UNPATCHED_TEMPO:
			return true;
		}
	}
	return false;
}

bool UnpatchedParamSet::shouldParamIndicateMiddleValue(ModelStackWithParamId const* modelStack) {
	// Shared
	switch (modelStack->paramId) {
	case params::UNPATCHED_STUTTER_RATE:
		return !(((ModControllableAudio*)modelStack->modControllable)->stutterConfig.useSongStutter
		             ? currentSong->globalEffectable.stutterConfig.quantized
		             : ((ModControllableAudio*)modelStack->modControllable)->stutterConfig.quantized)
		       || isUIModeActive(UI_MODE_STUTTERING);
	case params::UNPATCHED_BASS:
	case params::UNPATCHED_TREBLE:
		return true;
	}
	// Global
	if (modelStack->paramCollection->getParamKind() == deluge::modulation::params::Kind::UNPATCHED_GLOBAL) {
		switch (modelStack->paramId) {
		case params::UNPATCHED_DELAY_RATE:
		case params::UNPATCHED_DELAY_AMOUNT:
		case params::UNPATCHED_PAN:
		case params::UNPATCHED_PITCH_ADJUST:
			return true;
		}
	}
	return false;
}
int32_t UnpatchedParamSet::paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack) {
	if (modelStack && (modelStack->paramId == params::UNPATCHED_COMPRESSOR_THRESHOLD)) {
		return (paramValue >> 24) - 64;
	}
	else {
		return ParamSet::paramValueToKnobPos(paramValue, modelStack);
	}
}

int32_t UnpatchedParamSet::knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack) {
	if (modelStack && (modelStack->paramId == params::UNPATCHED_COMPRESSOR_THRESHOLD)) {
		int32_t paramValue = 2147483647;
		if (knobPos < 64) {
			paramValue = (knobPos + 64) << 24;
		}
		return paramValue;
	}
	else {
		return ParamSet::knobPosToParamValue(knobPos, modelStack);
	}
}

bool UnpatchedParamSet::shouldRecordUnautomatedParamChange(ModelStackWithParamId const* modelStack) {
	return (modelStack->paramId != params::UNPATCHED_TEMPO);
}

// SequencerParamSet ------------------------------------------------------------------------------------------

SequencerParamSet::SequencerParamSet(ParamCollectionSummary* summary, int32_t numParams, void* separate_clip_values)
    : ParamSet(static_cast<int32_t>(separate_clip_values != nullptr ? bytesWithoutClipValuesFor(numParams)
                                                                    : bytesFor(numParams)),
               summary),
      owns_clip_values_(separate_clip_values != nullptr) {
	numParams_ = numParams;
	char* self = reinterpret_cast<char*>(this); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
	auto* clipValues = owns_clip_values_ ? static_cast<ClipParamValue*>(separate_clip_values) : followingClipValues();
	for (int32_t p = 0; p < numParams; p++) {
		// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
		new (self + paramsOffset() + sizeof(AutoParam) * p) AutoParam();
		// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
		new (&clipValues[p]) ClipParamValue();
	}
	bindStorage(clipValues);
	std::fill_n(renderValues(), numParams, 0);
}

SequencerParamSet::~SequencerParamSet() {
	for (int32_t p = 0; p < numParams_; p++) {
		params[p].~AutoParam();
	}
	if (owns_clip_values_) {
		delugeDealloc(getClipValueStorage(0));
	}
}

ClipParamValue* SequencerParamSet::followingClipValues() {
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	return reinterpret_cast<ClipParamValue*>(reinterpret_cast<char*>(this) + clipValuesOffset(numParams_));
}

void SequencerParamSet::bindStorage(ClipParamValue* clipValues) {
	char* self = reinterpret_cast<char*>(this); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
	// NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
	params = reinterpret_cast<AutoParam*>(self + paramsOffset());
	setValueStorage(clipValues, reinterpret_cast<int32_t*>(self + renderValuesOffset(numParams_)));
	// NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
	topUintToRepParams = numParams_ > 0 ? (numParams_ - 1) >> 5 : 0;
	bindAutomationValues();
}

void SequencerParamSet::processCurrentPos(ModelStackWithParamCollection* modelStack, int32_t ticksSkipped,
                                          bool reversed, bool didPingpong, bool mayInterpolate) {
	// The latch is a switch: its hold changes at the node where the pedal moved as it was recorded, though recording
	// left it a ramp
	ParamSet::processCurrentPos(modelStack, ticksSkipped, reversed, didPingpong, mayInterpolate,
	                            params::SEQUENCER_LATCH);
}

void SequencerParamSet::notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue,
                                                 int32_t newValue, bool automationChanged, bool automatedBefore,
                                                 bool automatedNow) {
	ParamSet::notifyParamValueModified(modelStack, oldValue, newValue, automationChanged, automatedBefore,
	                                   automatedNow);
	if (modelStack->paramId != params::SEQUENCER_LATCH) {
		return;
	}
	SoundInstrument* synth = latchsSynth(modelStack);
	auto* clip = static_cast<Clip*>(modelStack->getTimelineCounterAllowNull());
	if (synth == nullptr || !clip->isActiveOnOutput()) {
		return;
	}
	// Its automation holds notes on only as its clip plays: not as values are taken with playback stopped, as the
	// clip view takes a held step's
	synth->setLatchAutomationOn(automatedNow && newValue >= 0 && playbackHandler.isEitherClockActive()
	                                && clip->isPlayingAutomationNow(),
	                            modelStack);
}

void SequencerParamSet::playbackHasEnded(ModelStackWithParamCollection* modelStack) {
	ParamSet::playbackHasEnded(modelStack);
	// The clip may no longer be its synth's active one: its hold ends anyway
	if (SoundInstrument* synth = latchsSynth(modelStack)) {
		synth->setLatchAutomationOn(false, modelStack);
	}
}

SoundInstrument* SequencerParamSet::latchsSynth(ModelStackWithThreeMainThings const* modelStack) {
	if (!modelStack->timelineCounterIsSet()) {
		return nullptr;
	}
	Output* output = static_cast<Clip*>(modelStack->getTimelineCounter())->output;
	return output->type == OutputType::SYNTH ? static_cast<SoundInstrument*>(output) : nullptr;
}

// A clone, copied from the set it's cloned from, still points at that set's clip values: it takes a copy of them.
void SequencerParamSet::adoptSeparateStorage(void* storage) {
	memcpy(storage, getClipValueStorage(0), clipValuesBytesFor(numParams_));
	setValueStorage(static_cast<ClipParamValue*>(storage), renderValues());
}

// An overdub's clone calls this at a loop point, so it stays in internal RAM.
void SequencerParamSet::beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) {
	// A clone sharing a block has its clip values after it, copied with it. One owning them was given a copy of its
	// own.
	bindStorage(owns_clip_values_ ? getClipValueStorage(0) : followingClipValues());
	ParamSet::beenCloned(copyAutomation, reverseDirectionWithLength);
}

// PatchedParamSet --------------------------------------------------------------------------------------------

PatchedParamSet::PatchedParamSet(ParamCollectionSummary* summary) : ParamSet(sizeof(PatchedParamSet), summary) {
	params = params_.data();
	setValueStorage(clipValues_.data(), resolvedValues_.data());
	numParams_ = static_cast<int32_t>(params_.size());
	topUintToRepParams = (numParams_ - 1) >> 5;
	bindAutomationValues();
}

// An overdub's clone calls this at a loop point, so it stays in internal RAM.
void PatchedParamSet::beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) {
	params = params_.data();
	setValueStorage(clipValues_.data(), resolvedValues_.data());
	numParams_ = static_cast<int32_t>(params_.size());
	topUintToRepParams = (numParams_ - 1) >> 5;
	bindAutomationValues();

	ParamSet::beenCloned(copyAutomation, reverseDirectionWithLength);
}

void PatchedParamSet::notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue,
                                               int32_t newValue, bool automationChanged, bool automatedBefore,
                                               bool automatedNow) {
	ParamSet::notifyParamValueModified(modelStack, oldValue, newValue, automationChanged, automatedBefore,
	                                   automatedNow);

	// If the Clip is active (or there isn't one)...
	if (!modelStack->timelineCounterIsSet() || ((Clip*)modelStack->getTimelineCounter())->isActiveOnOutput()) {
		int32_t current_value = newValue;
		bool current_value_changed = modelStack->modControllable->valueChangedEnoughToMatter(
		    oldValue, current_value, getParamKind(), modelStack->paramId);
		if (current_value_changed) {
			((Sound*)modelStack->modControllable)
			    ->notifyValueChangeViaLPF(modelStack->paramId, true, modelStack, oldValue, current_value, false);
		}

		if (!automatedNow) {
			if (modelStack->paramId == params::GLOBAL_REVERB_AMOUNT) {
				AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
			}
		}
	}

	// Because some patch cables are marked as "unusable" under certain circumstances, see if those circumstances have
	// changed
	switch (modelStack->paramId) {
	case params::LOCAL_OSC_A_VOLUME:
	case params::LOCAL_OSC_B_VOLUME:
	case params::LOCAL_NOISE_VOLUME:
	case params::LOCAL_MODULATOR_0_VOLUME:
	case params::LOCAL_MODULATOR_1_VOLUME:
	case params::LOCAL_CARRIER_0_FEEDBACK:
	case params::LOCAL_CARRIER_1_FEEDBACK:
	case params::LOCAL_MODULATOR_0_FEEDBACK:
	case params::LOCAL_MODULATOR_1_FEEDBACK:
		bool containsSomethingNow = modelStack->autoParam->containsSomething(-2147483648);
		bool containedSomethingBefore = AutoParam::containedSomethingBefore(automatedBefore, oldValue, -2147483648);
		if (containedSomethingBefore != containsSomethingNow) {

			ParamManager* paramManager = modelStack->paramManager;

			char localModelStackMemory[MODEL_STACK_MAX_SIZE];
			copyModelStack(localModelStackMemory, modelStack, sizeof(ModelStackWithThreeMainThings));

			ModelStackWithParamCollection* modelStackWithParamCollection =
			    paramManager->getPatchCableSet((ModelStackWithThreeMainThings*)localModelStackMemory);

			((PatchCableSet*)modelStackWithParamCollection->paramCollection)
			    ->setupPatching(
			        modelStackWithParamCollection); // Only need to setupPatching on this one ParamManager because this
			                                        // is the only one for which the param preset value has just changed
		}
	}
}

/// Whether the gold knobs (and automation) turn @p modelStack's param over the upper half of its range only, 0 to its
/// top: a pulse width, and a virtual analog sine's colour, whose menu goes one way (analogColourIsOneWay())
static bool knobTurnsUpperHalf(ModelStackWithAutoParam const* modelStack) {
	if (modelStack == nullptr) {
		return false;
	}
	switch (modelStack->paramId) {
	case params::LOCAL_OSC_A_PHASE_WIDTH:
	case params::LOCAL_OSC_B_PHASE_WIDTH:
		return true;
	case params::LOCAL_OSC_A_WAVE_INDEX:
	case params::LOCAL_OSC_B_WAVE_INDEX: {
		const auto* sound = static_cast<Sound const*>(modelStack->modControllable);
		return sound != nullptr
		       && analogColourIsOneWay(sound->synthMode,
		                               sound->sources[modelStack->paramId - params::LOCAL_OSC_A_WAVE_INDEX].oscType);
	}
	default:
		return false;
	}
}

int32_t PatchedParamSet::paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack) {
	if (knobTurnsUpperHalf(modelStack)) {
		// (Below 0 only in the virtual analog mode, from a bipolar menu or a sine's colour left negative by a square's:
		// the knob's bottom, as the menu shows it)
		return std::max<int32_t>((paramValue >> 24) - 64, -64);
	}
	else {
		return ParamSet::paramValueToKnobPos(paramValue, modelStack);
	}
}

int32_t PatchedParamSet::knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack) {
	if (knobTurnsUpperHalf(modelStack)) {
		int32_t paramValue = 2147483647;
		if (knobPos < 64) {
			paramValue = (knobPos + 64) << 24;
		}
		return paramValue;
	}
	else {
		return ParamSet::knobPosToParamValue(knobPos, modelStack);
	}
}

bool PatchedParamSet::shouldParamIndicateMiddleValue(ModelStackWithParamId const* modelStack) {
	switch (modelStack->paramId) {
	case params::LOCAL_PAN:
	case params::LOCAL_PITCH_ADJUST:
	case params::LOCAL_OSC_A_PITCH_ADJUST:
	case params::LOCAL_OSC_B_PITCH_ADJUST:
	case params::LOCAL_MODULATOR_0_PITCH_ADJUST:
	case params::LOCAL_MODULATOR_1_PITCH_ADJUST:
	case params::GLOBAL_DELAY_FEEDBACK:
	case params::GLOBAL_DELAY_RATE:
		return true;
	default:
		return false;
	}
}

// ExpressionParamSet --------------------------------------------------------------------------------------------
ExpressionParamSet::ExpressionParamSet(ParamCollectionSummary* summary, bool forDrum)
    : ParamSet(sizeof(ExpressionParamSet), summary) {
	params = params_.data();
	setValueStorage(clipValues_.data(), resolvedValues_.data());
	numParams_ = static_cast<int32_t>(params_.size());
	topUintToRepParams = (numParams_ - 1) >> 5;
	bindAutomationValues();
	bendRanges[BEND_RANGE_MAIN] = FlashStorage::defaultBendRange[BEND_RANGE_MAIN];

	bendRanges[BEND_RANGE_FINGER_LEVEL] =
	    forDrum ? bendRanges[BEND_RANGE_MAIN] : FlashStorage::defaultBendRange[BEND_RANGE_FINGER_LEVEL];
}

// An overdub's clone calls this at a loop point, so it stays in internal RAM.
void ExpressionParamSet::beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) {
	params = params_.data();
	setValueStorage(clipValues_.data(), resolvedValues_.data());
	numParams_ = static_cast<int32_t>(params_.size());
	topUintToRepParams = (numParams_ - 1) >> 5;
	bindAutomationValues();

	ParamSet::beenCloned(copyAutomation, reverseDirectionWithLength);
}

void ExpressionParamSet::notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue,
                                                  int32_t newValue, bool automationChanged, bool automatedBefore,
                                                  bool automatedNow) {
	ParamSet::notifyParamValueModified(modelStack, oldValue, newValue, automationChanged, automatedBefore,
	                                   automatedNow);

	// If the Clip is active (or there isn't one)...
	if (!modelStack->timelineCounterIsSet() || ((Clip*)modelStack->getTimelineCounter())->isActiveOnOutput()) {
		int32_t current_value = newValue;
		bool current_value_changed = modelStack->modControllable->valueChangedEnoughToMatter(
		    oldValue, current_value, getParamKind(), modelStack->paramId);
		if (current_value_changed) {
			// TODO: tell it to deal with abrupt change by smoothing

			NoteRow* noteRow = modelStack->getNoteRowAllowNull();

			if (noteRow) {
				modelStack->modControllable->polyphonicExpressionEventOnChannelOrNote(
				    current_value, modelStack->paramId, modelStack->getNoteRow()->y, MIDICharacteristic::NOTE);
			}
			else {
				modelStack->modControllable->monophonicExpressionEvent(current_value, modelStack->paramId);
			}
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

	if (knobPos == 64) {
		return 2147483647;
	}
	return (knobPos + 64) << 24;
}

/// mono expression only - used just for knobs in midi clips currently. If mpe expression ever gets modified to call
/// this, the expression set needs to be made MPE aware to treat Y_SLIDE_TIMBRE as bipolar
int32_t ExpressionParamSet::paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack) {
	// mono pitch bend is still bipolar and gets handled by parent from here
	if (modelStack->paramId == X_PITCH_BEND) {
		return ParamSet::paramValueToKnobPos(paramValue, modelStack);
	}

	int32_t knobPos = (paramValue >> 24) - 64;
	return knobPos;
}

char const* expressionParamNames[] = {"pitchBend", "yExpression", "pressure"};

namespace {
// A song holds each expression parameter's whole state in one string under its name with this suffix.
constexpr char const* kLayeredSuffix = "Layered";

std::array<char, 24> layeredName(char const* name) {
	std::array<char, 24> layered{};
	size_t length = strlen(name);
	memcpy(layered.data(), name, length);
	memcpy(layered.data() + length, kLayeredSuffix, strlen(kLayeredSuffix) + 1);
	return layered;
}
} // namespace

bool ExpressionParamSet::writeToFile(Serializer& writer, bool mustWriteOpeningTagEndFirst) {

	bool writtenAnyYet = false;

	for (int32_t p = 0; p < kNumExpressionDimensions; p++) {
		// Take the parameter first: writing can run MIDI input and playback, which may change it or start its
		// automation.
		AutoParamSnapshot copy;
		bool copied = copy.take(params[p], getClipValueStorage(p));
		if (!(copied ? copy.param() : params[p]).containsSomething()) {
			continue;
		}
		if (!writtenAnyYet) {
			writtenAnyYet = true;
			if (mustWriteOpeningTagEndFirst) {
				writer.writeOpeningTagEnd();
			}

			writer.writeOpeningTagBeginning("expressionData");
		}

		if (!copied) {
			// Without memory for the copy, write the value as older firmware does, and fail the save.
			writer.reportError(Error::INSUFFICIENT_RAM);
			writeParamAsAttribute(writer, expressionParamNames[p], p, true);
			continue;
		}
		writer.insertCommaIfNeeded();
		writer.write("\n");
		writer.printIndents();
		writer.writeTagNameAndSeperator(layeredName(expressionParamNames[p]).data());
		writer.write("\"");
		copy.param().writeLayeredToFile(writer);
		writer.write("\"");
	}

	if (writtenAnyYet) {
		writer.closeTag();
	}

	return writtenAnyYet;
}

void ExpressionParamSet::readFromFile(Deserializer& reader, ParamCollectionSummary* summary,
                                      int32_t readAutomationUpToPos) {

	char const* tagName;

	// In JSON the parameters are an object. XML has no braces, and matches them trivially.
	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		int32_t p;
		for (p = 0; p < kNumExpressionDimensions; p++) {
			if (!strcmp(tagName, expressionParamNames[p])) {
doReadParam:
				readParam(reader, summary, p, readAutomationUpToPos);
				goto finishedTag;
			}
		}

		for (p = 0; p < kNumExpressionDimensions; p++) {
			if (strcmp(tagName, layeredName(expressionParamNames[p]).data()) == 0) {
				readLayeredParam(reader, summary, p, readAutomationUpToPos);
				goto finishedTag;
			}
		}

		if (!strcmp(tagName,
		            "channelPressure")) { // Alpha testers had 2 weeks or so to create files like this - not sure if
			                              // anyone even did.
			p = 2;
			goto doReadParam;
		}

finishedTag:
		reader.exitTag();
	}
	// Close the object here: in JSON, the caller's plain exit would skip the next field after an empty one.
	reader.exitTag("expressionData", true);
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
                    if (params[p].isAutomated()) {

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
