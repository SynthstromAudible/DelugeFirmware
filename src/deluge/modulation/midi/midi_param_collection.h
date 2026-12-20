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

#pragma once

#include "base/function_ref.h"
#include "definitions_cxx.hpp"
#include "model/project_bridge/param_store_handle.h"
#include "modulation/midi/midi_param_vector.h"
#include "modulation/params/param.h"
#include "modulation/params/param_collection.h"
#include "processing/players/set_kind.h"
#include <cstddef>
import std.compat;

class Clip;
class Song;
class ModelStackWithParamCollection;
class Serializer;
class Deserializer;

namespace deluge::project {
struct DocParamSet;
struct DocMidiParam;
class DocAutoParam;
} // namespace deluge::project

class MIDIParamCollection final : public ParamCollection {
public:
	MIDIParamCollection(ParamCollectionSummary* summary);
	/// @brief Copy constructor (used by clone()).
	///
	/// Deep-copies `params` (each MIDIParam with its inline nodes_, the tree's live nodes when the source is bound) and
	/// leaves the clone unbound (domStore_ null): a cloned collection owns its nodes until separately bound.
	///
	/// @param other The collection to copy.
	MIDIParamCollection(MIDIParamCollection const& other);
	~MIDIParamCollection() override;
	/// @brief Seek each CC to @p pos; the first start after a load that can send them sends every automated CC
	///        (noteLaneRead()).
	void setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) override;
	/// @brief A load read a CC lane into this collection: the next playback start that can send sends each automated
	///        CC, changed or not (#5425's: what an external synth last received is unknown).
	void noteLaneRead() { unsentSinceLoad_ = true; }
	/// @brief Whether the next playback start that can send sends every automated CC (noteLaneRead()).
	[[nodiscard]] bool sendsEveryValueAtNextStart() const { return unsentSinceLoad_; }
	/// @brief Take away the lanes a preset gave (@p given: each CC and the value it was given) that still hold what
	///        they were given (no nodes, the same value): the clip is leaving the preset they came with. A lane edited
	///        since is the clip's own and stays.
	void withdrawPresetValues(std::span<const std::pair<uint8_t, int32_t>> given);
	void generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
	                     bool shouldPingpong) override;
	void trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack, bool maySetupPatching) override;
	void shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount, int32_t effectiveLength) override;
	void deleteAllAutomation(ModelStackWithParamCollection* modelStack) override;
	void grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) override;
	[[nodiscard]] AutoParam* findAutoParam(int32_t paramId) override;
	/// @brief [interaction] CC @p cc's lane, made (and a player playing the collection told) where @p allowCreation.
	/// @return The lane, or null where there is none and none may be made.
	AutoParam* laneForCC(int32_t cc, bool allowCreation);
	ModelStackWithAutoParam* getAutoParamFromId(ModelStackWithParamId* modelStack, bool allowCreation = true) override;
	static int32_t autoparamValueToCC(int32_t newValue);

	/// @copydoc ParamCollection::clone
	Error clone(ParamCollection*& result, bool copyAutomation, int32_t reverseDirectionWithLength = 0) const override;
	void stripAutomation() override;
	void flattenReverseAutomation(int32_t reverseDirectionWithLength) override;
	[[nodiscard]] deluge::players::SetKind kind() const override { return deluge::players::SetKind::CCS; }

	void writeToFile(Serializer& writer);
	int32_t moveAutomationToDifferentCC(int32_t oldCC, int32_t newCC, ModelStackWithParamCollection* modelStack);

	deluge::modulation::params::Kind getParamKind() const override { return deluge::modulation::params::Kind::Midi; }

	MIDIParamVector params;

	/// @brief No-op: each CC's nodes live inline in its MIDIParam (see MIDIParam::nodes_), because the
	///        MIDIParamVector reorders by CC and a positional shared store could not stay in sync.
	// TODO: bindDomStore() does nothing and domStore() always returns nullptr; delete both and their callers.
	void bindDomStore();
	/// @brief The bound DOM store (test / inspection accessor).
	/// @return Always nullptr: this collection is never bound to a shared positional store.
	deluge::project::DocParamSet* domStore();

	/// @brief Bind this collection's CC automation to the CC list of the model's param manager @p store names (the
	///        clip's tree slot), found again at each use.
	///
	/// Once bound, docForParam resolves a CC's nodes from the list's entry matching its cc (save and runtime edits
	/// share it) instead of the CC's inline `nodes_`. Matched by identity, not index, so a newly-learned CC's
	/// reorder of the MIDIParamVector is transparent.
	void bindTreeMidi(const deluge::bridge::ParamStoreHandle& store);
	/// @brief [interaction] Take the CCs the bound model list has and this collection lacks (none removed), telling a
	///        player playing the collection. A create-on-edit calls it so the write finds its lane before the publish.
	///        Transitional (P5-4a2c3b3, decision 5): the collection goes private with the automation view's move
	///        (P5-4a2c3c1), and the player reads the list.
	void takeListAdditions();
	/// @brief [interaction] Hold exactly the bound model list's CCs (added and removed), telling a player playing the
	///        collection: the structure-follow step's CC kind (modulation::followStructureNow). Transitional, as
	///        takeListAdditions().
	void followList();
	/// @brief The model's CC list this collection is bound to.
	/// @return The list, or nullptr if unbound or the model holds no manager for it.
	std::vector<deluge::project::DocMidiParam>* domMidi() { return boundList(); }
	[[nodiscard]] bool domStoreIsExternal() const override { return treeMidi_.has_value(); }

	/// @brief Resolve the node store of the CC at vector index @p i.
	/// @param i Index into `params`.
	/// @return The bound tree entry when bound to an external store, else the CC's inline `nodes_`.
	deluge::project::DocAutoParam* docForParam(int32_t i);
	/// @copydoc ParamCollection::docParamForId
	/// @note The paramId is the CC number.
	deluge::project::DocAutoParam* docParamForId(int32_t paramId) override;
	/// @copydoc ParamCollection::findDocParamForKey
	deluge::project::DocAutoParam* findDocParamForKey(int32_t paramId) override;
	/// @copydoc ParamCollection::readDocParamForKey
	[[nodiscard]] const deluge::project::DocAutoParam* readDocParamForKey(int32_t paramId) const override;
	/// @copydoc ParamCollection::forEachStoredLane
	void
	forEachStoredLane(deluge::base::function_ref<void(int32_t, const deluge::project::DocAutoParam&)> visit) override;
	/// @copydoc ParamCollection::forEachAppendedKey
	void forEachAppendedKey(ParamCollection& other, const ParamCollectionSummary& otherSummary,
	                        deluge::base::function_ref<void(int32_t)> visit) override;

private:
	/// DOM-owned node store (nullptr = unbound). RAII-freed with the collection.
	std::unique_ptr<deluge::project::DocParamSet> domStore_;

	/// Where the collection's CC list is in the model (the clip's tree slot), found again at each use; nullopt when
	/// this collection resolves its CCs inline. See bindTreeMidi().
	std::optional<deluge::bridge::ParamStoreHandle> treeMidi_;

	/// @brief The model's CC list the handle finds, to write (the handle's write path), or nullptr.
	[[nodiscard]] std::vector<deluge::project::DocMidiParam>* boundList() {
		return treeMidi_ ? treeMidi_->write_midi_params() : nullptr;
	}
	/// @brief The model's CC list the handle finds, to read, or nullptr.
	[[nodiscard]] const std::vector<deluge::project::DocMidiParam>* readList() const {
		return treeMidi_ ? treeMidi_->midiParams() : nullptr;
	}

	/// A load read a CC lane and no playback start has sent the automated CCs since (noteLaneRead()).
	bool unsentSinceLoad_ = false;

	/// @brief Send each automated CC's value, if @p clip plays on its output and the output sends in @p song.
	/// @return Whether any was sent.
	bool sendAutomatedValues(Clip& clip, Song& song);

	/// @brief The tree entry for @p cc in the bound external store. Never made here: a CC joins the model's list by a
	///        model edit (edits::midi_ccs) and the collection follows.
	/// @pre boundList() != nullptr.
	/// @param cc The CC number.
	/// @return The entry to write (copied first while an undo step holds it), or null where the list holds none.
	deluge::project::DocMidiParam* findDomMidi(uint8_t cc);
	/// @brief As findDomMidi(), to read: never copies.
	[[nodiscard]] const deluge::project::DocMidiParam* readDomMidi(uint8_t cc) const;
	/// @brief The current nodes for @p cc in the bound external store, to write.
	/// @param cc The CC number.
	/// @return The nodes, or nullptr if unbound or absent.
	deluge::project::DocAutoParam* findDomMidiNodes(uint8_t cc);
	/// @brief As findDomMidiNodes(), to read (copying live nodes when cloning a bound collection): never copies.
	[[nodiscard]] const deluge::project::DocAutoParam* readDomMidiNodes(uint8_t cc) const;

	void deleteAllParams(Action* action = NULL, bool deleteStorageToo = true);
};
