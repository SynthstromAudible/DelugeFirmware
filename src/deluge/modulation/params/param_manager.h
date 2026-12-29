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
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_render_values.h"
#include <cstdint>

class Song;
class Sound;
class ParamSet;
class InstrumentClip;
class Action;
class ParamCollection;
class TimelineCounter;
class Output;
class ModelStackWithAutoParam;
class ModelStackWithThreeMainThings;
class ModelStackWithParamCollection;
class ExpressionParamSet;
class SequencerParamSet;
class PatchCableSet;
class MIDIParamCollection;
class PatchedParamSet;
class UnpatchedParamSet;
class ParamManagerForTimeline;
class ParamCollectionSummary;

#define PARAM_COLLECTIONS_STORAGE_NUM 5

class ParamManager {
public:
	ParamManager();
	~ParamManager();

	// Not including MPE params
	inline bool containsAnyMainParamCollections() { return expressionParamSetOffset; }

	inline bool containsAnyParamCollectionsIncludingExpression() { return summaries[0].paramCollection; }

	// A sound's collections: unpatched, patched, patch cables and the sequencer's
	Error setupWithPatching();
	// Just an unpatched collection: an audio clip's or the song's
	Error setupUnpatched();
	// An unpatched collection and the sequencer's: a kit's
	Error setupUnpatchedWithSequencer();
	// MIDI CCs and the sequencer's collection
	Error setupMIDI();
	// Restore clip scalars to their baselines, keeping automation nodes, the current automation offset
	// and interpolation state. Unautomated zero-strength routes absent from the preset are removed, and
	// missing preset routes recreated where possible.
	// Each changed parameter's clip value is recorded into action first, so the reset can be undone.
	// With apply false, only records into action the values a reset would change, so a failure changes
	// nothing. Then call it with apply true to reset them. changed, if given, says whether it changed anything,
	// even if it then failed.
	Error resetValuesToPreset(ModelStackWithThreeMainThings* modelStack, Action& action, bool apply,
	                          bool* changed = nullptr);
	// Both steps of a reset into action, a new one. changed says whether it changed anything: one which didn't,
	// as nothing differed from its baseline or it failed first, keeps the redo history, and the caller discards
	// the action. One which did replaces the redo history, and keeps the action even if it then failed.
	Error resetValuesAsAction(ModelStackWithThreeMainThings* modelStack, Action& action, bool& changed);

	void stealParamCollectionsFrom(ParamManager* other, bool stealExpressionParams = false);
	Error cloneParamCollectionsFrom(ParamManager const* other, bool copyAutomation, bool cloneExpressionParams = false,
	                                int32_t reverseDirectionWithLength = 0);
	Error beenCloned(int32_t reverseDirectionWithLength = 0); // Will clone Collections
	void forgetParamCollections();
	void destructAndForgetParamCollections();
	void destructAndForgetMainParamCollections(); // Retains expression params, like forgetParamCollections()
	void releaseMainParamCollections();
	bool ensureExpressionParamSetExists(bool forDrum = false);

	inline int32_t getExpressionParamSetOffset() { return expressionParamSetOffset; }

	/// How many collections are in use: the main ones, then expression if it exists. Every slot after them is empty,
	/// but a full array has none after them, so walk the collections to paramCollectionsEnd(), not to an empty slot.
	[[nodiscard]] int32_t numParamCollections() const { return numParamCollections_; }
	[[nodiscard]] ParamCollectionSummary* paramCollectionsEnd() { return &summaries[numParamCollections_]; }
	[[nodiscard]] ParamCollectionSummary const* paramCollectionsEnd() const { return &summaries[numParamCollections_]; }

	ExpressionParamSet* getOrCreateExpressionParamSet(bool forDrum = false); // Will return NULL if can't create

	inline ParamCollectionSummary* getExpressionParamSetSummary() { // Will return one containing NULL if didn't exist
		return &summaries[getExpressionParamSetOffset()];
	}

	inline ExpressionParamSet* getExpressionParamSet() { // Will return NULL if didn't exist
		return (ExpressionParamSet*)getExpressionParamSetSummary()->paramCollection;
	}

	// The sequencer's collection, last of the main ones, or null if there's none
	ParamCollectionSummary* getSequencerParamSetSummary();
	SequencerParamSet* getSequencerParamSet();

	inline MIDIParamCollection* getMIDIParamCollection() {
		if (!summaries[0].paramCollection) {
			FREEZE_WITH_ERROR("E409");
		}
		return (MIDIParamCollection*)summaries[0].paramCollection;
	}

	inline ParamCollectionSummary* getMIDIParamCollectionSummary() {
		if (!summaries[0].paramCollection) {
			FREEZE_WITH_ERROR("E409");
		}
		return &summaries[0];
	}

	inline UnpatchedParamSet* getUnpatchedParamSet() {
		if (!summaries[0].paramCollection) {
			FREEZE_WITH_ERROR("E410");
		}
		return (UnpatchedParamSet*)summaries[0].paramCollection;
	}

	inline ParamCollectionSummary* getUnpatchedParamSetSummary() {
		if (!summaries[0].paramCollection) {
			FREEZE_WITH_ERROR("E410");
		}
		return &summaries[0];
	}

	inline PatchedParamSet* getPatchedParamSet() {
		if (!summaries[1].paramCollection) {
			FREEZE_WITH_ERROR("E411");
		}
		return (PatchedParamSet*)summaries[1].paramCollection;
	}

	// Reuse a reader for multiple reads in a render operation; each read is then one load.
	// The single-value accessors below make a reader for each read.
	[[nodiscard]] ParamRenderValues patchedRenderValues() { return ParamRenderValues(*getPatchedParamSetSummary()); }
	[[nodiscard]] ParamRenderValues unpatchedRenderValues() {
		return ParamRenderValues(*getUnpatchedParamSetSummary());
	}
	int32_t getPatchedValueForRender(int32_t p) { return patchedRenderValues().get(p); }
	int32_t getUnpatchedValueForRender(int32_t p) { return unpatchedRenderValues().get(p); }
	/// The sequencer collection's, for a manager that has one: a sound's or a kit's, which have an arp. It's the last
	/// of their main collections.
	[[nodiscard]] ParamRenderValues sequencerRenderValues() {
		return ParamRenderValues(summaries[expressionParamSetOffset - 1]);
	}

	inline ParamCollectionSummary* getPatchedParamSetSummary() {
		if (!summaries[1].paramCollection) {
			FREEZE_WITH_ERROR("E411");
		}
		return &summaries[1];
	}

	inline ParamCollectionSummary* getPatchCableSetSummary() {
		if (!summaries[2].paramCollection) {
			FREEZE_WITH_ERROR("E412");
		}
		return &summaries[2];
	}

	inline PatchCableSet* getPatchCableSet() {
		if (!summaries[2].paramCollection) {
			FREEZE_WITH_ERROR("E412");
		}
		return (PatchCableSet*)summaries[2].paramCollection;
	}

	ModelStackWithParamCollection* getPatchCableSet(ModelStackWithThreeMainThings const* modelStack);

	inline PatchCableSet* getPatchCableSetAllowJibberish() { // Don't ask.
		return (PatchCableSet*)summaries[2].paramCollection;
	}

	void notifyParamModifiedInSomeWay(ModelStackWithAutoParam const* modelStack, int32_t currentValueChanged,
	                                  bool automationChanged, bool paramAutomatedNow);

	virtual ParamManagerForTimeline* toForTimeline();
	// Automation which playback wasn't following may now be played: a timeline's manager has playback evaluate it at
	// the next tick. A manager without a timeline, e.g. a backup, has none to play.
	virtual void expectAutomationEvent(ModelStackWithThreeMainThings const* /*modelStack*/) {}

	bool resonanceBackwardsCompatibilityProcessed;
	uint8_t expressionParamSetOffset;

private:
	Error setupUnpatched(bool withSequencer);
	// Counts the collections again, after a change to them: the main ones, then expression if it exists
	void countParamCollections() {
		numParamCollections_ =
		    expressionParamSetOffset + (summaries[expressionParamSetOffset].paramCollection != nullptr ? 1 : 0);
	}

	// numParamCollections(), kept in what would otherwise be padding, so walking the collections reads one byte
	uint8_t numParamCollections_ = 0;

public:
	// The main collections, then any expression params. Every slot after them is all zero - pointer and flags - but
	// there may be none: the main collections can fill all but the last slot, and expression the last.
	ParamCollectionSummary summaries[PARAM_COLLECTIONS_STORAGE_NUM];
};

class ParamManagerForTimeline final : public ParamManager { // I want to rename this one to "with automation"
public:
	ParamManagerForTimeline();

	void tickSamples(int32_t numSamples, ModelStackWithThreeMainThings* modelStack);
	void setPlayPos(uint32_t pos, ModelStackWithThreeMainThings* modelStack, bool reversed);
	void expectNoFurtherTicks(ModelStackWithThreeMainThings* modelStack);
	void grabValuesFromPos(uint32_t pos, ModelStackWithThreeMainThings* modelStack);
	void generateRepeats(ModelStackWithThreeMainThings* modelStack, uint32_t oldLength, uint32_t newLength,
	                     bool shouldPingpong);
	void appendParamManager(ModelStackWithThreeMainThings* modelStack, ModelStackWithThreeMainThings* otherModelStack,
	                        int32_t oldLength, int32_t reverseThisRepeatWithLength, bool pingpongingGenerally);
	void trimToLength(uint32_t newLength, ModelStackWithThreeMainThings* modelStack, Action* action,
	                  bool maySetupPatching = true);

	void processCurrentPos(ModelStackWithThreeMainThings* modelStack, int32_t ticksSinceLast, bool reversed,
	                       bool didPingpong = false, bool mayInterpolate = true);
	void expectEvent(ModelStackWithThreeMainThings const* modelStack);

	void shiftHorizontally(ModelStackWithThreeMainThings* modelStack, int32_t amount, int32_t effectiveLength);
	void nudgeAutomationHorizontallyAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop, Action* action,
	                                      ModelStackWithThreeMainThings* modelStack, bool nudgeAutomation,
	                                      bool nudgeMPE, int32_t moveMPEDataWithinRegionLength = 0);
	void deleteAllAutomation(Action* action, ModelStackWithThreeMainThings* modelStack);
	void notifyPingpongOccurred(ModelStackWithThreeMainThings* modelStack);
	void ensureSomeParamCollections(); // Freezes if empty - the DEFINITELY_SOME loops require at least one
	bool mightContainAutomation();

	ParamManagerForTimeline* toForTimeline() override;
	void expectAutomationEvent(ModelStackWithThreeMainThings const* modelStack) override { expectEvent(modelStack); }

	int32_t ticksTilNextEvent;
	int32_t ticksSkipped;
};
