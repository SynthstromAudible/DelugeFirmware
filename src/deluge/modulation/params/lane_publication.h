/*
 * Copyright © 2026 Synthstrom Audible Limited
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
#include "definitions.h"
#include "modulation/params/cable_structure.h"
#include "modulation/params/lane_batch.h"
#include "modulation/params/lane_snapshot.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_layers.h"

import std.compat;

class Song;
class ParamCollection;
class ParamManagerForTimeline;

namespace deluge::project {
class DocAutoParam;
}

/// Lanes as the render plays them. Outside record mode the render reads each collection's lanes from an immutable
/// snapshot the interaction tier builds at each job's end and hands over in the song's batch (LaneBatch): a block plays
/// a job's lanes with its rows, or neither. It reads no model lane and writes none.
namespace deluge::modulation {

struct LaneSnapshot;

#if ALPHA_OR_BETA_VERSION
/// Collections that went on the render, whose snapshots were left unfreed: only the interaction tier counts a lane's
/// holders. Must stay 0.
extern uint32_t renderLaneReleases;
/// Lanes, bases and baselines the render read with no published snapshot to read them from (it read the model, or
/// nothing): must stay 0.
extern uint32_t renderUnpublishedReads;
/// Collections whose published snapshot differed from the model after a publish (its lanes, a base or nodes): must
/// stay 0.
extern uint32_t staleLanes;
/// Snapshots that could not be built (out of memory): the previous one stayed published.
extern uint32_t publishFailures;
/// Writes the render made to a model lane: must stay 0.
extern uint32_t renderModelWrites;
/// Reads the render made of a lane or a param store in the model (ModelStackWithAutoParam::doc(), a param store
/// handle's lookup): a fault, which must stay 0.
extern uint32_t renderModelReads;
/// The render's lane requests that found the queue full and were dropped: must stay 0.
extern uint32_t laneRequestOverflows;
/// Param collections the render made: must stay 0.
extern uint32_t renderMadeCollections;
#endif

#ifdef DELUGE_HOST
/// @return Host builds: the DirectInstall installs of a collection the render may be reading: one Held installed with
///         the render not held, or one Unreached that a batch handed over to the render names.
///         Must stay 0: the golden harness fails a run on any (LANE-DIRECT-INSTALL).
[[nodiscard]] uint32_t directInstallsInReach() noexcept;
/// @return Host builds: how many lane or next-repeat entries a collection's going dropped, held for the next batch or
///         waiting in a handed-over one.
[[nodiscard]] uint32_t laneEntriesDropped() noexcept;
#endif

/// @brief [render] or [interaction] Count a read the render made with no published snapshot, if on the render.
void noteRenderUnpublishedRead();
/// @brief [render] Count a read the render made of a lane or param store in the model: a fault. An
///        ALPHA_OR_BETA_VERSION device image freezes on it.
void noteRenderModelRead();

/// @brief [render] or [interaction] Count a write to a model lane, if made on the render.
void noteRenderLaneWrite();

/// Lanes visited as ParamCollection::forEachLane() visits a collection's: each with nodes, by its paramId.
using LaneVisit = deluge::base::function_ref<void(int32_t, const project::DocAutoParam&)>;
/// A set of lanes: called with a visit, it visits each.
using LaneSource = deluge::base::function_ref<void(LaneVisit)>;
/// Bases visited as ParamCollection::forEachBase() visits a collection's: every lane's, by its key, with its baseline.
using BaseVisit = deluge::base::function_ref<void(int32_t key, int64_t clip_offset, int32_t baseline)>;
/// A set of bases: called with a visit, it visits each.
using BaseSource = deluge::base::function_ref<void(BaseVisit)>;

/// One of a collection's stored lanes as a publish reads it: its key, the lane, its clip offset and its baseline.
struct LaneRow {
	int32_t key;
	const project::DocAutoParam* lane;
	int64_t clip_offset;
	int32_t baseline;
};

/// @brief [interaction] Read @p collection once into @p rows: one row per stored lane (ParamCollection::
///        forEachStoredLane), its baseline read from the owner's table looked up once, sorted by key. The rows are
///        valid until the collection's lanes or its owner's baselines are next written.
void gatherRows(ParamCollection& collection, std::vector<LaneRow>& rows);

/// @brief [interaction] A snapshot of @p rows (sorted by key): every row's base, and an entry for each row whose lane
///        has nodes, sharing each lane @p old holds unchanged and copying the rest. Not published: publish it, or free
///        it with discardSnapshot().
/// @return It, or nullptr when out of memory (the lanes it would have shared stay as they were).
LaneSnapshot* buildSnapshot(std::span<const LaneRow> rows, const LaneSnapshot* old, CableStructure cables,
                            project::ParamRange range);

/// @brief [interaction] A snapshot of the lanes @p lanes visits and the bases @p bases visits, holding @p cables and
///        played within @p range, sharing each lane @p old holds unchanged and copying the rest. Not published:
///        publish it, or free it with discardSnapshot().
/// @return It, or nullptr when out of memory.
LaneSnapshot* buildSnapshot(LaneSource lanes, BaseSource bases, const LaneSnapshot* old, CableStructure cables = {},
                            project::ParamRange range = project::kFullRange);
/// @brief [interaction] Free @p snapshot, which the render cannot reach: each of its lanes goes with the last snapshot
///        holding it.
void discardSnapshot(const LaneSnapshot* snapshot);

/// @brief [interaction] Compare every published collection's snapshot with its model: the same lanes, each with the
///        same base and nodes.
/// @return The collections that differ.
int32_t checkPublished(Song& song);

/// @brief [render] Outside record mode the render may not write a lane's base: it plays @p value now, and asks the
///        interaction tier to make @p value the base of lane @p paramId before its next job -- if the base is still
///        @p seen, so a base written since is kept.
void requestLaneBase(ParamCollection& collection, int32_t paramId, int32_t seen, int32_t value);
/// @brief [render] Lane @p paramId's last node, at @p pos, is at or past the length the lane plays to: the render plays
///        the lane without it, and asks the interaction tier to erase it before its next job, if the lane still ends
///        with a node at @p pos.
void requestStrayNodeErased(ParamCollection& collection, int32_t paramId, int32_t pos);
/// @brief [interaction] Do the render's lane requests, each only if the current song still plays its collection.
///        Called by deluge::playback::applyRenderRequests().
void applyLaneRequests();

/// @brief [interaction] @p collection's lanes may have changed: it republishes at the next publish point. Every path
///        that hands out a collection's lane to write, or rebinds its store, marks it. On the render it marks nothing:
///        the render reached a lane in the model, which is counted (noteRenderUnpublishedRead()).
void markLanesChanged(ParamCollection& collection);
/// @brief [interaction] As markLanesChanged() for each collection of @p owner in @p song that holds @p space's lanes
///        (found through players::AddressIndex): an expression or arp space its one set, an engine or MIDI CC space
///        the owner's other sets. Nothing where @p song holds no such owner.
void markLanesChanged(::Song& song, const project::OwnerKey& owner, project::ParamSpace space);
/// @brief [interaction] As markLanesChanged() for every collection of @p owner in @p song the engine plays, each one's
///        automated flags found again from its lanes: after an edit of its lanes all at once. Nothing where @p song
///        holds no such owner.
void markLanesChanged(::Song& song, const project::OwnerKey& owner);
/// @brief [interaction] endTake() on every collection of @p owner in @p song the engine plays: before an edit of its
///        lanes all at once. Nothing where @p song holds no such owner.
void endTakes(::Song& song, const project::OwnerKey& owner);
/// @brief [interaction] Republish every collection marked changed whose lanes differ from its snapshot. A publish
///        point: nothing happens on the render, while a section holds the render off (the build allocates), or inside
///        an operation.
/// @param settle Whether the job is done with its lanes (the app loop, after each job): the marks are cleared. At an
///        operation's end they stay, so a write through a lane still held is published at the next point.
void publishDirtyLanes(bool settle = false);

/// @brief [interaction] First or fresh snapshots for collections the song batch does not carry, built off any hold (the
///        build allocates) and installed at once, where the render's reach of them begins: a song not yet current, a
///        spare before its hand-over, a set a bind reaches first, the sample preview. A collection the render already
///        reaches is not installed here: its lanes ride the batch, with the rows the same operations changed.
class DirectInstall {
public:
	/// Where install() runs.
	enum class Reach : uint8_t {
		Unreached, ///< out of the render's reach: a song not yet current, a spare, a clone
		Held,      ///< inside a section holding the render off, where its reach of them begins
	};

	DirectInstall() = default;
	/// What was built and not installed is freed: the render never reached it.
	~DirectInstall();
	DirectInstall(const DirectInstall&) = delete;
	DirectInstall& operator=(const DirectInstall&) = delete;

	/// @brief [interaction] Build @p collection's snapshot, where the one the render plays is not its lanes, and room
	///        to retire what it replaces (allocates: no section may hold the render off).
	/// @param manager The manager that schedules @p collection: the install brings its next event forward.
	/// @return False when out of memory: nothing is built for it, and the render plays what it did.
	bool build(ParamCollection& collection, ParamManagerForTimeline& manager);
	/// @brief [interaction] As build(ParamCollection&, ParamManagerForTimeline&), for each of @p manager's collections.
	/// @return False when out of memory for any: the others are built.
	bool build(ParamManagerForTimeline& manager);
	/// @brief [interaction] Install each snapshot built, in place of what the render played, and drop what is held or
	///        waits for its collection (older than it). Allocates nothing.
	/// @param reach Held only inside a section that holds the render off; Unreached only where the render reaches
	///        none of the collections (directInstallsInReach() counts either broken).
	void install(Reach reach) noexcept;

private:
	struct Entry {
		ParamCollection* collection;
		ParamManagerForTimeline* manager;
		LaneSnapshot* snapshot;
	};
	std::vector<Entry> entries_;
};

/// @brief [interaction] Build and install, out of the render's reach, each collection of @p manager: a spare before its
///        hand-over, a clone before its bind.
/// @return False when out of memory for any (what was built is installed), or when an install may not happen now (on
///         the render, or with a section holding it off).
bool installUnreached(ParamManagerForTimeline& manager);

/// @brief [interaction] The collections of @p song holding a next repeat, or a snapshot a swap handed back.
int32_t stagedSnapshotsLeft(Song& song);

/// @brief [interaction] Install every collection of @p song before it is handed to the render, with no hold: a song not
///        yet current is reached by no walk after an edit or a job, nor by the render. The current song's lanes ride
///        its batch: E498 for it.
/// @return False when out of memory: those collections are read in the model until a later walk publishes them.
bool publishSongLanes(Song& song);
/// @brief [interaction] As publishSongLanes(Song&).
/// @param collections Set to how many collections @p song plays: those the publish visited (0 when it may not
///        publish now).
bool publishSongLanes(Song& song, uint32_t& collections);

/// @brief [interaction] Builds the open operation's lanes and refreshes its topology now, where its model is whole
///        again before the outermost LaneOperation ends: an undo's walk done, before the playback mode re-reads the
///        song. The engine sets follow its structural edits here. Its lanes are held for the job's batch, which hands
///        them over with its rows; the outermost operation still builds whatever changes after.
void publishOperationNow();

/// @brief [interaction] Whether a LaneOperation is open: its end builds the lanes and refreshes the topology.
[[nodiscard]] bool laneOperationOpen() noexcept;

/// @brief [interaction] A whole operation on the model -- an Edit applied, an undo or redo -- whose lanes the outermost
///        one builds when it ends, held for the job's batch: between its steps a collection's storage may be
///        mid-change.
class LaneOperation {
public:
	LaneOperation();
	~LaneOperation();
	LaneOperation(const LaneOperation&) = delete;
	LaneOperation& operator=(const LaneOperation&) = delete;
};

/// How the interaction tier publishes collections' lanes; the parts ParamCollection's private state is for.
class LanePublication {
public:
	/// @brief [render] or [interaction] A collection was made: the next publish point walks the song for it.
	static void made(ParamCollection& collection);
	/// @brief [render] or [interaction] A collection is going, out of the render's reach: its snapshot and lanes are
	///        freed.
	static void gone(ParamCollection& collection);
	/// @brief [interaction] As markLanesChanged().
	static void mark(ParamCollection& collection);
	/// @brief [interaction] As publishDirtyLanes().
	static void publishDirty(bool settle);
	/// @brief [interaction] As checkPublished().
	static int32_t check(Song& song);
	/// @brief [interaction] As stagedSnapshotsLeft().
	static int32_t stagedLeft(Song& song);

	/// @brief [interaction] Drop @p collection's next repeat: the next batch's take clears the one the render holds.
	///        What the render's last swap handed back is reclaimed first.
	/// @return False when out of memory to note it: the next restage drops it again.
	static bool dropRepeat(ParamCollection& collection);
	/// @brief [interaction] Whether @p collection's next repeat was built since its own lanes last changed, while its
	///        source collection's newestPublications() were @p sourcePublications.
	static bool stagedAgainst(const ParamCollection& collection, uint32_t sourcePublications);
	/// @brief [interaction] Build @p collection's next repeat: a snapshot of @p lanes, sharing its newest snapshot's
	///        unchanged lanes, which the next batch hands over for the render to swap in at the take's loop end. What
	///        the render's last swap handed back is reclaimed first.
	/// @param sourcePublications The source collection's newestPublications() when the lanes were built from it.
	/// @param builtFor The take's TakeRepeats::appended: the repeat it is built for.
	/// @return False when out of memory: nothing is built.
	static bool stage(ParamCollection& collection, LaneSource lanes, uint32_t sourcePublications, uint32_t builtFor);
	/// @brief [render] Whether @p collection holds a next repeat built for repeat @p appended that it can swap in.
	static bool canSwap(const ParamCollection& collection, uint32_t appended);
	/// @brief [render] Play @p collection's next repeat; the snapshot it replaces is handed back for the interaction
	///        tier to reclaim.
	static void swap(ParamCollection& collection);

	/// @return [interaction] Whether lanes or next repeats are held for the next batch.
	[[nodiscard]] static bool holding() noexcept;
	/// @brief [interaction] What is held for the next batch, sealed for its take, the hold left empty.
	/// @throws std::bad_alloc; what is held stays.
	[[nodiscard]] static LaneBatch handOver();
	/// @brief [interaction] @p lanes were handed over in a batch the render may not have taken yet: a collection that
	///        goes withdraws its entries from them until they are forgotten. Every song's batch that carries lanes is
	///        tracked, a song swapped out's among them; one that carries none is not.
	static void handedOver(LaneBatch& lanes) noexcept;
	/// @brief [interaction] @p lanes, of a batch for @p song withdrawn untaken or never handed over, held again for the
	///        next batch: a collection held since keeps its newer snapshot and next repeat. A song no longer current
	///        holds nothing: its lanes go, as untaken().
	static void giveBack(LaneBatch&& lanes, const Song& song) noexcept;
	/// @brief [interaction] Drop what is held for a song other than @p song, which is about to publish its batch, as
	///        untaken().
	static void dropHeldNotOf(const Song& song) noexcept;
	/// @brief [interaction] @p lanes go, untaken: each snapshot is freed, and a collection whose newest it was plays on
	///        what the render plays, marked for the next walk to build again; a next repeat's take restages it.
	static void untaken(LaneBatch& lanes) noexcept;
	/// @brief [interaction] @p lanes are going: they name no waiting batch any more.
	static void forget(LaneBatch& lanes) noexcept;
	/// @brief [interaction] Retires what the take of @p lanes, the batch the render plays, displaced: at each publish
	///        point, as the batch a take displaces is, so a settled song keeps no snapshot it replaced. Not yet taken,
	///        or no room to retire into: nothing, and the batch frees them when it goes.
	static void retireDisplaced(const LaneBatch& lanes) noexcept;

private:
	friend class DirectInstall;

	/// @brief Drop what is held for a song other than the current one (as untaken()), before holding the current
	///        song's.
	static void holdForCurrentSong() noexcept;
	/// @brief Republish every collection marked changed, as publishDirty().
	static void walkDirty(bool settle);
	/// @brief Build @p collection's snapshot, if its lanes differ from its newest, and hold it for the next batch.
	/// @return False when out of memory: the newest snapshot stays.
	static bool publish(ParamCollection& collection);
	/// @brief A snapshot of @p collection's lanes, where the one the render plays is not them, for DirectInstall.
	/// @return It, null where the render plays its lanes, or nothing when out of memory.
	static std::optional<LaneSnapshot*> buildDirect(ParamCollection& collection);
	/// @brief Install @p snapshot as @p collection's played and newest, as DirectInstall::install().
	static void installDirect(ParamCollection& collection, ParamManagerForTimeline& manager,
	                          LaneSnapshot* snapshot) noexcept;
	/// @brief Reclaim the snapshot the render's last swap handed back for @p collection.
	/// @return False when out of room to retire it: it stays.
	static bool reclaim(ParamCollection& collection);
	/// @brief @p collection's newest snapshot is now @p snapshot.
	static void newer(ParamCollection& collection, const LaneSnapshot* snapshot) noexcept;
	/// @brief Drop what is held or waits for @p collection, which is going or installs directly; the caller holds the
	///        render off where a waiting batch names it.
	/// @return How many entries it dropped.
	static uint32_t withdraw(ParamCollection& collection) noexcept;
	/// @return Whether a waiting batch names @p collection.
	[[nodiscard]] static bool waitingNames(const ParamCollection& collection) noexcept;
	/// @brief Whether @p collection's snapshot holds exactly its lanes: false, too, when out of memory to read them.
	static bool matches(ParamCollection& collection);
	/// @brief Whether @p collection's published snapshot holds what @p rows (gatherRows) read of it.
	static bool matches(ParamCollection& collection, std::span<const LaneRow> rows);
};

} // namespace deluge::modulation
