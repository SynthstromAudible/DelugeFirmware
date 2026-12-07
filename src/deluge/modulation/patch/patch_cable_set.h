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
#include "instruments/classic/cable_records.h"
#include "modulation/params/param_collection.h"
#include "modulation/patch/compiled_routing.h"
#include "modulation/patch/patch_cable.h"
#include "project/param_automation.h"
#include "synth/matrix/program.h"
#include "synth/modulation/patch_routing.h"
#include <bitset>
#include <memory>
#include <span>
#include <vector>

class Song;
class ModelStackWithParamCollection;
class ModelStackWithThreeMainThings;
class Sound;
class ParamManager;
class LearnedMIDI;
class MIDICable;

struct CableGroup {
	uint8_t first;
	uint8_t end;
};

/// @brief A cable and its depth's lane, as an undo or redo puts it back.
struct CableDepth {
	deluge::synth::CableRecord cable;
	deluge::project::DocAutoParam lane;
};

class PatchCableSet final : public ParamCollection {
public:
	PatchCableSet(ParamCollectionSummary* summary);
	/// @brief Deep-copy a set: real-copies each usable cable's automation and the destination arrays (see clone()).
	/// @param other The set to copy.
	PatchCableSet(PatchCableSet const& other);
	~PatchCableSet() override;

	[[nodiscard]] bool domStoreIsExternal() const override { return externalDepths_ != nullptr; }

	/// @brief The lane of cable @p c's depth: the owner's table once the set's lanes are relocated there, else the
	/// set's own.
	deluge::project::DocAutoParam* docForParam(int32_t c);
	/// @brief Move the set's own depth lanes into @p slot, the owner's table, and resolve from it from now on.
	void relocateDepthsInto(std::vector<deluge::project::DocCableDepth>& slot);
	[[nodiscard]] bool depthsRelocated() const { return externalDepths_ != nullptr; }
	/// @brief Write the records into @p slot, the owner's cable list, and keep it equal to them from now on: every
	/// change to the records is written through. The slot's capacity is reserved for kMaxNumPatchCables, so a write
	/// never allocates.
	void relocateRecordsInto(std::vector<deluge::project::DocCable>& slot);
	[[nodiscard]] bool recordsRelocated() const { return externalCables_ != nullptr; }
	/// @brief Resolve the depths from @p slot, the owner's table, as they stand there: the model is the truth (a set
	/// built from it). The set's own depths are dropped.
	void bindDepthsExternal(std::vector<deluge::project::DocCableDepth>& slot);
	/// @brief Resolve the depths from a copy this set owns, and stop writing the records through: the set no longer
	/// depends on the owner's table (an owner without a tree key yet).
	void ownExternalStores();
	/// @brief The lanes of the cables' depths, keyed by depth id.
	[[nodiscard]] const std::vector<deluge::project::DocCableDepth>& depthStore() const {
		return externalDepths_ != nullptr ? *externalDepths_ : ownDepths_;
	}
	deluge::project::DocAutoParam* docParamForId(int32_t paramId) override;
	/// @copydoc ParamCollection::findDocParamForKey
	deluge::project::DocAutoParam* findDocParamForKey(int32_t paramId) override;
	/// @copydoc ParamCollection::cableStructure
	[[nodiscard]] deluge::modulation::CableStructure cableStructure() const override;
	[[nodiscard]] const AutoParam* cursorFor(int32_t key) const override;
	/// @copydoc ParamCollection::forEachStoredLane
	void
	forEachStoredLane(deluge::base::function_ref<void(int32_t, const deluge::project::DocAutoParam&)> visit) override;
	/// @copydoc ParamCollection::forEachAppendedKey
	void forEachAppendedKey(ParamCollection& other, const ParamCollectionSummary& otherSummary,
	                        deluge::base::function_ref<void(int32_t)> visit) override;

	/// @brief Compile the records into the routing the render walks, reordering the records (and the cables'
	/// automation cursors) into the compiled order.
	/// @param sound        The sound whose sources and params decide which cables may be patched.
	/// @param paramManager The sound's params, which that decision reads.
	void setupPatching(Sound& sound, ParamManager& paramManager);
	/// @brief The compile with each cable's usability given.
	/// @param summary The set's summary, whose automation and interpolation records are refreshed.
	/// @param usable  Bit c: whether cable c (in the current order) may be patched.
	void setupPatching(ParamCollectionSummary& summary, std::bitset<kMaxNumPatchCables> usable);
	/// @brief The clip's cables: its patching's topology, in the order setupPatching() leaves them.
	[[nodiscard]] const deluge::instruments::classic::CableRecords& records() const { return records_; }
	/// @brief Append a cable from @p record, its depth 0. It joins the unusable end of the list, where the render
	/// doesn't reach it, until setupPatching() places it.
	/// @return The new cable; nullptr at kMaxNumPatchCables cables, or if out of memory.
	PatchCable* appendCable(const deluge::synth::CableRecord& record);
	/// @brief Append a cable from @p from to param @p to with the source's default polarity and depth @p amount.
	/// @param amount The cable's depth, Q1.30.
	/// @return The new cable; nullptr at kMaxNumPatchCables cables, or if out of memory.
	PatchCable* appendDefaultCable(PatchSource from, uint8_t to, int32_t amount);
	/// @brief Take @p records as the clip's cables, as an undo or redo of a topology edit puts them: each cable keeps
	/// its depth (its lane and its cursor's value) by its source and target, a cable new to the set starts at depth 0,
	/// and a cable no longer present loses its lane. Recompiles.
	/// @param restore A cable's depth to put back with it (an undo or redo bringing a cable back), or null.
	/// @return False when a cable could not be added for want of memory: the set holds the cables before it.
	bool replaceRecords(Sound& sound, ParamManager& paramManager,
	                    const deluge::instruments::classic::CableRecords& records, const CableDepth* restore = nullptr);
	/// @brief Move cable @p c to @p target, its depth with it. The caller recompiles.
	void retarget(uint8_t c, deluge::synth::CableTarget target);
	/// @brief Set cable @p c's polarity.
	void setPolarity(uint8_t c, Polarity polarity);
	bool doesDestinationDescriptorHaveAnyCables(deluge::synth::CableTarget destination);
	/// @brief The index of the cable from @p from to @p destination, usable or not.
	/// @return The index, or 255 when there is none.
	uint8_t getPatchCableIndex(PatchSource from, deluge::synth::CableTarget destination);
	/// @brief Delete cable @p c and its automation, then re-place the rest.
	void deletePatchCable(Sound& sound, ParamManager& paramManager, uint8_t c);
	void removeAllPatchingToParam(ModelStackWithParamCollection* modelStack, uint8_t p);
	bool isSourcePatchedToSomething(PatchSource s);
	bool isSourcePatchedToSomethingManuallyCheckCables(PatchSource s);
	bool doesParamHaveSomethingPatchedToIt(int32_t p);

	void tickSamples(int32_t numSamples, ModelStackWithParamCollection* modelStack) override;
	void tickTicks(int32_t numSamples, ModelStackWithParamCollection* modelStack) override {};
	void setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) override;
	void playbackHasEnded(ModelStackWithParamCollection* modelStack) override;
	void grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) override;
	void generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
	                     bool shouldPingpong) override;
	void trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack, Action* action,
	                  bool maySetupPatching) override;
	void shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount, int32_t effectiveLength) override;
	void processCurrentPos(ModelStackWithParamCollection* modelStack, int32_t ticksSkipped, bool reversed,
	                       bool didPingpong, bool mayInterpolate) override;
	Error clone(ParamCollection*& result, bool copyAutomation, int32_t reverseDirectionWithLength = 0) const override;
	void stripAutomation() override;
	/// @brief As ParamSet::takePlayedValuesFrom(), for each cable's depth.
	void takePlayedValuesFrom(const PatchCableSet& from);
	void flattenReverseAutomation(int32_t reverseDirectionWithLength) override;
	ParamManagerForTimeline* getParamManager();

	void writePatchCablesToFile(Serializer& writer, bool writeAutomation);
	void deleteAllAutomation(Action* action, ModelStackWithParamCollection* modelStack) override;
	void nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop, Action* action,
	                                     ModelStackWithParamCollection* modelStack) override;

	/// @brief The depth of the cable @p modelStack names. With @p allowCreation (the caller writes it) a missing cable
	/// is added through the mod matrix and recorded; otherwise a missing cable gives a null autoParam.
	ModelStackWithAutoParam* getAutoParamFromId(ModelStackWithParamId* modelStack, bool allowCreation = false) override;
	static int32_t getParamId(deluge::synth::CableTarget destination, PatchSource s);

	AutoParam* getParam(int32_t paramId);

	void notifyParamModifiedInSomeWay(const deluge::bridge::LaneTarget& lane, int32_t oldValue, bool automationChanged,
	                                  bool automatedBefore, bool automatedNow) override;
	void notifyPingpongOccurred(ModelStackWithParamCollection* modelStack) override;

	int32_t paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack) override;
	int32_t knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack) override;
	bool isSourcePatchedToDestinationDescriptorVolumeInspecific(PatchSource s, deluge::synth::CableTarget destination);
	bool isAnySourcePatchedToParamVolumeInspecific(deluge::synth::CableTarget destination);
	void grabVelocityToLevelFromMIDIInput(LearnedMIDI* midiInput);
	void grabVelocityToLevelFromMIDICable(MIDICable& cable);
	PatchCable* getPatchCableFromVelocityToLevel();

	const deluge::synth::RoutedDestination* getDestinationForParam(int32_t p);
	/// @brief The compiled routing, as the matrix compiler reads it; empty when there is none.
	[[nodiscard]] deluge::synth::PatchRouting routing() const {
		return compiled_ != nullptr ? compiled_->routing() : deluge::synth::PatchRouting{};
	}
	/// @brief The routing setupPatching() last compiled, which the set's published snapshot shares.
	/// @return It, or nullptr before setupPatching(), after it found no memory, or after a drop of a usable cable.
	[[nodiscard]] const deluge::modulation::CompiledRouting* compiled() const { return compiled_; }

	/// @brief The cables compiled for the matrix evaluator; null when there is no compiled routing.
	[[nodiscard]] const deluge::synth::matrix::MatrixProgram* program() const {
		return compiled_ != nullptr ? compiled_->program() : nullptr;
	}
	/// @brief The sources any cable of @p globality reads, one bit per source; 0 with no compiled routing.
	[[nodiscard]] uint32_t sourcesPatchedToAnything(int32_t globality) const {
		return compiled_ != nullptr ? compiled_->sources_patched(globality) : 0;
	}

	deluge::modulation::params::Kind getParamKind() override { return deluge::modulation::params::Kind::PATCH_CABLE; }

	/// @brief The cables, numPatchCables of them, in storage sized to fit; null when there are none.
	///
	/// In the order setupPatching() leaves them: the usable ones first, and each Destination's cables the run
	/// [firstCable, endCable). The render walks and ticks them, so the storage changes only in appendCable() and
	/// truncateCables(), which publish with the render excluded.
	PatchCable* patchCables{};
	uint8_t numUsablePatchCables{};
	/// How many cables there are. Changed only through appendCable() and truncateCables().
	uint8_t numPatchCables{};

	/// @brief Drop every cable from index @p count on, shrinking the storage to fit the rest.
	///
	/// Dropping a usable cable also drops the Destinations, which may refer to it, so the render sees no patching
	/// until the caller re-runs setupPatching() - which it must anyway, and which also clears the summary's
	/// automation flags for the dropped indices.
	/// @param count At most numPatchCables.
	void truncateCables(uint8_t count);

	bool shouldParamIndicateMiddleValue(ModelStackWithParamId const* modelStack) override { return true; };

	static void dissectParamId(uint32_t paramId, deluge::synth::CableTarget* destination, PatchSource* s);

private:
	/// @brief Append a cable, growing the storage to fit it.
	/// @return The new cable, default-initialised; nullptr at kMaxNumPatchCables cables, or if out of memory.
	PatchCable* addCable();
	/// @brief Reorder the records and the cables together: position c takes the one previously at @p order[c].
	void permuteCables(std::span<const uint8_t> order);

	deluge::instruments::classic::CableRecords records_;

	std::vector<deluge::project::DocCableDepth> ownDepths_;
	std::vector<deluge::project::DocCableDepth>* externalDepths_ = nullptr;
	/// The owner's cable list the records are written through to; null until relocateRecordsInto().
	std::vector<deluge::project::DocCable>* externalCables_ = nullptr;
	/// @brief Write the records through to the owner's cable list, when relocated and when they differ from it.
	void publishRecords();
	std::vector<deluge::project::DocCableDepth>& depths() {
		return externalDepths_ != nullptr ? *externalDepths_ : ownDepths_;
	}
	/// @brief The lane of the depth of the cable from @p from to @p target, created empty if there is none.
	deluge::project::DocAutoParam& laneFor(PatchSource from, deluge::synth::CableTarget target);
	void eraseLane(PatchSource from, deluge::synth::CableTarget target);

	/// Move the cables into storage for exactly @p count of them, default-initialising any new ones and destroying
	/// any dropped. @return false, with nothing changed, if the storage couldn't be allocated.
	bool resizeCables(uint8_t count);
	void swapCables(int32_t c1, int32_t c2);
	/// @brief Let go of the compiled routing, leaving none, with the render held off or on a set it cannot reach.
	/// @details The set's snapshot is republished at the next publish point.
	void dropRouting();

	/// The routing setupPatching() compiled, held by this set; shared with its published snapshots.
	const deluge::modulation::CompiledRouting* compiled_{};
};

/// @brief The record of a runtime cable's topology.
[[nodiscard]] inline deluge::synth::CableRecord recordOf(const PatchCable& cable) {
	return {cable.from, cable.destination, static_cast<deluge::synth::CablePolarity>(cable.polarity)};
}
static_assert(std::to_underlying(Polarity::UNIPOLAR) == std::to_underlying(deluge::synth::CablePolarity::UNIPOLAR));
static_assert(std::to_underlying(Polarity::BIPOLAR) == std::to_underlying(deluge::synth::CablePolarity::BIPOLAR));
