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

#include "modulation/params/lane_publication.h"
#include "model/channel/instance_copy.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/players/address_index.h"
#include <bitset>
#include <variant>
#include <vector>

#include "libdeluge/system.h"
#include "libdeluge/tier.h"
#include "memory/heaps.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "model/topology/revert_probe.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/staged_repeat.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/binding.h"
#include "processing/sound/sound_drum.h"
#include "project/edit_guard.h"
#include "util/spsc_ring.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <span>

namespace deluge::modulation {

#if ALPHA_OR_BETA_VERSION
uint32_t renderModelReads = 0;
uint32_t staleLanes = 0;
uint32_t publishFailures = 0;
uint32_t renderModelWrites = 0;
uint32_t laneRequestOverflows = 0;
uint32_t renderMadeCollections = 0;
#endif

namespace {
/// Whether a collection was marked or made since the last walk of the song (written by either tier).
std::atomic<bool> g_anyPending{false};
/// [interaction] Operations in progress: none may publish until the outermost ends.
int32_t g_operations = 0;
/// [interaction] Whether a walk is publishing: a publish point it reaches (an operation ending inside it) waits.
bool g_publishing = false;

/// Whether the interaction tier may publish now: not on the render, with no section holding the render off and no
/// operation half done.
bool mayPublish() {
	return !deluge::memory::onRenderTier() && deluge_tier_current() == DELUGE_TIER_INTERACTION
	       && deluge_audio_excluded_depth() == 0 && g_operations == 0;
}

/// Whether @p kept holds @p entry's lane itself: a lane shared between snapshots is the same object under the same key.
bool shares(const LaneSnapshot* kept, const LaneSnapshot::Entry& entry) {
	return kept != nullptr && kept->find(entry.key) == entry.lane;
}

/// Free a snapshot never published, @p next, and the lanes it was built with (@p built) that @p old does not share.
void discard(std::span<const LaneSnapshot::Entry> built, LaneSnapshot* next, const LaneSnapshot* old) {
	for (const LaneSnapshot::Entry& entry : built) {
		if (!shares(old, entry)) {
			PublishedLane::destroy(const_cast<PublishedLane*>(entry.lane));
		}
	}
	LaneSnapshot::destroy(next);
}

/// The retireMemory() calls retiring @p snapshot and its lanes @p kept does not share takes.
size_t retirementsFor(const LaneSnapshot& snapshot, const LaneSnapshot* kept) {
	return 1 + std::ranges::count_if(snapshot.entries(), [&](const LaneSnapshot::Entry& entry) {
		       return !shares(kept, entry);
	       });
}

/// Retire @p snapshot and its lanes @p kept does not share, with room already reserved for them.
void retireReserved(const LaneSnapshot& snapshot, const LaneSnapshot* kept) {
	for (const LaneSnapshot::Entry& entry : snapshot.entries()) {
		if (!shares(kept, entry)) {
			AudioEngine::retireMemory(const_cast<PublishedLane*>(entry.lane), &PublishedLane::destroy);
		}
	}
	AudioEngine::retireMemory(const_cast<LaneSnapshot*>(&snapshot), &LaneSnapshot::destroy);
}

/// Call @p visit with every collection of every param manager the render can play -- @p song's own, each clip's, each
/// note row's, each track's and sound drum's clipless set, and the sample preview's -- and that manager. A collection
/// parked in undo history or awaiting retirement is not among them: its stores may already be gone. Nor is a
/// hibernating instrument's clipless set: nothing plays it.
void forEachPlayedCollection(Song& song,
                             deluge::base::function_ref<void(ParamCollection&, ParamManagerForTimeline&)> visit) {
	auto visitManager = [&](ParamManagerForTimeline& manager) {
		for (ParamCollectionSummary& summary : manager.summaries) {
			if (summary.paramCollection == nullptr) {
				break;
			}
			visit(*summary.paramCollection, manager);
		}
	};
	visitManager(song.paramManager);
	const auto visitClip = [&](Clip* clip) {
		visitManager(clip->paramManager);
		if (clip->type == ClipType::INSTRUMENT) {
			for (NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
				visitManager(row.paramManager);
			}
		}
	};
	for (Clip* clip : AllClips::everywhere(&song)) {
		visitClip(clip);
	}
	for (Clip* clip : deluge::channel::pending_made_clips(song)) {
		visitClip(clip); // a take the render made since the last commit plays too
	}
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		visitManager(output->clipless_slot());
		if (output->type == OutputType::KIT) {
			for (Drum* drum : static_cast<Kit*>(output)->drums()) {
				if (drum->type == DrumType::SOUND) {
					visitManager(static_cast<SoundDrum*>(drum)->clipless_slot());
				}
			}
		}
	}
	if (AudioEngine::paramManagerForSamplePreview != nullptr) {
		visitManager(*AudioEngine::paramManagerForSamplePreview);
	}
}
/// What the render asks the interaction tier to do to a lane.
struct LaneRequest {
	enum class Kind : uint8_t { BASE, STRAY_NODE } kind = Kind::BASE;
	/// The collection, compared by address with those the song plays, never dereferenced unless it is one of them.
	ParamCollection* collection = nullptr;
	uint32_t serial = 0;
	int32_t paramId = 0;
	int32_t value = 0; ///< BASE: the new base; STRAY_NODE: the position of the node to erase
	int32_t seen = 0;  ///< BASE: the base the render saw, which the new one replaces only if still there
};

/// [render] -> [interaction] The render's lane requests. A dropped one is counted: a dropped stray node is asked for
/// again the next time the render reaches it; a dropped base is left as it was. The render posts a base only when it
/// changes, so a run of stops posts only the expression it must clear.
constexpr size_t kLaneRequests = 64;
deluge::util::SpscRing<LaneRequest, kLaneRequests> g_laneRequests;

void postLaneRequest(const LaneRequest& request) {
	if (!g_laneRequests.try_push(request)) {
#if ALPHA_OR_BETA_VERSION
		laneRequestOverflows++;
#endif
	}
}

/// For each of @p requests, the collection it names if @p song still plays it, else nullptr: one walk of the song.
void resolve(Song& song, std::span<const LaneRequest> requests, std::span<ParamCollection*> collections) {
	std::ranges::fill(collections, nullptr);
	forEachPlayedCollection(song, [&](ParamCollection& collection, ParamManagerForTimeline&) {
		for (size_t i = 0; i < requests.size(); i++) {
			if (&collection == requests[i].collection && collection.serial() == requests[i].serial) {
				collections[i] = &collection;
			}
		}
	});
}
} // namespace

void requestLaneBase(ParamCollection& collection, int32_t paramId, int32_t seen, int32_t value) {
	if (seen == value) {
		return;
	}
	postLaneRequest({.kind = LaneRequest::Kind::BASE,
	                 .collection = &collection,
	                 .serial = collection.serial(),
	                 .paramId = paramId,
	                 .value = value,
	                 .seen = seen});
}

void requestStrayNodeErased(ParamCollection& collection, int32_t paramId, int32_t pos) {
	postLaneRequest({.kind = LaneRequest::Kind::STRAY_NODE,
	                 .collection = &collection,
	                 .serial = collection.serial(),
	                 .paramId = paramId,
	                 .value = pos});
}

void applyLaneRequests() {
	std::array<LaneRequest, kLaneRequests> requests;
	size_t count = 0;
	while (count < requests.size() && g_laneRequests.try_pop(requests[count])) {
		count++;
	}
	if (count == 0 || currentSong == nullptr) {
		return;
	}
	std::array<ParamCollection*, kLaneRequests> collections;
	resolve(*currentSong, std::span(requests).first(count), std::span(collections).first(count));
	for (size_t i = 0; i < count; i++) {
		const LaneRequest& request = requests[i];
		ParamCollection* collection = collections[i];
		if (collection == nullptr) {
			continue;
		}
		project::EditGuard guard{project::ModelEdit::NODE_KERNEL};
		if (request.kind == LaneRequest::Kind::BASE) {
			if (project::DocAutoParam* lane = collection->docParamForId(request.paramId);
			    lane != nullptr && lane->current_value == request.seen) {
				project::set_base(*lane, request.value);
			}
		}
		else if (project::DocAutoParam* lane = collection->findDocParamForKey(request.paramId);
		         lane != nullptr && !lane->nodes.empty()) {
			const int32_t last = std::ssize(lane->nodes) - 1;
			if (lane->nodes[last].pos == request.value) {
				lane->nodes.erase(lane->nodes.begin() + last);
			}
		}
		markLanesChanged(*collection);
	}
}

void noteRenderModelRead() {
#if ALPHA_OR_BETA_VERSION
	if (deluge::memory::onRenderTier()) {
		renderModelReads++;
	}
#endif
}

const LaneSnapshot* snapshotToPlay(const ParamCollection& collection) {
	return deluge::memory::onRenderTier() ? collection.published() : nullptr;
}

void noteRenderLaneWrite() {
#if ALPHA_OR_BETA_VERSION
	if (deluge::memory::onRenderTier()) {
		renderModelWrites++;
	}
#endif
}

void LanePublication::made(ParamCollection& /*collection*/) {
#if ALPHA_OR_BETA_VERSION
	if (deluge::memory::onRenderTier()) {
		renderMadeCollections++;
	}
#endif
	g_anyPending.store(true, std::memory_order_relaxed);
}

void LanePublication::gone(ParamCollection& collection) {
	// The player reading this set stops before its snapshots are freed
	if (deluge::players::Binding* binding = collection.binding()) {
		AudioExcludedSection section;
		binding->sourceGone(collection);
	}
	// Freed now, not retired: the render reaches a snapshot only through its collection, within a block, and a
	// collection being destroyed is already out of the render's reach (or the collection itself would be read freed).
	// Retiring would also hold back a load's wait for the outgoing song, whose collections go when it is freed.
	// The staged and superseded snapshots share lanes with the published one, and the superseded one with the staged:
	// each lane is freed with the last snapshot holding it, so each check still reads the snapshots it compares with
	// (the superseded first, then the staged, then the published).
	const LaneSnapshot* published = collection.published_.exchange(nullptr);
	const LaneSnapshot* staged = collection.staged_.exchange(nullptr);
	const LaneSnapshot* superseded = collection.superseded_.exchange(nullptr);
	if (superseded != nullptr) {
		for (const LaneSnapshot::Entry& entry : superseded->entries()) {
			if (!shares(published, entry) && !shares(staged, entry)) {
				PublishedLane::destroy(const_cast<PublishedLane*>(entry.lane));
			}
		}
		LaneSnapshot::destroy(const_cast<LaneSnapshot*>(superseded));
	}
	if (staged != nullptr) {
		discardSnapshot(staged, published);
	}
	if (published != nullptr) {
		discardSnapshot(published, nullptr);
	}
}

bool LanePublication::stagedAgainst(const ParamCollection& collection, uint32_t sourcePublications) {
	return collection.staged_.load(std::memory_order_relaxed) != nullptr
	       && collection.stagedAgainst_ == sourcePublications;
}

bool LanePublication::stage(ParamCollection& collection, LaneSource lanes, uint32_t sourcePublications) {
	if (!settleStaged(collection)) {
		return false;
	}
	// Nothing is staged now, so the render cannot swap: the published snapshot stays as it is while this builds
	// The bases are the collection's own: a repeat appends nodes, never a base
	LaneSnapshot* staged = buildSnapshot(
	    lanes, [&](BaseVisit visit) { collection.forEachBase(visit); }, collection.published(),
	    collection.cableStructure());
	if (staged == nullptr) {
		return false;
	}
	collection.stagedAgainst_ = sourcePublications;
	collection.staged_.store(staged, std::memory_order_release);
	return true;
}

bool LanePublication::canSwap(const ParamCollection& collection) {
	return collection.staged_.load(std::memory_order_acquire) != nullptr
	       && collection.superseded_.load(std::memory_order_relaxed) == nullptr;
}

void LanePublication::swap(ParamCollection& collection) {
	const LaneSnapshot* staged = collection.staged_.exchange(nullptr, std::memory_order_acq_rel);
	collection.superseded_.store(collection.published_.exchange(staged, std::memory_order_acq_rel),
	                             std::memory_order_release);
	collection.publications_.fetch_add(1, std::memory_order_release);
	ParamCollection::noteSetChanged();
}

bool LanePublication::settleStaged(ParamCollection& collection) {
	if (collection.staged_.load(std::memory_order_relaxed) == nullptr
	    && collection.superseded_.load(std::memory_order_relaxed) == nullptr) {
		return true;
	}
	const LaneSnapshot* staged = nullptr;
	const LaneSnapshot* superseded = nullptr;
	{
		// Taken with the render held off, so it cannot swap one in between: the published snapshot is then stable
		AudioExcludedSection masked;
		staged = collection.staged_.exchange(nullptr);
		superseded = collection.superseded_.exchange(nullptr);
	}
	const LaneSnapshot* published = collection.published();
	if (superseded != nullptr && !retireSnapshot(superseded, published)) {
		AudioExcludedSection masked;
		collection.superseded_.store(superseded);
		collection.staged_.store(staged);
		return false;
	}
	if (staged != nullptr) {
		discardSnapshot(staged, published);
	}
	return true;
}

void LanePublication::mark(ParamCollection& collection) {
	collection.lanesDirty_ = true;
	g_anyPending.store(true, std::memory_order_relaxed);
}

bool LanePublication::matches(ParamCollection& collection) {
	const LaneSnapshot* published = collection.published();
	if (published == nullptr) {
		return false;
	}
	// One walk of every lane: its base against the base table, in step while the walk visits keys in the table's
	// (ascending) order and looked up when it does not (a cable set's cables), and a lane with nodes against its entry
	const std::span<const LaneSnapshot::Base> table = published->bases();
	size_t next = 0;
	uint32_t lanes = 0;
	uint32_t bases = 0;
	bool same = true;
	collection.forEachStoredLane([&](int32_t key, const project::DocAutoParam& lane) {
		if (!same) {
			return;
		}
		bases++;
		if (next < table.size() && table[next].key == key) {
			same = table[next++].value == lane.current_value;
		}
		else {
			same = published->base(key) == std::optional<int32_t>{lane.current_value};
		}
		if (same && !lane.nodes.empty()) {
			lanes++;
			const PublishedLane* mine = published->find(key);
			same = mine != nullptr && mine->equals(lane);
		}
	});
	if (!same || lanes != published->count || bases != published->baseCount) {
		return false;
	}
	const CableStructure cables = collection.cableStructure();
	return published->routing() == cables.routing && std::ranges::equal(published->cables(), cables.records);
}

LaneSnapshot* buildSnapshot(LaneSource lanes, BaseSource bases, const LaneSnapshot* old, CableStructure cables) {
	uint32_t count = 0;
	lanes([&](int32_t, const project::DocAutoParam&) { count++; });
	uint32_t baseCount = 0;
	bases([&](int32_t, int32_t) { baseCount++; });
	LaneSnapshot* next = LaneSnapshot::make(count, baseCount, cables);
	if (next == nullptr) {
		return nullptr;
	}
	std::span<LaneSnapshot::Base> baseTable = next->basesToFill();
	uint32_t basesFilled = 0;
	bases([&](int32_t key, int32_t base) {
		if (basesFilled < baseTable.size()) {
			baseTable[basesFilled++] = {.key = key, .value = base};
		}
	});
	std::ranges::sort(baseTable, {}, &LaneSnapshot::Base::key);
	// Each lane the old snapshot holds unchanged is shared; the rest are copied
	std::span<LaneSnapshot::Entry> entries = next->entriesToFill();
	uint32_t filled = 0;
	bool outOfMemory = false;
	lanes([&](int32_t key, const project::DocAutoParam& lane) {
		if (outOfMemory || filled == entries.size()) {
			return;
		}
		const PublishedLane* kept = (old != nullptr) ? old->find(key) : nullptr;
		const PublishedLane* published = (kept != nullptr && kept->equals(lane)) ? kept : PublishedLane::copyOf(lane);
		if (published == nullptr) {
			outOfMemory = true;
			return;
		}
		entries[filled++] = {.key = key, .lane = published};
	});
	if (outOfMemory) {
		discard(entries.first(filled), next, old);
		return nullptr;
	}
	std::ranges::sort(entries, {}, &LaneSnapshot::Entry::key);
	return next;
}

void discardSnapshot(const LaneSnapshot* snapshot, const LaneSnapshot* kept) {
	discard(snapshot->entries(), const_cast<LaneSnapshot*>(snapshot), kept);
}

bool retireSnapshot(const LaneSnapshot* snapshot, const LaneSnapshot* kept) {
	try {
		AudioEngine::reserveRetirements(retirementsFor(*snapshot, kept));
	} catch (...) {
		return false;
	}
	retireReserved(*snapshot, kept);
	return true;
}

bool LanePublication::publish(ParamCollection& collection, ParamManagerForTimeline& manager) {
	// The staged and superseded snapshots share lanes with the published one, which this retires
	if (!settleStaged(collection)) {
		return false;
	}
	if (collection.published() != nullptr && matches(collection)) {
		return true;
	}
	const LaneSnapshot* old = collection.published();
	LaneSnapshot* next =
	    buildSnapshot([&](LaneVisit visit) { collection.forEachLane(visit); },
	                  [&](BaseVisit visit) { collection.forEachBase(visit); }, old, collection.cableStructure());
	if (next == nullptr) {
		return false;
	}

	// Room to retire what the new snapshot replaces, made before the swap so retiring it cannot fail
	try {
		AudioEngine::reserveRetirements(old != nullptr ? retirementsFor(*old, next) : 0);
	} catch (...) {
		discardSnapshot(next, old);
		return false;
	}

	{
		// The tick re-reads the collection's lanes at its next block, from the new snapshot. Not a MoveSection: its end
		// would publish again from inside this publish.
		AudioExcludedSection masked;
		deluge::memory::NoAllocationScope noAllocation;
		deluge::playback::MaskedSpan span{"publishLanes"};
		collection.published_.store(next, std::memory_order_release);
		collection.publications_.fetch_add(1, std::memory_order_release);
		ParamCollection::noteSetChanged();
		if (old != nullptr) { // a first publish replaces the model the render read, which holds the same lanes
			collection.scheduleNow();
			manager.scheduleNow();
		}
	}

	if (old != nullptr) {
		retireReserved(*old, next);
	}
	return true;
}

void LanePublication::publishDirty(bool settle) {
	if (currentSong == nullptr || g_publishing || !mayPublish()) {
		return;
	}
#ifdef DELUGE_HOST
	deluge::model::revert_probe::note_publish();
#endif
	walkDirty(settle);
	if (settle) {
		// A job's end: the arrangement takes' next repeats are staged from what it published
		restageArrangementTakes(*currentSong);
	}
}

namespace {
/// The owners whose cable lists the model changed since their song's last publish point, each once, with their song.
struct CableOwner {
	::Song* song;
	project::OwnerKey key;
	bool operator==(const CableOwner&) const = default;
};
std::vector<CableOwner> g_cableOwners;

/// A sound whose cables followed the model at this publish point, and the params to recompute once it is published.
struct Followed {
	Sound* sound;
	ParamManager* manager;
	std::bitset<kNumParamsForPatching> params;
};

/// The cables of the sound @p key names in @p song.
std::optional<bridge::SoundCables> cablesOf(::Song& song, const project::OwnerKey& key) {
	return bridge::sound_cables_at(song,
	                               project::ParamAddress{key.owner, project::ParamSpace::ENGINE, {}, key.clip_id});
}

/// Rebuild and compile the cables of every owner the model changed, before the walk publishes them.
std::vector<Followed> followCableOwners(::Song& song) {
	std::vector<Followed> followed;
	std::vector<CableOwner> owners;
	owners.swap(g_cableOwners);
	for (const CableOwner& owner : owners) {
		if (owner.song != &song) {
			g_cableOwners.push_back(owner); // another song's: it follows at that song's publish, or its next compile
			continue;
		}
		const std::optional<bridge::SoundCables> cables = cablesOf(song, owner.key);
		if (!cables || !cables->set->listChanged()) {
			continue;
		}
		followed.push_back({cables->sound, cables->manager, cables->set->followList(*cables->sound, *cables->manager)});
	}
	return followed;
}
} // namespace

void markCablesChanged(::Song& song, const project::OwnerKey& owner, uint8_t param) {
	const std::optional<bridge::SoundCables> cables = cablesOf(song, owner);
	if (!cables) {
		return;
	}
	cables->set->markListChanged(param);
	if (const CableOwner pending{&song, owner}; std::ranges::find(g_cableOwners, pending) == g_cableOwners.end()) {
		g_cableOwners.push_back(pending);
	}
}

void followCablesNow(::Song& song, const project::OwnerKey& owner) {
	const std::optional<bridge::SoundCables> cables = cablesOf(song, owner);
	if (!cables || !cables->set->listChanged()) {
		return;
	}
	PatchCableSet::recalculateFollowed(*cables->sound, *cables->manager,
	                                   cables->set->followList(*cables->sound, *cables->manager));
}

void LanePublication::walkDirty(bool settle) {
	if (!g_anyPending.load(std::memory_order_relaxed)) {
		return;
	}
	// The player follows the model's cable edits here: each changed list is rebuilt and compiled, then published with
	// the rest, and the patching it changes recomputed.
	const std::vector<Followed> followed = followCableOwners(*currentSong);
	struct Walk {
		Walk() { g_publishing = true; }
		~Walk() {
			g_publishing = false;
			if (std::uncaught_exceptions() > 0) {
				g_anyPending.store(true, std::memory_order_relaxed); // the next publish point looks again
			}
		}
	} walk;
	g_anyPending.store(false, std::memory_order_relaxed);
	bool failed = false;
	// A collection stays marked until the job settles: a caller may still write a lane it holds after this publish,
	// and the next publish point takes that write.
	forEachPlayedCollection(*currentSong, [&](ParamCollection& collection, ParamManagerForTimeline& manager) {
		if (!collection.lanesDirty_ && collection.published() != nullptr) {
			return;
		}
		if (!publish(collection, manager)) {
			failed = true;
#if ALPHA_OR_BETA_VERSION
			publishFailures++;
#endif
			return;
		}
#if ALPHA_OR_BETA_VERSION
		if (!matches(collection)) {
			staleLanes++;
		}
#endif
		if (settle) {
			collection.lanesDirty_ = false;
		}
	});
	for (const Followed& done : followed) {
		PatchCableSet::recalculateFollowed(*done.sound, *done.manager, done.params);
	}
	if (failed || !settle) {
		g_anyPending.store(true, std::memory_order_relaxed); // the next publish point looks again
	}
}

bool LanePublication::publishSong(Song& song) {
	if (!mayPublish()) {
		return false;
	}
	bool published = true;
	forEachPlayedCollection(song, [&](ParamCollection& collection, ParamManagerForTimeline& manager) {
		published = publish(collection, manager) && published;
	});
	return published;
}

int32_t LanePublication::check(Song& song) {
	int32_t differing = 0;
	forEachPlayedCollection(song, [&](ParamCollection& collection, ParamManagerForTimeline&) {
		if (collection.published() != nullptr && !matches(collection)) {
			differing++;
		}
	});
	return differing;
}

bool LanePublication::publishManager(ParamManagerForTimeline& manager) {
	if (!mayPublish()) {
		return false;
	}
	bool published = true;
	for (ParamCollectionSummary& summary : manager.summaries) {
		if (summary.paramCollection == nullptr) {
			break;
		}
		published = publish(*summary.paramCollection, manager) && published;
	}
	return published;
}

int32_t LanePublication::stagedLeft(Song& song) {
	int32_t left = 0;
	forEachPlayedCollection(song, [&](ParamCollection& collection, ParamManagerForTimeline&) {
		left += (collection.staged_.load(std::memory_order_relaxed) != nullptr
		         || collection.superseded_.load(std::memory_order_relaxed) != nullptr)
		            ? 1
		            : 0;
	});
	return left;
}

bool publishParamManager(ParamManagerForTimeline& manager) {
	return LanePublication::publishManager(manager);
}

int32_t stagedSnapshotsLeft(Song& song) {
	return LanePublication::stagedLeft(song);
}

int32_t checkPublished(Song& song) {
	return LanePublication::check(song);
}

LaneOperation::LaneOperation() {
	if (!deluge::memory::onRenderTier()) {
		g_operations++;
	}
}

LaneOperation::~LaneOperation() {
	if (deluge::memory::onRenderTier()) {
		return;
	}
	if (--g_operations == 0) {
		publishOperationNow();
	}
}

void publishOperationNow() {
	try {
		LanePublication::publishDirty(false);
		deluge::bridge::refresh_topology_if_dirty();
	} catch (...) {
		// Out of memory building a snapshot: the lanes stay marked for the next publish point
	}
}

void markLanesChanged(ParamCollection& collection) {
	if (deluge::memory::onRenderTier()) {
		noteRenderModelRead(); // the render reached a lane in the model
	}
	else {
		LanePublication::mark(collection);
	}
}

void publishDirtyLanes(bool settle) {
	LanePublication::publishDirty(settle);
}

bool publishSongLanes(Song& song) {
	return LanePublication::publishSong(song);
}

void markLanesChanged(::Song& song, const project::OwnerKey& owner, project::ParamSpace space) {
	const bridge::OwnerLane* found = players::AddressIndex::instance().owner(song, owner);
	if (found == nullptr || found->lane.engine_manager == nullptr) {
		return;
	}
	ParamManager& manager = *found->lane.engine_manager;
	const ParamCollection* expression = manager.getExpressionParamSet();
	const ParamCollection* arp = manager.getArpParamSet();
	for (ParamCollectionSummary& summary : manager.summaries) {
		ParamCollection* collection = summary.paramCollection;
		if (collection == nullptr) {
			break;
		}
		const bool marked = space == project::ParamSpace::EXPRESSION ? collection == expression
		                    : space == project::ParamSpace::ARP      ? collection == arp
		                                                             : collection != expression && collection != arp;
		if (marked) {
			markLanesChanged(*collection);
		}
	}
}

} // namespace deluge::modulation
