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

#pragma once

#include "definitions_cxx.hpp"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_render_values.h"
#include "storage/storage_manager.h"
#include <array>

class Sound;
class SoundInstrument;
class ParamManagerForTimeline;
class TimelineCounter;
class ModelStackWithParamCollection;
class ModelStackWithThreeMainThings;

// ParamSet specifies a lot of stuff about how the params will be stored - there's always a fixed number, and they don't
// need other info stored besides their index - like MIDI CC, or patch cable details. This differs from other inheriting
// classes of ParamCollection.

class ParamSet : public ParamCollection {
protected:
	// Playback's processCurrentPos(), announcing paramAtEveryNode's value at each node it reaches, a ramp's end too,
	// which it's already at, as a switch's value must be
	void processCurrentPos(ModelStackWithParamCollection* modelStack, int32_t ticksSkipped, bool reversed,
	                       bool didPingpong, bool mayInterpolate, int32_t paramAtEveryNode);
	/// Number of parameters in the params array
	int32_t numParams_;

public:
	AutoParam* params;

private:
	ClipParamValue* clip_values_;
	uint32_t tickedBaselineEpoch_ = 0;

protected:
	void setValueStorage(ClipParamValue* values, int32_t* resolved) {
		clip_values_ = values;
		setRenderValues(resolved);
	}
	[[nodiscard]] int32_t* resolvedSlot(int32_t p) const { return &renderValues()[p]; }

public:
	ParamSet(int32_t newObjectSize, ParamCollectionSummary* summary);

protected:
	// Internal fallback for automated values and expression storage.
	[[nodiscard]] [[gnu::noinline]] int32_t getValue(int32_t p) const { return params[p].getValueForRender(); }

public:
	// What the render values are resolved from. Render readers use the collection's automation summary,
	// as the resolved values do.
	[[nodiscard]] ParamRenderSource<AutoParam> renderSource(const ParamCollectionSummary& summary) const {
		return {.params = params,
		        .clip_values = clip_values_,
		        .values = renderValues(),
		        .version = renderVersionStorage(),
		        .automated = summary.whichParamsAreAutomated,
		        .count = numParams_};
	}
	// The menu path needs only clip/timeline context, not an AutoParam stack.
	using ParamCollection::getValueForControl;
	int32_t getValueForControl(int32_t p, ModelStackWithThreeMainThings const* modelStack) override;
	ClipParamValue* getClipValueStorage(int32_t p) override { return &clip_values_[p]; }
	[[nodiscard]] int32_t getPresetValue(int32_t p) const { return clip_values_[p].getPresetValue(); }
	[[nodiscard]] int32_t getClipValue(int32_t p) const { return clip_values_[p].getValue(); }
	[[nodiscard]] int64_t getClipOffset(int32_t p) const { return clip_values_[p].getOffset(); }
	void bindPresetValues(const int32_t* values) const;
	void bindAutomationValues() const;
	int32_t getValueAtPos(int32_t p, uint32_t pos, TimelineCounter* playPositionCounter);
	void processCurrentPos(ModelStackWithParamCollection* modelStack, int32_t ticksSkipped, bool reversed,
	                       bool didPingpong, bool mayInterpolate) override {
		processCurrentPos(modelStack, ticksSkipped, reversed, didPingpong, mayInterpolate, -1);
	}
	void writeParamAsAttribute(Serializer& writer, char const* name, int32_t p, bool writeAutomation,
	                           bool onlyIfContainsSomething = false, int32_t* valuesForOverride = nullptr);
	void readParam(Deserializer& reader, ParamCollectionSummary* summary, int32_t p, int32_t readAutomationUpToPos);
	// Reads a song's string holding all of parameter p's state.
	void readLayeredParam(Deserializer& reader, ParamCollectionSummary* summary, int32_t p,
	                      int32_t readAutomationUpToPos);
	void tickSamples(int32_t numSamples, ModelStackWithParamCollection* modelStack) final;
	void tickTicks(int32_t numTicks, ModelStackWithParamCollection* modelStack) final;
	void setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) final;
	void playbackHasEnded(ModelStackWithParamCollection* modelStack) override;
	void grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) final;
	void generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
	                     bool shouldPingpong) final;
	void appendParamCollection(ModelStackWithParamCollection* modelStack,
	                           ModelStackWithParamCollection* otherModelStack, int32_t oldLength,
	                           int32_t reverseThisRepeatWithLength, bool pingpongingGenerally) final;
	void beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) override;
	void clipValueChanged(ModelStackWithAutoParam const* modelStack) override;
	int32_t* resolvedValueSlot(int32_t paramId) override {
		noteValues(0); // It's wanted for writing to
		return renderValues() != nullptr ? resolvedSlot(paramId) : nullptr;
	}
	void cloneFrom(ParamCollection* otherParamSet, bool copyAutomation);
	void copyOverridingFrom(ParamSet* otherParamSet);
	void trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack, Action* action,
	                  bool maySetupPatching) final;
	void nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop, Action* action,
	                                     ModelStackWithParamCollection* modelStack) final;
	void paramHasAutomationNow(ParamCollectionSummary* summary, int32_t p);
	void paramHasNoAutomationNow(ModelStackWithParamCollection const* modelStack, int32_t p);

	void shiftParamValues(int32_t p, int32_t offset);
	void shiftParamVolumeByDB(int32_t p, float offset);
	void shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount, int32_t effectiveLength) final;
	void deleteAllAutomation(Action* action, ModelStackWithParamCollection* modelStack) override;
	void deleteAutomationForParamBasicForSetup(ModelStackWithParamCollection* modelStack, int32_t p);
	void insertTime(ModelStackWithParamCollection* modelStack, int32_t pos, int32_t lengthToInsert);
	// Undoes insertTime(), moving the nodes back. A cut of the same time would keep the curve as stretched.
	void removeInsertedTime(ModelStackWithParamCollection* modelStack, int32_t pos, int32_t lengthInserted);
	void deleteTime(ModelStackWithParamCollection* modelStack, int32_t startPos, int32_t lengthToDelete);
	void backUpAllAutomatedParamsToAction(Action* action, ModelStackWithParamCollection* modelStack);
	void notifyPingpongOccurred(ModelStackWithParamCollection* modelStack) final;

	// For undoing / redoing
	void remotelySwapParamState(AutoParamState* state, ModelStackWithParamId* modelStack) final;

	int32_t getNumParams() { return numParams_; }

	ModelStackWithAutoParam* getAutoParamFromId(ModelStackWithParamId* modelStack, bool allowCreation = true) final;
	void notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue, int32_t newValue,
	                              bool automationChanged, bool automatedBefore, bool automatedNow) override;

	uint8_t topUintToRepParams;

private:
	void backUpParamToAction(int32_t p, Action* action, ModelStackWithParamCollection* modelStack);
	void checkWhetherParamHasInterpolationNow(ModelStackWithParamCollection const* modelStack, int32_t p);
};

// Its resolved render values follow it in memory.
class UnpatchedParamSet final : public ParamSet {
public:
	static constexpr uint32_t kResolvedBytes = sizeof(int32_t) * deluge::modulation::params::kMaxNumUnpatchedParams;
	explicit UnpatchedParamSet(ParamCollectionSummary* summary);
	~UnpatchedParamSet() override = default;
	UnpatchedParamSet(const UnpatchedParamSet&) = delete;
	UnpatchedParamSet& operator=(const UnpatchedParamSet&) = delete;
	UnpatchedParamSet(UnpatchedParamSet&&) = delete;
	UnpatchedParamSet& operator=(UnpatchedParamSet&&) = delete;
	void beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) override;
	bool shouldInterpolateWithFloat(ModelStackWithParamId const* modelStack) override;
	bool shouldParamIndicateMiddleValue(ModelStackWithParamId const* modelStack) override;
	bool shouldRecordUnautomatedParamChange(ModelStackWithParamId const* modelStack) override;
	int32_t paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack) override;
	int32_t knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack) override;
	deluge::modulation::params::Kind getParamKind() override { return kind; }

	// Existing parameter-kind field is part of the public parameter-set interface.
	// NOLINTNEXTLINE(cppcoreguidelines-non-private-member-variables-in-classes)
	deluge::modulation::params::Kind kind = deluge::modulation::params::Kind::NONE;

private:
	// The resolved render values, just after the set.
	[[nodiscard]] int32_t* followingResolved() {
		// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
		return reinterpret_cast<int32_t*>(reinterpret_cast<char*>(this) + sizeof(UnpatchedParamSet));
	}
	std::array<AutoParam, deluge::modulation::params::kMaxNumUnpatchedParams> params_;
	std::array<ClipParamValue, deluge::modulation::params::kMaxNumUnpatchedParams> clipValues_;
};

// The 1 KB class holds 1,016 bytes after the allocator's header.
static_assert(sizeof(void*) != 4 || sizeof(UnpatchedParamSet) + UnpatchedParamSet::kResolvedBytes <= 1016,
              "UnpatchedParamSet and its resolved values must fit a 1 KB block on ARM");

class PatchedParamSet final : public ParamSet {
public:
	PatchedParamSet(ParamCollectionSummary* summary);
	void beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) override;
	void notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue, int32_t newValue,
	                              bool automationChanged, bool automatedBefore, bool automatedNow) override;
	int32_t paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack) override;
	int32_t knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack) override;
	bool shouldParamIndicateMiddleValue(ModelStackWithParamId const* modelStack) override;
	deluge::modulation::params::Kind getParamKind() override { return deluge::modulation::params::Kind::PATCHED; }

private:
	std::array<AutoParam, deluge::modulation::params::kNumParams> params_;
	std::array<ClipParamValue, deluge::modulation::params::kNumParams> clipValues_;
	std::array<int32_t, deluge::modulation::params::kNumParams> resolvedValues_{};
};

class ExpressionParamSet final : public ParamSet {
public:
	ExpressionParamSet(ParamCollectionSummary* summary, bool forDrum = false);
	[[nodiscard]] int32_t getExpressionValue(int32_t p) const { return getValue(p); }
	void beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) override;
	void notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue, int32_t newValue,
	                              bool automationChanged, bool automatedBefore, bool automatedNow) override;
	bool mayParamInterpolate(int32_t paramId) override { return false; }
	int32_t knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack) override;
	int32_t paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack) override;
	bool writeToFile(Serializer& writer, bool mustWriteOpeningTagEndFirst = false);
	void readFromFile(Deserializer& reader, ParamCollectionSummary* summary, int32_t readAutomationUpToPos);
	void moveRegionHorizontally(ModelStackWithParamCollection* modelStack, int32_t pos, int32_t length, int32_t offset,
	                            int32_t lengthBeforeLoop, Action* action);
	void clearValues(ModelStackWithParamCollection const* modelStack);
	void cancelAllOverriding();
	void deleteAllAutomation(Action* action, ModelStackWithParamCollection* modelStack) override;
	deluge::modulation::params::Kind getParamKind() override { return deluge::modulation::params::Kind::EXPRESSION; }

	// bendRanges being stored here in ExpressionParamSet still seems like the best option. I was thinking storing them
	// in the ParamManager would make more sense, except for one thing
	// - persistence when preset/Instrument changes. ExpressionParamSets do this unique thing where they normally aren't
	// "stolen" or "backed up" - unless the last Clip is being deleted, in which case they do move to the
	// backedUpParamManager. This is exactly the persistence we want for bendRanges too.
	// Existing public bend-range array is accessed directly by expression/MPE code.
	// NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays, cppcoreguidelines-non-private-member-variables-in-classes)
	uint8_t bendRanges[2];

private:
	std::array<AutoParam, kNumExpressionDimensions> params_;
	std::array<ClipParamValue, kNumExpressionDimensions> clipValues_;
	std::array<int32_t, kNumExpressionDimensions> resolvedValues_{};
};

/// Parameters which change what plays rather than how it sounds: the sequencer's and the arpeggiator's. An instrument
/// clip's manager and a sound kit row's have one, last of their main collections: a sound's holds
/// SEQUENCER_SOUND_NUM_PARAMS, a kit's SEQUENCER_KIT_NUM_PARAMS and a MIDI or CV clip's none yet. Its parameters,
/// render values and clip values follow it in memory, so it takes only the room its owner needs. Its clip values can
/// take a block of their own instead: a kit's do, so its unpatched set and this one fit the allocator's 1 KB class.
class SequencerParamSet final : public ParamSet {
public:
	// The bytes a set of numParams takes, with its clip values following it.
	static constexpr uint32_t bytesFor(int32_t numParams) {
		return clipValuesOffset(numParams) + clipValuesBytesFor(numParams);
	}
	// The bytes a set of numParams takes, its clip values in a block of their own.
	static constexpr uint32_t bytesWithoutClipValuesFor(int32_t numParams) { return clipValuesOffset(numParams); }
	// The bytes of a set of numParams's clip values.
	static constexpr uint32_t clipValuesBytesFor(int32_t numParams) {
		return sizeof(ClipParamValue) * static_cast<uint32_t>(numParams);
	}

	// separate_clip_values: the block of clipValuesBytesFor(numParams) it then owns, or nullptr for them to follow it.
	SequencerParamSet(ParamCollectionSummary* summary, int32_t numParams, void* separate_clip_values = nullptr);
	~SequencerParamSet() override;
	SequencerParamSet(const SequencerParamSet&) = delete;
	SequencerParamSet& operator=(const SequencerParamSet&) = delete;
	SequencerParamSet(SequencerParamSet&&) = delete;
	SequencerParamSet& operator=(SequencerParamSet&&) = delete;

	void beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) override;
	[[nodiscard]] uint32_t separateStorageSize() const override {
		return owns_clip_values_ ? clipValuesBytesFor(numParams_) : 0;
	}
	void adoptSeparateStorage(void* storage) override;
	deluge::modulation::params::Kind getParamKind() override { return deluge::modulation::params::Kind::SEQUENCER; }
	void processCurrentPos(ModelStackWithParamCollection* modelStack, int32_t ticksSkipped, bool reversed,
	                       bool didPingpong, bool mayInterpolate) override;
	void notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue, int32_t newValue,
	                              bool automationChanged, bool automatedBefore, bool automatedNow) override;
	void playbackHasEnded(ModelStackWithParamCollection* modelStack) override;

private:
	// The synth whose latch parameter this is, or nullptr: a kit's and its drums' collections have it unused
	static SoundInstrument* latchsSynth(ModelStackWithThreeMainThings const* modelStack);
	static constexpr uint32_t alignUp(uint32_t size, uint32_t alignment) {
		return (size + alignment - 1) & ~(alignment - 1);
	}
	static constexpr uint32_t paramsOffset() { return alignUp(sizeof(SequencerParamSet), alignof(AutoParam)); }
	static constexpr uint32_t renderValuesOffset(int32_t numParams) {
		return alignUp(paramsOffset() + sizeof(AutoParam) * static_cast<uint32_t>(numParams), alignof(int32_t));
	}
	static constexpr uint32_t clipValuesOffset(int32_t numParams) {
		return alignUp(renderValuesOffset(numParams) + sizeof(int32_t) * static_cast<uint32_t>(numParams),
		               alignof(ClipParamValue));
	}
	// The clip values following the set, when it doesn't own them.
	[[nodiscard]] ClipParamValue* followingClipValues();
	// Points the set at what follows it and at clipValues: on construction, and in a clone.
	void bindStorage(ClipParamValue* clipValues);

	bool owns_clip_values_;
};
