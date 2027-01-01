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
#include "definitions_cxx.hpp" // Error
#include "model/lane_change.h"
#include "modulation/params/cable_structure.h"
#include "modulation/params/param.h"
#include "processing/players/set_kind.h"
#include "project/lane_view.h"
#include "project/param_address.h"
#include "project/param_layers.h"

import std.compat;

class ParamManagerForTimeline;
class Sound;
class InstrumentClip;
class Action;
struct AutoParamState;
namespace deluge::project {
struct ParamNode;
}
class AutoParam;
class CopiedParamAutomation;
class TimelineCounter;
class Output;
class Clip;
class ModelStackWithAutoParam;
namespace deluge::bridge {
struct LaneTarget;
} // namespace deluge::bridge
namespace deluge::model {
class RowPublishing;
} // namespace deluge::model
class ModelStackWithParamId;
class ModelStackWithParamCollection;
class ParamCollectionSummary;
namespace deluge::project {
class DocAutoParam;
struct Baselines;
struct DocBaselines;
class Song;
} // namespace deluge::project
namespace deluge::modulation {
struct LaneSnapshot;
class LaneBatch;
class LanePublication;
class WorkingCopies;
} // namespace deluge::modulation
namespace deluge::players {
class Binding;
}

class ParamCollection {
public:
	ParamCollection(int32_t newObjectSize, ParamCollectionSummary* summary);
	/// @brief A copy of @p other's lanes' owner, with no snapshot of its own yet: the next walk of the song that plays
	/// it
	///        publishes one.
	ParamCollection(const ParamCollection& other);
	ParamCollection& operator=(const ParamCollection&) = delete;
	virtual ~ParamCollection();

	/// @brief Resolve the DOM node-store handle for the param identified by @p paramId (as carried on a
	///        ModelStackWithAutoParam).
	///
	/// Each concrete collection maps its own paramId to its store slot.
	///
	/// @param paramId The param id within this collection.
	/// @return The param's node store; nullptr by default.
	virtual deluge::project::DocAutoParam* docParamForId(int32_t paramId) { return nullptr; }

	/// @brief The node store docParamForId() would return, if the collection already holds one: it creates nothing.
	///
	/// The render's lookup (ModelStackWithAutoParam::doc()): a store the render grew could move under another tier
	/// reading it.
	/// @param key The param's key in this collection: a param set's runtime index, a cable set's packed cable word, a
	/// MIDI
	///            collection's CC (the ModelStack's paramId).
	/// @return The param's node store, or nullptr when it has none yet.
	virtual deluge::project::DocAutoParam* findDocParamForKey(int32_t key) { return nullptr; }
	/// @brief As findDocParamForKey(), to read: copies nothing an undo step holds.
	[[nodiscard]] virtual const deluge::project::DocAutoParam* readDocParamForKey(int32_t key) const { return nullptr; }

	/// @brief Whether this collection resolves params against an external (project-tree) DOM store rather than its
	///        own engine-inline storage.
	///
	/// When true, reaching docParamForId is legitimate lazy create-on-demand into the tree (a MIDI cc / patch cable
	/// not yet mirrored lands in the bound tree vector), not an engine fallback. The doc() totality gate counts only
	/// the false case (an owner still on engine-inline storage).
	///
	/// @return True if bound to an external store; false by default.
	[[nodiscard]] virtual bool domStoreIsExternal() const { return false; }

	/// @brief Deep-clone this collection into freshly-allocated memory (fallible).
	///
	/// Each concrete collection copy-constructs itself; @p copyAutomation false drops automation
	/// (stripAutomation) and a nonzero @p reverseDirectionWithLength flatten-reverses it (flattenReverseAutomation).
	///
	/// @param result                     Set to the clone on success.
	/// @param copyAutomation             Whether to keep the automation.
	/// @param reverseDirectionWithLength Loop length to flatten-reverse within; 0 for no reversal.
	/// @return Error::NONE on success, else the failure (e.g. Error::INSUFFICIENT_RAM).
	virtual Error clone(ParamCollection*& result, bool copyAutomation,
	                    int32_t reverseDirectionWithLength = 0) const = 0;

	/// @brief Empty every owned automation node vector (for a "copy structure, drop automation" clone). Default: no-op.
	virtual void stripAutomation() {}
	/// @brief Which of its lanes @p summary flags automated, found again from the lanes: after an edit that wrote
	///        their nodes directly (a lane record replayed). A set that flags nothing by lane keeps its flags.
	virtual void refreshAutomationFlags(ParamCollectionSummary& /*summary*/) {}
	/// @brief Reverse every owned param's automation in place (flatten-reversing on clone). Default: no-op.
	/// @param reverseDirectionWithLength The loop length to reverse within.
	virtual void flattenReverseAutomation(int32_t reverseDirectionWithLength) {}

	virtual void setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed);

	virtual void grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) = 0;
	virtual void generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
	                             bool shouldPingpong) = 0;
	virtual void trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack, bool maySetupPatching) = 0;
	virtual void shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount,
	                               int32_t effectiveLength) = 0;
	virtual void deleteAllAutomation(ModelStackWithParamCollection* modelStack) = 0;
	/// @brief A lane of this set changed: forwards to deluge::model::onLaneChanged, which makes what follows. Watch the
	///        heck out! This might delete the AutoParam in question.
	void notifyParamModifiedInSomeWay(const deluge::bridge::LaneTarget& lane, const deluge::model::LaneChange& change);
	/// @brief Which kind of set this is (a player's slot layout and a change's reactions follow it).
	[[nodiscard]] virtual deluge::players::SetKind kind() const { return deluge::players::SetKind::UNPATCHED; }
	/// @brief Whether this is a ParamSet (whose summary bits a change sets); a collection that is not has none.
	[[nodiscard]] virtual bool isParamSet() const { return false; }
	/// @brief [interaction] This collection's lane @p paramId, found and never made: no engine stack is needed.
	/// @return The lane, or null where this collection holds none (a CC or a cable not made yet, an id out of range).
	[[nodiscard]] virtual AutoParam* findAutoParam(int32_t paramId) = 0;
	virtual ModelStackWithAutoParam* getAutoParamFromId(
	    ModelStackWithParamId* modelStack,
	    bool allowCreation = false) = 0; // You must not pass this any child class of ModelStackWithThreeMoreThings
		                                 // (wait why again?). May return NULL

	/// @brief Whether lane @p key interpolates in float (tempo): those that need more accuracy or have a small range.
	/// @brief A ping-pong turned the clip round: its player turns too, and the set steps at its next advance.
	void notifyPingpongOccurred(ModelStackWithParamCollection* modelStack);
	virtual deluge::modulation::params::Kind getParamKind() const = 0;

	/// @brief [interaction] Call @p visit with each of this collection's lanes, nodes or not, by its paramId (the key
	///        its published snapshot is searched by), in any order.
	virtual void
	forEachStoredLane(deluge::base::function_ref<void(int32_t, const deluge::project::DocAutoParam&)> visit) {}
	/// @brief [interaction] Call @p visit with each of this collection's lanes that has nodes, by its paramId, in any
	///        order.
	void forEachLane(deluge::base::function_ref<void(int32_t, const deluge::project::DocAutoParam&)> visit);
	/// @brief [interaction] Call @p visit with every lane's key and base, nodes or not: a set's params by param id, a
	///        cable set's cables by the paramId of their source and destination (which no reordering changes), a CC
	///        collection's CCs by CC number; each with the baseline it is an offset from.
	void forEachBase(deluge::base::function_ref<void(int32_t key, int64_t clip_offset, int32_t baseline)> visit);
	/// @brief [interaction] The owner whose baselines this collection's lanes are offsets from, in @p model's
	///        baselines; a collection with none holds its values over baseline 0. A copy takes its source's.
	void setBaselineOwner(const deluge::project::Song* model, deluge::project::OwnerId owner) {
		model_ = model;
		baselineOwner_ = owner;
	}
	/// @brief The baselines this collection's lanes are offsets from, or null (baseline 0): its song's, read at each
	///        use.
	[[nodiscard]] const deluge::project::Baselines* baselineTable() const;
	/// @brief [interaction] This collection's baselines, its owner's table looked up once: a walk over every base reads
	///        each with one lookup in that table. Valid until the owner's baselines are next written.
	struct BaselineReader {
		const deluge::project::DocBaselines* table{}; ///< the owner's, or null: every baseline reads 0
		deluge::project::ParamSpace space{};
		deluge::modulation::params::Kind kind{};
		/// @return Lane @p key's baseline: a cable's its route's amount, 0 where the table holds none.
		[[nodiscard]] int32_t of(int32_t key) const;
	};
	/// @return A reader of this collection's baselines in its song's model, or one reading 0 with no model.
	[[nodiscard]] BaselineReader baselineReader() const;
	/// @brief The owner whose baselines those are (meaningless while baselineTable() is null).
	[[nodiscard]] const deluge::project::OwnerId& baselineOwner() const { return baselineOwner_; }
	/// @brief Whether this collection's lanes are offsets from @p owner's baselines in @p model.
	[[nodiscard]] bool hasBaselineOwner(const deluge::project::Song* model,
	                                    const deluge::project::OwnerId& owner) const {
		return model_ == model && model_ != nullptr && baselineOwner_ == owner;
	}
	/// @brief [interaction] The baseline lane @p key is an offset from: its owner's for its param, route or CC; 0 with
	///        no owner.
	[[nodiscard]] int32_t baselineOf(int32_t key);
	/// @brief [interaction] Lane @p key's frame: its baseline, over every param's full range.
	[[nodiscard]] deluge::project::LaneFrame frameOf(int32_t key) {
		return {.baseline = baselineOf(key), .range = paramRange()};
	}
	/// @brief The range every param of this collection plays within: a cable set's depths, else the full int32 range.
	[[nodiscard]] deluge::project::ParamRange paramRange() {
		return getParamKind() == deluge::modulation::params::Kind::PatchCable ? deluge::project::kCableDepthRange
		                                                                      : deluge::project::kFullRange;
	}
	/// @brief [interaction] Make this collection's lanes offsets from @p owner's baselines in @p model, each value
	///        kept: every clip offset moves by its old baseline less its new.
	void rebaseTo(const deluge::project::Song* model, deluge::project::OwnerId owner);

	/// @brief [interaction] What a snapshot of this collection holds beside its lanes.
	/// @return A sound's cable set's routing and records; nothing for any other collection.
	[[nodiscard]] virtual deluge::modulation::CableStructure cableStructure() const { return {}; }

	/// @brief [render] or [interaction] Call @p visit with the key of each lane of this collection that a repeat of
	///        @p other, a collection of the same kind, appends to: each lane @p other has to repeat. Reads no lane.
	/// @param otherSummary @p other's summary: its flags say which of its lanes a ParamSet or PatchCableSet repeats.
	virtual void forEachAppendedKey(ParamCollection& other, const ParamCollectionSummary& otherSummary,
	                                deluge::base::function_ref<void(int32_t)> visit) {}
	/// @brief [interaction] Lane @p paramId of this collection to append a repeat to, made where the collection makes
	///        its lanes as they are first written.
	/// @return It, or nullptr when this collection has no such lane.
	virtual deluge::project::DocAutoParam* laneToAppendTo(int32_t paramId) { return findDocParamForKey(paramId); }

	/// @brief [interaction] Call @p visit with each of this collection's lanes as a repeat of @p other appended at
	///        @p oldLength would leave them, changing none: a lane the repeat changes as a copy with the repeat
	///        appended, the rest as they are, each with nodes, by the key forEachLane() gives it.
	void forEachLaneAppended(ParamCollection& other, const ParamCollectionSummary& otherSummary, int32_t oldLength,
	                         int32_t reverseThisRepeatWithLength, bool pingpongingGenerally,
	                         deluge::base::function_ref<void(int32_t, const deluge::project::DocAutoParam&)> visit);

	/// @brief [render] or [interaction] Lane @p paramId as it plays: on the render the published lane (a lane being
	///        recorded its working copy), framed by the published baselines, and nothing before the first publish
	///        (counted); on the interaction tier the model's. A lane with no nodes is an empty view with base 0; every
	///        reader of one stops there.
	deluge::project::LaneView playedLane(int32_t paramId);

	/// @brief [render] The snapshot the render plays this collection's lanes from; nullptr before its first. A batch's
	///        take writes it (modulation::LaneBatch), and a loop end's swap. The interaction tier reads it too, with
	///        the render running (a direct build, a reclaim, a give-back that finds no room): a take or a swap only
	///        ever replaces it with a snapshot the interaction tier keeps alive until it reclaims the one replaced, so
	///        either value read is alive and was played.
	[[nodiscard]] const deluge::modulation::LaneSnapshot* played() const {
		return played_.load(std::memory_order_acquire);
	}
	/// @brief [interaction] The newest snapshot of this collection's lanes: the one the render plays, or the one it
	///        will play once it takes what the interaction tier last published; nullptr before the first.
	[[nodiscard]] const deluge::modulation::LaneSnapshot* newest() const { return newest_; }
	/// @brief [interaction] Counted at each change of newest(): a repeat or a spare built against this collection's
	///        lanes is built again once it changes, not once the render takes the change.
	[[nodiscard]] uint32_t newestPublications() const { return newestPublications_; }

	/// @brief [render] or [interaction] Counted at each change of either snapshot: a build of the newest, a take or a
	///        swap of the played. A change says the lanes a tier reads may have changed; the render reading it after a
	///        build only refreshes its player from the same played lanes.
	[[nodiscard]] uint32_t publications() const { return publications_.load(std::memory_order_acquire); }
	/// @brief Changes anywhere to what any set plays (a publish, a staged swap, a working copy made or dropped): one
	///        number the render reads once a block before looking at each set.
	[[nodiscard]] static uint32_t anySetChanges() { return anySetChanges_.load(std::memory_order_acquire); }
	static void noteSetChanged() { anySetChanges_.fetch_add(1, std::memory_order_release); }

	/// @brief Which collection this is, of all made since boot: a request made on the render names it by this and its
	///        address, so a collection made later at the same address is not taken for it.
	[[nodiscard]] uint32_t serial() const { return serial_; }
	/// @brief The player bound to this collection's published set, told before the collection goes. The render reads
	///        it unheld (a batch's take schedules through it), so it changes only on the render or with the render held
	///        off, as setBinding() does.
	[[nodiscard]] deluge::players::Binding* binding() const { return binding_; }
	/// @brief [render], or [interaction] with the render held off (a bind's section): record @p binding as the player
	///        reading this set (nullptr: none).
	void setBinding(deluge::players::Binding* binding) {
		binding_ = binding;
		playedByPlayers_ = playedByPlayers_ || binding != nullptr;
	}
	/// @brief [render] Whether this collection's row has gone while a published row table may still name it: a bind
	///        skips it, and its memory waits for a table that names it no longer (model::RowPublishing::retire_set).
	[[nodiscard]] bool gone() const noexcept { return gone_.load(std::memory_order_acquire); }
	/// @brief [interaction] A melodic row's set named by a row table @p by (its song's publishing) published: when its
	///        row goes, it is retired there, not freed at once (ParamManager).
	void mark_row_tabled(deluge::model::RowPublishing& by) noexcept { tabledBy_ = &by; }
	/// @return Whether a published row table may name this set.
	[[nodiscard]] bool row_tabled() const noexcept { return tabledBy_ != nullptr; }
	/// @return The publishing whose tables may name this set (null: none), which may be gone since
	///         (model::RowPublishing::is_live()).
	[[nodiscard]] deluge::model::RowPublishing* tabled_by() const noexcept { return tabledBy_; }
	/// @brief [interaction], the render held off: this set's row has gone. Its player lets go of it first.
	void mark_gone() noexcept;
	/// @brief [interaction] Where a gone set waits in its song's publishing for the batch that lets it go
	///        (model::RowPublishing::retire_set): linked through the set itself, so retiring one allocates nothing.
	struct RetireLink {
		ParamCollection* next{}; ///< the set retired before this one
		uint32_t after{};        ///< the first batch (RowBatch::serial) whose take lets it go
	};
	[[nodiscard]] RetireLink& retire_link() noexcept { return retireLink_; }
	/// @brief Cut the countdown to this collection's next event short, and its player's to the set it plays it in.
	void scheduleNow();
	/// @brief A player no longer plays this set, which it last played at @p pos of a loop @p length long: where a
	///        reader finds its values (its lanes there) now no player plays it.
	void notePlayedTo(int32_t pos, int32_t length, bool reversed) { notePositioned(pos, length, reversed); }
	/// @brief [interaction] A seek or grab of this set, no player playing it, put it at @p pos of a loop @p length
	///        long, played @p reversed or not: where a reader finds its automated lanes' values.
	void notePositioned(int32_t pos, int32_t length, bool reversed) {
		lastPlayedPos_ = pos;
		lastPlayedLength_ = length;
		lastPlayedReversed_ = reversed;
		positioned_ = true;
	}
	/// @brief Whether a player played this set or a seek or grab positioned it: its automated lanes read there.
	[[nodiscard]] bool positioned() const { return positioned_ || playedByPlayers_; }
	[[nodiscard]] int32_t lastPlayedPos() const { return lastPlayedPos_; }
	[[nodiscard]] int32_t lastPlayedLength() const { return lastPlayedLength_; }
	[[nodiscard]] bool lastPlayedReversed() const { return lastPlayedReversed_; }
	/// @brief Whether a player has ever been bound to this set: a sound family's, which its manager no longer steps.
	[[nodiscard]] bool playedByPlayers() const { return playedByPlayers_; }

	/// @brief [render] or [interaction] Whether any of this collection's lanes is being recorded into a working copy
	///        (modulation/automation/working_copies.h).
	[[nodiscard]] bool hasWorkingCopies() const { return workingCopies_ != 0; }
	/// @brief How many times a working copy of one of its lanes was made or dropped (wrapping): what plays changed.
	[[nodiscard]] uint32_t workingCopyChanges() const { return workingCopyChanges_; }

	const int32_t objectSize;

private:
	friend class deluge::modulation::LanePublication;
	friend class deluge::modulation::LaneBatch;
	friend class deluge::modulation::WorkingCopies;
	/// @brief [interaction] Lane @p key's baseline in the model, uncounted: baselineOf() without the render-read count,
	///        for the publication's walk over every base.
	[[nodiscard]] int32_t modelBaseline(int32_t key) const;
	/// [render] The snapshot the render plays, which it reads once per collection event: see played(). Atomic for the
	/// interaction tier's reads of it.
	std::atomic<deluge::modulation::LaneSnapshot*> played_{nullptr};
	/// [interaction] See newest(): played_, or a snapshot the render has still to take.
	const deluge::modulation::LaneSnapshot* newest_ = nullptr;
	uint32_t newestPublications_ = 0; ///< [interaction] see newestPublications()
	/// [render] An arrangement take's next repeat, which a batch's take installs and its loop end swaps in; atomic for
	/// the interaction tier's audit of it.
	std::atomic<deluge::modulation::LaneSnapshot*> next_repeat_{nullptr};
	/// [render] The TakeRepeats::appended the next repeat was built for: a loop end swaps it in only for that repeat.
	uint32_t nextRepeatFor_ = 0;
	/// [render] -> [interaction] The snapshot a loop end's swap replaced, for the interaction tier to reclaim: the
	/// render writes it only while it is empty.
	std::atomic<deluge::modulation::LaneSnapshot*> handed_back_{nullptr};
	/// [interaction] The source collection's newestPublications() when the last next repeat was built: one built from
	/// other source lanes is built again.
	uint32_t stagedAgainst_ = 0;
	/// [interaction] Whether a next repeat was built since newest() last changed: a change of this collection's own
	/// lanes builds it again.
	bool repeatBuilt_ = false;
	/// [interaction] or [render] Counted at each snapshot published or swapped in: unlike the snapshot's address, never
	/// the same for two snapshots.
	std::atomic<uint32_t> publications_{0};
	static inline std::atomic<uint32_t> anySetChanges_{0};
	/// [interaction] Marked changed since the job last settled: the next walk of the song republishes it.
	bool lanesDirty_ = false;
	uint32_t serial_; ///< see serial()
	/// [interaction] -> [render] The working copies of this collection's lanes, changed with the render held off.
	uint8_t workingCopies_ = 0;
	uint32_t workingCopyChanges_ = 0;
	/// The song whose baselines this collection's lanes are offsets from (see setBaselineOwner()); none: baseline 0.
	const deluge::project::Song* model_{};
	deluge::project::OwnerId baselineOwner_{};
	/// The player reading this set; a copy starts with none.
	deluge::players::Binding* binding_{};
	bool playedByPlayers_{};
	deluge::model::RowPublishing* tabledBy_{}; ///< see tabled_by()
	std::atomic<bool> gone_{false};            ///< see gone()
	RetireLink retireLink_;                    ///< see retire_link()
	bool positioned_{};
	int32_t lastPlayedPos_{};
	int32_t lastPlayedLength_{2147483647};
	bool lastPlayedReversed_{};
};
