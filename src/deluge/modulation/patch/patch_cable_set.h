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

#include "base/function_ref.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/cable_records.h"
#include "model/project_bridge/param_store_handle.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/cable_structure.h"
#include "modulation/params/param.h"
#include "modulation/params/param_collection.h"
#include "modulation/patch/compiled_routing.h"
#include "modulation/patch/patch_cable.h"
#include "processing/players/set_kind.h"
#include "project/param_automation.h"
import std.compat;
import deluge.midi.device;
import deluge.instruments.classic.patch;
import deluge.instruments.classic.audio.matrix;

class Song;
class ModelStackWithParamCollection;
class ModelStackWithThreeMainThings;
class Sound;
class ParamManager;
class LearnedMIDI;

struct CableGroup {
	uint8_t first;
	uint8_t end;
};

/// The params a cable can reach, indexed by param_index().
inline constexpr size_t kNumParamsForPatching = 256;

class PatchCableSet final : public ParamCollection {
public:
	PatchCableSet(ParamCollectionSummary* summary);
	/// @brief Deep-copy a set: every cable with its depth lane, the unusable ones included, its list (edit order) and
	/// its compiled order, sharing the immutable routing (see clone()).
	/// @param other The set to copy.
	PatchCableSet(PatchCableSet const& other);
	~PatchCableSet() override;

	[[nodiscard]] bool domStoreIsExternal() const override { return treeDepths_.has_value(); }

	/// @brief The lane of cable @p c's depth: the owner's table once the set's lanes are relocated there, else the
	/// set's own.
	deluge::project::DocAutoParam* docForParam(int32_t c);
	/// @brief Move the set's own depth lanes into the owner's table in the model's manager @p store names, and
	/// resolve from it, found again at each use, from now on. Does nothing where the model holds no such manager.
	void relocateDepthsInto(const deluge::bridge::ParamStoreHandle& store);
	[[nodiscard]] bool depthsRelocated() const { return treeDepths_.has_value(); }
	/// @brief Read the clip's cables from the owner's cable list in the model's manager @p store names, found again
	/// at each use, from now on. The set's list is the truth, as its depth lanes are (relocateDepthsInto): the model's
	/// list takes it, replacing what it held, and the set's cables stay as the last compile left them. The list's
	/// capacity is reserved for kMaxNumPatchCables, so an edit never allocates. Does nothing where the model holds no
	/// such manager.
	void bindCables(const deluge::bridge::ParamStoreHandle& store);
	[[nodiscard]] bool cablesBound() const { return treeCables_.has_value(); }
	/// @brief The clip's cables, in edit order: the owner's model list once bound, else the set's own. This is the
	/// canonical topology; records() is the compile's order of the same cables.
	[[nodiscard]] std::span<const deluge::project::DocCable> cableList() const { return cables(); }
	/// @brief cableList(), writable: for the model's cable edits and the writers that build a set's list. A caller
	/// that changes it rebuilds the set (rebuildFromList()) before the set is read again.
	[[nodiscard]] std::vector<deluge::project::DocCable>& cableListForEdit() { return cables(); }
	/// @brief The depth lanes an edit changes: the model's when bound, else the set's own.  [interaction]
	[[nodiscard]] std::vector<deluge::project::DocCableDepth>& depthsForEdit() { return depths(); }
	/// @brief The model changed the list (an edit by address): the player follows at the next publish
	/// (followList()), recomputing the patching of @p param, the param the edited cable reaches.  [interaction]
	void markListChanged(uint8_t param);
	/// @brief Whether the model changed the list since the player last followed it.
	[[nodiscard]] bool listChanged() const { return listChanged_; }
	/// @brief The cables the set patches: the list's (the clip's own, in edit order), then its owner's nonzero routes
	/// the list lacks (derived: the clip plays them though it holds none), in depth-id order, up to kMaxNumPatchCables.
	[[nodiscard]] std::vector<deluge::project::DocCable> listWithDerived() const;
	/// @brief Whether the cable from @p from to @p target is derived: the set plays it, its list does not hold it.
	[[nodiscard]] bool isDerived(PatchSource from, deluge::instruments::classic::patch::CableTarget target) const;
	/// @brief The cable from @p from to @p target joined the list: its derived lane moves into the model's table.
	void adoptDerivedLane(PatchSource from, deluge::instruments::classic::patch::CableTarget target) {
		(void)laneFor(from, target);
	}
	/// @brief @p collection as a cable set, or null when it is none (or null).
	[[nodiscard]] static PatchCableSet* of(ParamCollection* collection);
	/// @brief Whether the set's list holds a dormant controller's curve (forEachDormantDepth): a clip's repeat visits
	/// the set for it though no cable it plays is automated.
	[[nodiscard]] bool holdsDormantAutomation() const;
	/// @brief Take the owner's routes again after its baselines or the set's frame changed: each param a derived cable
	/// was added to, dropped from or changed polarity on is marked (markListChanged()).
	/// @return The params marked.
	std::bitset<kNumParamsForPatching> followBaselines();
	/// @brief The params reached by a cable listWithDerived() and the compiled records disagree on: one the records
	/// lack, one they hold that the list does not, one whose polarity differs.
	[[nodiscard]] std::bitset<kNumParamsForPatching> paramsOutOfStep() const;
	/// @brief Follow the model: rebuild from the list and compile it for @p sound. The publish point calls it, the one
	/// place cable work reads the engine manager.  [interaction]
	/// @return The params whose patching to recompute once the new routing is published; the mark is cleared.
	std::bitset<kNumParamsForPatching> followList(Sound& sound, ParamManager& paramManager);
	/// @brief Recompute the patching of @p params for @p sound once the routing followList() compiled is published.
	static void recalculateFollowed(Sound& sound, ParamManager& paramManager,
	                                const std::bitset<kNumParamsForPatching>& params);
#ifdef DELUGE_HOST
	/// @brief How many compiles (setupPatching) have run, for the tests that count them.  [host]
	[[nodiscard]] static uint32_t patchingCompiles();
#endif
	/// @brief cableList() as records, in edit order: what an edit validates against, an undo record keeps and a
	/// save writes.
	/// @param withDerived Also the cables it plays as its owner's routes (see listWithDerived()).
	[[nodiscard]] deluge::instruments::classic::CableRecords cableRecords(bool withDerived = false) const;
	/// @brief Make the set's cables (records and runtime cables) those of cableList(), each keeping its depth lane by
	/// identity. Inside a compile, in the list's order (the compile's input); outside one, the routing indexes the
	/// cables where they stand, so it only syncs polarities and appends the list's new cables, and a reorder or a
	/// removal waits for the compile the edit marked. No compile.
	/// @return False when a cable could not be added for want of memory: the set holds the cables it could build.
	bool rebuildFromList();
	/// @brief Resolve the depths from the owner's table in the model's manager @p store names, as they stand there and
	/// found again at each use: the model is the truth (a set built from it). The set's own depths are dropped.
	void bindDepthsExternal(const deluge::bridge::ParamStoreHandle& store);
	/// @brief Resolve the depths from a copy this set owns, and stop writing the records through: the set no longer
	/// depends on the owner's table (an owner without a tree key yet).
	void ownExternalStores();
	/// @brief The lanes of the cables' depths, keyed by depth id.
	[[nodiscard]] const std::vector<deluge::project::DocCableDepth>& depthStore() const { return depths(); }
	deluge::project::DocAutoParam* docParamForId(int32_t paramId) override;
	/// @copydoc ParamCollection::findDocParamForKey
	deluge::project::DocAutoParam* findDocParamForKey(int32_t paramId) override;
	/// @copydoc ParamCollection::readDocParamForKey
	[[nodiscard]] const deluge::project::DocAutoParam* readDocParamForKey(int32_t paramId) const override;
	/// @copydoc ParamCollection::cableStructure
	[[nodiscard]] deluge::modulation::CableStructure cableStructure() const override;
	/// @copydoc ParamCollection::forEachStoredLane
	void
	forEachStoredLane(deluge::base::function_ref<void(int32_t, const deluge::project::DocAutoParam&)> visit) override;
	/// @copydoc ParamCollection::forEachAppendedKey
	void forEachAppendedKey(ParamCollection& other, const ParamCollectionSummary& otherSummary,
	                        deluge::base::function_ref<void(int32_t)> visit) override;

	/// @brief Rebuild the set from cableList() and compile it into the routing the render walks, reordering the
	/// records (and the cables with them) into the compiled order. Every compile starts from the list's order, never
	/// from the last compile's; the list is never reordered.
	/// @param sound        The sound whose sources and params decide which cables may be patched.
	/// @param paramManager The sound's params, which that decision reads.
	void setupPatching(Sound& sound, ParamManager& paramManager);
	/// @brief The compile of the cables in their current order, with each cable's usability given. It does not
	/// rebuild from cableList() first: the Sound overload does that, and a caller with no Sound compiles what it
	/// built.
	/// @param summary The set's summary, whose automation and interpolation records are refreshed.
	/// @param usable  Bit c: whether cable c (in the current order) may be patched.
	void setupPatching(ParamCollectionSummary& summary, std::bitset<kMaxNumPatchCables> usable);
	/// @brief The compiled cables: the player's order of cableList()'s cables, as setupPatching() leaves them.
	[[nodiscard]] const deluge::instruments::classic::CableRecords& records() const { return records_; }
	/// @brief Append a cable from @p record, its depth 0. It joins the unusable end of the list, where the render
	/// doesn't reach it, until setupPatching() places it.
	/// @return The new cable; nullptr at kMaxNumPatchCables cables, or if out of memory.
	PatchCable* appendCable(const deluge::instruments::classic::patch::CableRecord& record);
	/// @brief Append a cable from @p from to param @p to with the source's default polarity and depth @p amount.
	/// @param amount The cable's depth, Q1.30.
	/// @return The new cable; nullptr at kMaxNumPatchCables cables, or if out of memory.
	PatchCable* appendDefaultCable(PatchSource from, uint8_t to, int32_t amount);
	/// @brief Set cable @p c's polarity.
	void setPolarity(uint8_t c, Polarity polarity);
	bool doesDestinationDescriptorHaveAnyCables(deluge::instruments::classic::patch::CableTarget destination);
	/// @brief The index of the cable from @p from to @p destination, usable or not.
	/// @return The index, or 255 when there is none.
	[[nodiscard]] uint8_t getPatchCableIndex(PatchSource from,
	                                         deluge::instruments::classic::patch::CableTarget destination) const;
	/// @brief Delete cable @p c and its automation, then re-place the rest.
	void deletePatchCable(Sound& sound, ParamManager& paramManager, uint8_t c);
	void removeAllPatchingToParam(ModelStackWithParamCollection* modelStack, uint8_t p);
	bool isSourcePatchedToSomething(PatchSource s);
	bool isSourcePatchedToSomethingManuallyCheckCables(PatchSource s);
	bool doesParamHaveSomethingPatchedToIt(int32_t p);

	void setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) override;
	void grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) override;
	void generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
	                     bool shouldPingpong) override;
	void trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack, bool maySetupPatching) override;
	void shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount, int32_t effectiveLength) override;
	Error clone(ParamCollection*& result, bool copyAutomation, int32_t reverseDirectionWithLength = 0) const override;
	void stripAutomation() override;
	void flattenReverseAutomation(int32_t reverseDirectionWithLength) override;
	ParamManagerForTimeline* getParamManager();

	void writePatchCablesToFile(Serializer& writer, bool writeAutomation);
	void deleteAllAutomation(ModelStackWithParamCollection* modelStack) override;

	/// @brief The depth of the cable @p modelStack names. With @p allowCreation (the caller writes it) a missing cable
	/// is added through the mod matrix and recorded; otherwise a missing cable gives a null autoParam.
	/// @brief The cable @p paramId (its source and destination) names; a missing cable is made only through
	///        getAutoParamFromId, which records it.
	[[nodiscard]] AutoParam* findAutoParam(int32_t paramId) override;
	ModelStackWithAutoParam* getAutoParamFromId(ModelStackWithParamId* modelStack, bool allowCreation = false) override;
	static int32_t getParamId(deluge::instruments::classic::patch::CableTarget destination, PatchSource s);
	/// @brief The baseline cable @p c's depth lane is an offset from (ParamCollection::baselineOf() by its key).
	[[nodiscard]] int32_t baselineOfCable(int32_t c) {
		return baselineOf(getParamId(patchCables[c].destination, patchCables[c].from));
	}

	AutoParam* getParam(int32_t paramId);

	[[nodiscard]] deluge::players::SetKind kind() const override { return deluge::players::SetKind::CABLES; }
	/// @brief The summary's flags of the cable lane @p paramId: automated now, or neither automated nor interpolating.
	void noteCableAutomation(ParamCollectionSummary& summary, int32_t paramId, bool automatedBefore, bool automatedNow);
	void refreshAutomationFlags(ParamCollectionSummary& summary) override;

	bool isSourcePatchedToDestinationDescriptorVolumeInspecific(
	    PatchSource s, deluge::instruments::classic::patch::CableTarget destination);
	bool isAnySourcePatchedToParamVolumeInspecific(deluge::instruments::classic::patch::CableTarget destination);
	void grabVelocityToLevelFromMIDIInput(LearnedMIDI* midiInput);
	void grabVelocityToLevelFromMIDICable(deluge::midi::Device& cable);
	PatchCable* getPatchCableFromVelocityToLevel();

	const deluge::instruments::classic::audio::matrix::RoutedDestination* getDestinationForParam(int32_t p);
	/// @brief The compiled routing, as the matrix compiler reads it; empty when there is none.
	[[nodiscard]] deluge::instruments::classic::audio::matrix::PatchRouting routing() const {
		return compiled_ != nullptr ? compiled_->routing()
		                            : deluge::instruments::classic::audio::matrix::PatchRouting{};
	}
	/// @brief The routing setupPatching() last compiled, which the set's published snapshot shares.
	/// @return It, or nullptr before setupPatching(), after it found no memory, or after a drop of a usable cable.
	[[nodiscard]] const deluge::modulation::CompiledRouting* compiled() const { return compiled_; }

	/// @brief The cables compiled for the matrix evaluator; null when there is no compiled routing.
	[[nodiscard]] const deluge::instruments::classic::audio::matrix::Program* program() const {
		return compiled_ != nullptr ? compiled_->program() : nullptr;
	}
	/// @brief The sources any cable of @p scope reads, one bit per source; 0 with no compiled routing.
	[[nodiscard]] uint32_t sourcesPatchedToAnything(deluge::instruments::classic::audio::matrix::Scope scope) const {
		return compiled_ != nullptr ? compiled_->sources_patched(scope) : 0;
	}

	deluge::modulation::params::Kind getParamKind() const override {
		return deluge::modulation::params::Kind::PatchCable;
	}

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

	static void dissectParamId(uint32_t paramId, deluge::instruments::classic::patch::CableTarget* destination,
	                           PatchSource* s);

private:
	/// @brief Append a cable, growing the storage to fit it.
	/// @return The new cable, default-initialised; nullptr at kMaxNumPatchCables cables, or if out of memory.
	PatchCable* addCable();
	/// @brief Reorder the records and the cables together: position c takes the one previously at @p order[c].
	void permuteCables(std::span<const uint8_t> order);

	deluge::instruments::classic::CableRecords records_;

	std::vector<deluge::project::DocCableDepth> ownDepths_;
	/// Where the depth lanes are in the model (the owner's table), found again at each use; nullopt while the set
	/// holds its own (see relocateDepthsInto()).
	std::optional<deluge::bridge::ParamStoreHandle> treeDepths_;
	/// The clip's cables in edit order while the set has no owner's list to read (see bindCables()).
	std::vector<deluge::project::DocCable> ownCables_;
	/// Where the owner's cable list is in the model, found again at each use; nullopt until bindCables().
	std::optional<deluge::bridge::ParamStoreHandle> treeCables_;
	/// @brief The model's depth lanes the handle finds, to read, or nullptr.
	[[nodiscard]] const std::vector<deluge::project::DocCableDepth>* treeDepthList() const {
		return treeDepths_ ? treeDepths_->cableDepths() : nullptr;
	}
	/// @brief The model's cable list the handle finds, to read, or nullptr.
	[[nodiscard]] const std::vector<deluge::project::DocCable>* treeCableList() const {
		return treeCables_ ? treeCables_->cables() : nullptr;
	}
	/// @brief The model's depth lanes, to write (the handle's write path), or nullptr.
	[[nodiscard]] std::vector<deluge::project::DocCableDepth>* writableDepthList() const {
		return treeDepths_ ? treeDepths_->write_cable_depths() : nullptr;
	}
	/// @brief The model's cable list, to write (the handle's write path), or nullptr.
	[[nodiscard]] std::vector<deluge::project::DocCable>* writableCableList() const {
		return treeCables_ ? treeCables_->write_cables() : nullptr;
	}
	/// The derived cables followBaselines() last took (see listWithDerived()).
	std::vector<deluge::project::DocCable> derived_;
	/// The lanes of the derived cables: the set's own, never the model's (a clip holds only what it changes). Each is
	/// offset 0 until an edit makes its cable the clip's, which moves the lane into the model's table.
	std::vector<deluge::project::DocCableDepth> derivedDepths_;
	/// Set while setupPatching() rebuilds before its compile, which notes the structural edit for both.
	bool compiling_ = false;
	bool listChanged_ = false;
	std::bitset<kNumParamsForPatching> changedParams_;
	/// @brief [interaction] The cable list the set patches from: the model's the handle finds, else the set's own. On
	///        the render, which patches from the compiled records, a fault: counted, and empty.
	[[nodiscard]] std::vector<deluge::project::DocCable>& cables();
	[[nodiscard]] const std::vector<deluge::project::DocCable>& cables() const;
	/// @brief The list's entry for the cable from @p from to @p target, or end.
	std::vector<deluge::project::DocCable>::iterator listEntry(PatchSource from,
	                                                           deluge::instruments::classic::patch::CableTarget target);
	/// @brief Append a runtime cable for @p record, its lane kept if it has one. Records nothing in the list.
	PatchCable* appendRuntime(const deluge::instruments::classic::patch::CableRecord& record);
	/// The rebuild outside a compile: syncs polarities and appends the list's new cables, moving and removing none.
	bool takeListAdditions();
	/// @brief The compiled records changed: the set's snapshot takes them at the next publish.
	void publishRecords();
	/// @brief [interaction] The depth lanes: the model's the handle finds, else the set's own. On the render, which
	///        reads the published lanes, a fault: counted, and empty.
	std::vector<deluge::project::DocCableDepth>& depths();
	[[nodiscard]] const std::vector<deluge::project::DocCableDepth>& depths() const;
	/// @brief Whether @p lane is automated and no usable cable plays it (forEachDormantDepth's).
	[[nodiscard]] bool isDormant(const deluge::project::DocCableDepth& lane) const;
	/// @brief The lane of the depth of the cable from @p from to @p target, created empty if there is none.
	deluge::project::DocAutoParam& laneFor(PatchSource from, deluge::instruments::classic::patch::CableTarget target);
	/// @brief Call @p visit with each automated depth lane of the set's list no usable cable plays: a dormant
	/// controller's, whose route a linked clear removed (#5425's), which a clip's repeat or shift still moves.
	template <class Visit>
	void forEachDormantDepth(Visit&& visit);
	void eraseLane(PatchSource from, deluge::instruments::classic::patch::CableTarget target);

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
[[nodiscard]] inline deluge::instruments::classic::patch::CableRecord recordOf(const PatchCable& cable) {
	return {cable.from, cable.destination,
	        static_cast<deluge::instruments::classic::patch::CablePolarity>(cable.polarity)};
}
static_assert(std::to_underlying(Polarity::Unipolar)
              == std::to_underlying(deluge::instruments::classic::patch::CablePolarity::Unipolar));
static_assert(std::to_underlying(Polarity::Bipolar)
              == std::to_underlying(deluge::instruments::classic::patch::CablePolarity::Bipolar));
