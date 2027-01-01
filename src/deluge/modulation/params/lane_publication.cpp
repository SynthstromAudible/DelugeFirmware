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
#include "base/function_ref.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "libdeluge/tier.h"
#include "memory/heaps.h"
#include "model/channel/instance_copy.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "model/topology/revert_probe.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/arp_param_set.h" // IWYU pragma: keep — defines ArpParamSet, whose pointer converts to its base ParamCollection
#include "modulation/params/cable_structure.h"
#include "modulation/params/lane_retire.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/staged_repeat.h"
#include "modulation/params/structure_follow.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/address_index.h"
#include "processing/players/binding.h"
#include "processing/sound/sound_drum.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_layers.h"

import std.compat;
import deluge.base.contract;
import deluge.base.concurrency.spsc_ring;

using namespace deluge::site::literals;

namespace deluge::modulation {

#if ALPHA_OR_BETA_VERSION
uint32_t renderUnpublishedReads = 0;
uint32_t renderModelReads = 0;
uint32_t staleLanes = 0;
uint32_t publishFailures = 0;
uint32_t renderModelWrites = 0;
uint32_t laneRequestOverflows = 0;
uint32_t renderMadeCollections = 0;
#endif

namespace {
#ifdef DELUGE_HOST
/// [interaction] laneRenderHolds()
uint32_t g_laneRenderHolds = 0;
#endif

/// Counts one hold of the render lane publication takes.
void noteLaneRenderHold() {
#ifdef DELUGE_HOST
	g_laneRenderHolds++;
#endif
}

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
				visitManager(row.params());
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
deluge::base::concurrency::SpscRing<LaneRequest, kLaneRequests> g_laneRequests;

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
	while (count < requests.size()) {
		std::optional<LaneRequest> request = g_laneRequests.try_pop();
		if (!request) {
			break;
		}
		requests[count++] = std::move(*request);
	}
	if (count == 0 || currentSong == nullptr) {
		return;
	}
	std::array<ParamCollection*, kLaneRequests> collections;
	resolve(*currentSong, std::span(requests).first(count), std::span(collections).first(count));
	const project::LaneWriteScope scope{project::LaneWrite::Runtime}; // what the render asked for: no step holds it
	for (size_t i = 0; i < count; i++) {
		const LaneRequest& request = requests[i];
		ParamCollection* collection = collections[i];
		if (collection == nullptr) {
			continue;
		}
		const project::EditGuard guard{project::ModelEdit::NodeKernel};
		if (request.kind == LaneRequest::Kind::BASE) {
			const int32_t baseline = collection->baselineOf(request.paramId);
			if (project::DocAutoParam* lane = collection->docParamForId(request.paramId);
			    lane != nullptr && project::base_value(baseline, *lane) == request.seen) {
				project::set_base(*lane, baseline, request.value);
			}
		}
		else if (project::DocAutoParam* lane = collection->findDocParamForKey(request.paramId);
		         lane != nullptr && !lane->nodes().empty()) {
			const int32_t last = std::ssize(lane->nodes()) - 1;
			if (lane->nodes()[last].pos == request.value) {
				project::ParamNodeVector& nodes = lane->write_nodes();
				nodes.erase(nodes.begin() + last);
			}
		}
		markLanesChanged(*collection);
	}
}

#ifdef DELUGE_HOST
uint32_t laneRenderHolds() noexcept {
	return g_laneRenderHolds;
}
#endif

void noteRenderUnpublishedRead() {
#if ALPHA_OR_BETA_VERSION
	if (deluge::memory::onRenderTier()) {
		renderUnpublishedReads++;
	}
#endif
}

void noteRenderModelRead() {
#if ALPHA_OR_BETA_VERSION
	renderModelReads++;
#if !defined(DELUGE_HOST)
	deluge::contract::fail("E485"_f);
#endif
#endif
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
	const auto held = collection.lanes_.release_all();
	const LaneSnapshot* published = held.current;
	const LaneSnapshot* staged = held.staged;
	const LaneSnapshot* superseded = held.displaced;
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
	return collection.lanes_.staged() != nullptr && collection.stagedAgainst_ == sourcePublications;
}

bool LanePublication::stage(ParamCollection& collection, LaneSource lanes, uint32_t sourcePublications) {
	if (!settleStaged(collection)) {
		return false;
	}
	// Nothing is staged now, so the render cannot swap: the published snapshot stays as it is while this builds
	// The bases are the collection's own: a repeat appends nodes, never a base
	LaneSnapshot* staged = buildSnapshot(
	    lanes, [&](BaseVisit visit) { collection.forEachBase(visit); }, collection.published(),
	    collection.cableStructure(), collection.paramRange());
	if (staged == nullptr) {
		return false;
	}
	collection.stagedAgainst_ = sourcePublications;
	collection.lanes_.stage(ParamCollection::LaneSlot::Owned{staged}); // settled: it replaces and retires nothing
	return true;
}

bool LanePublication::canSwap(const ParamCollection& collection) {
	return collection.lanes_.staged() != nullptr && !collection.lanes_.displaced_held();
}

void LanePublication::swap(ParamCollection& collection) {
	if (!collection.lanes_.take_staged([](const LaneSnapshot&) noexcept { return true; })) {
		return; // canSwap() said it could: only the render takes, and the interaction tier stages nothing over one
	}
	collection.publications_.fetch_add(1, std::memory_order_release);
	ParamCollection::noteSetChanged();
}

bool LanePublication::settleStaged(ParamCollection& collection) {
	if (collection.lanes_.staged() == nullptr && !collection.lanes_.displaced_held()) {
		return true;
	}
	try {
		collection.lanes_.reserve_stage();
	} catch (...) {
		return false; // no room to retire them: both stay
	}
	// With the render held off, so it cannot take the staged snapshot in between: the published one is then stable
	AudioExcludedSection masked;
	noteLaneRenderHold();
	collection.lanes_.retire_displaced();
	collection.lanes_.discard_staged();
	return true;
}

void LanePublication::mark(ParamCollection& collection) {
	collection.lanesDirty_ = true;
	g_anyPending.store(true, std::memory_order_relaxed);
}

namespace {

/// The rows of the collection being compared or published, kept between uses so their room is made once. The
/// interaction tier's alone, and nothing between a gather and the use of its rows gathers again.
std::vector<LaneRow>& scratchRows() {
	static std::vector<LaneRow> rows;
	return rows;
}

/// gatherRows() into scratchRows(); false when out of memory for them.
bool gatherScratch(ParamCollection& collection) {
	try {
		gatherRows(collection, scratchRows());
	} catch (...) {
		return false;
	}
	return true;
}

} // namespace

bool LanePublication::matches(ParamCollection& collection) {
	// Out of memory for its rows, the collection reads as differing: a check counts it, a publish tries again later
	return gatherScratch(collection) && matches(collection, scratchRows());
}

bool LanePublication::matches(ParamCollection& collection, std::span<const LaneRow> rows) {
	const LaneSnapshot* published = collection.published();
	if (published == nullptr) {
		return false;
	}
	// The rows, the base table and the entries are all ascending by key: one walk in step compares them
	const std::span<const LaneSnapshot::Base> table = published->bases();
	const std::span<const LaneSnapshot::Entry> entries = published->entries();
	if (table.size() != rows.size()) {
		return false;
	}
	size_t entry = 0;
	for (size_t i = 0; i < rows.size(); i++) {
		const LaneRow& row = rows[i];
		if (table[i].key != row.key || table[i].clip_offset() != row.clip_offset || table[i].baseline != row.baseline) {
			return false;
		}
		if (row.lane->nodes().empty()) {
			continue;
		}
		if (entry == entries.size() || entries[entry].key != row.key || !entries[entry].lane->equals(*row.lane)) {
			return false;
		}
		entry++;
	}
	if (entry != entries.size()) {
		return false;
	}
	const CableStructure cables = collection.cableStructure();
	return published->routing() == cables.routing && std::ranges::equal(published->cables(), cables.records);
}

namespace {

/// @p old's lane for @p key where it holds @p lane unchanged, else a copy of @p lane (nullptr when out of memory).
const PublishedLane* sharedOrCopied(const LaneSnapshot* old, int32_t key, const project::DocAutoParam& lane) {
	const PublishedLane* kept = (old != nullptr) ? old->find(key) : nullptr;
	return (kept != nullptr && kept->equals(lane)) ? kept : PublishedLane::copyOf(lane);
}

} // namespace

void gatherRows(ParamCollection& collection, std::vector<LaneRow>& rows) {
	rows.clear();
	const ParamCollection::BaselineReader baselines = collection.baselineReader();
	collection.forEachStoredLane([&](int32_t key, const project::DocAutoParam& lane) {
		rows.push_back({.key = key, .lane = &lane, .clip_offset = lane.clip_offset, .baseline = baselines.of(key)});
	});
	std::ranges::sort(rows, {}, &LaneRow::key);
}

LaneSnapshot* buildSnapshot(std::span<const LaneRow> rows, const LaneSnapshot* old, CableStructure cables,
                            project::ParamRange range) {
	const auto automated = [](const LaneRow& row) { return !row.lane->nodes().empty(); };
	LaneSnapshot* next = LaneSnapshot::make(std::ranges::count_if(rows, automated), rows.size(), cables);
	if (next == nullptr) {
		return nullptr;
	}
	next->range = range;
	std::span<LaneSnapshot::Base> baseTable = next->basesToFill();
	std::span<LaneSnapshot::Entry> entries = next->entriesToFill();
	uint32_t filled = 0;
	for (size_t i = 0; i < rows.size(); i++) {
		const LaneRow& row = rows[i];
		baseTable[i] = LaneSnapshot::Base::of(row.key, row.clip_offset, row.baseline);
		if (!automated(row)) {
			continue;
		}
		const PublishedLane* published = sharedOrCopied(old, row.key, *row.lane);
		if (published == nullptr) {
			discard(entries.first(filled), next, old);
			return nullptr;
		}
		entries[filled++] = {.key = row.key, .lane = published};
	}
	return next; // both ascending by key, as the rows are
}

LaneSnapshot* buildSnapshot(LaneSource lanes, BaseSource bases, const LaneSnapshot* old, CableStructure cables,
                            project::ParamRange range) {
	uint32_t count = 0;
	lanes([&](int32_t, const project::DocAutoParam&) { count++; });
	uint32_t baseCount = 0;
	bases([&](int32_t, int64_t, int32_t) { baseCount++; });
	LaneSnapshot* next = LaneSnapshot::make(count, baseCount, cables);
	if (next == nullptr) {
		return nullptr;
	}
	next->range = range;
	std::span<LaneSnapshot::Base> baseTable = next->basesToFill();
	uint32_t basesFilled = 0;
	bases([&](int32_t key, int64_t clip_offset, int32_t baseline) {
		if (basesFilled < baseTable.size()) {
			baseTable[basesFilled++] = LaneSnapshot::Base::of(key, clip_offset, baseline);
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
		const PublishedLane* published = sharedOrCopied(old, key, lane);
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

std::size_t LaneRetire::room_for(const LaneSnapshot& old, const LaneSnapshot* successor) noexcept {
	return retirementsFor(old, successor);
}

void LaneRetire::reserve(std::size_t n) {
	AudioEngine::reserveRetirements(n);
}

void LaneRetire::retire(LaneSnapshot* old, const LaneSnapshot* successor) noexcept {
	for (const LaneSnapshot::Entry& entry : old->entries()) {
		if (!shares(successor, entry)) {
			AudioEngine::retireMemoryReserved(const_cast<PublishedLane*>(entry.lane), &PublishedLane::destroy);
		}
	}
	AudioEngine::retireMemoryReserved(old, &LaneSnapshot::destroy);
}

void LaneSnapshotDelete::operator()(LaneSnapshot* snapshot) const noexcept {
	LaneSnapshot::destroy(snapshot);
}

bool LanePublication::publish(ParamCollection& collection, ParamManagerForTimeline& manager) {
	// The staged and superseded snapshots share lanes with the published one, which this retires
	if (!settleStaged(collection)) {
		return false;
	}
	// One read of the collection. Out of memory for it, the old snapshot stays published and the collection marked
	if (!gatherScratch(collection)) {
		return false;
	}
	const std::span<const LaneRow> rows = scratchRows();
	if (collection.published() != nullptr && matches(collection, rows)) {
		return true;
	}
	const LaneSnapshot* old = collection.published();
	LaneSnapshot* next = buildSnapshot(rows, old, collection.cableStructure(), collection.paramRange());
	if (next == nullptr) {
		return false;
	}

	// Room to retire what the new snapshot replaces, made before the swap so retiring it cannot fail
	try {
		collection.lanes_.reserve_publish(next);
	} catch (...) {
		discardSnapshot(next, old);
		return false;
	}

	{
		// The tick re-reads the collection's lanes at its next block, from the new snapshot. Not a MoveSection: its end
		// would publish again from inside this publish.
		AudioExcludedSection masked;
		noteLaneRenderHold();
		deluge::memory::NoAllocationScope noAllocation;
		deluge::playback::MaskedSpan span{"publishLanes"};
		collection.lanes_.publish(ParamCollection::LaneSlot::Owned{next}); // retires the old one, into the room made
		collection.publications_.fetch_add(1, std::memory_order_release);
		ParamCollection::noteSetChanged();
		if (old != nullptr) { // a first publish replaces the model the render read, which holds the same lanes
			collection.scheduleNow();
			manager.scheduleNow();
		}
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

void LanePublication::walkDirty(bool settle) {
	if (!g_anyPending.load(std::memory_order_relaxed)) {
		return;
	}
	// The engine sets follow the model's structural edits here (cables rebuilt and compiled, CCs re-keyed), then
	// publish with the rest, and what a cable change reaches is recomputed after.
	FollowedStructure followed = followPendingStructure(*currentSong);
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
	followed.finish();
	if (failed || !settle) {
		g_anyPending.store(true, std::memory_order_relaxed); // the next publish point looks again
	}
}

bool LanePublication::publishSong(Song& song, uint32_t& collections) {
	collections = 0;
	if (!mayPublish()) {
		return false;
	}
	bool published = true;
	forEachPlayedCollection(song, [&](ParamCollection& collection, ParamManagerForTimeline& manager) {
		collections++;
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
		left += (collection.lanes_.staged() != nullptr || collection.lanes_.displaced_held()) ? 1 : 0;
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

bool laneOperationOpen() noexcept {
	return g_operations != 0;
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
		noteRenderUnpublishedRead(); // the render reached a lane in the model
	}
	else {
		LanePublication::mark(collection);
	}
}

void publishDirtyLanes(bool settle) {
	LanePublication::publishDirty(settle);
}

bool publishSongLanes(Song& song) {
	uint32_t collections = 0;
	return LanePublication::publishSong(song, collections);
}

bool publishSongLanes(Song& song, uint32_t& collections) {
	return LanePublication::publishSong(song, collections);
}

namespace {

/// The manager the engine plays @p owner's sets with, found through players::AddressIndex; null where none plays them.
ParamManager* playedManager(::Song& song, const project::OwnerKey& owner) {
	const bridge::OwnerLane* found = players::AddressIndex::instance().owner(song, owner);
	return found != nullptr ? found->lane.engine_manager : nullptr;
}

/// Calls @p fn with each collection of @p manager.
template <class Fn>
void forEachCollection(ParamManager& manager, Fn&& fn) {
	for (ParamCollectionSummary* summary = manager.summaries; summary->paramCollection != nullptr; summary++) {
		fn(*summary->paramCollection);
	}
}

} // namespace

void markLanesChanged(::Song& song, const project::OwnerKey& owner) {
	ParamManager* manager = playedManager(song, owner);
	if (manager == nullptr) {
		return;
	}
	for (ParamCollectionSummary* summary = manager->summaries; summary->paramCollection != nullptr; summary++) {
		summary->paramCollection->refreshAutomationFlags(*summary);
		markLanesChanged(*summary->paramCollection);
	}
}

void endTakes(::Song& song, const project::OwnerKey& owner) {
	if (ParamManager* manager = playedManager(song, owner)) {
		forEachCollection(*manager, [](ParamCollection& collection) { endTake(collection); });
	}
}

void markLanesChanged(::Song& song, const project::OwnerKey& owner, project::ParamSpace space) {
	ParamManager* played = playedManager(song, owner);
	if (played == nullptr) {
		return;
	}
	ParamManager& manager = *played;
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

/// @brief [task] Reads the render made of a lane or param store in the model, for the golden harness's exit check.
extern "C" uint32_t deluge_render_model_reads(void) {
#if ALPHA_OR_BETA_VERSION
	return deluge::modulation::renderModelReads;
#else
	return 0;
#endif
}
