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
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/staged_repeat.h"
#include "modulation/params/structure_follow.h"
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
uint32_t renderLaneReleases = 0;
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
/// [interaction] directInstallsInReach()
uint32_t g_directInstallsInReach = 0;
/// [interaction] laneEntriesDropped()
uint32_t g_laneEntriesDropped = 0;
#endif

/// [interaction] The current song's lanes and next repeats built since the last batch, for the next one.
LaneBatch g_held;
/// [interaction] The song g_held's entries are of (null while it is empty): a batch for another song drops them.
const Song* g_heldSong = nullptr;
/// [interaction] The batches handed over with lanes, while they live, newest first (LaneBatch::nextWaiting_): a going
/// collection withdraws its entries from each the render has not taken. One per song that hands lanes over: a song's
/// publish refuses while its last batch is staged, and a song swapped out may leave one the render never takes.
LaneBatch* g_waiting = nullptr;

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

/// Call @p visit with every collection of every param manager of @p song the render can play -- its own, each clip's,
/// each note row's, each track's and sound drum's clipless set -- and that manager. A collection parked in undo history
/// or awaiting retirement is not among them: its stores may already be gone. Nor is a hibernating instrument's clipless
/// set: nothing plays it. Nor is the sample preview's, which is not song state: its rebind installs it directly.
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
uint32_t laneEntriesDropped() noexcept {
	return g_laneEntriesDropped;
}

uint32_t directInstallsInReach() noexcept {
	return g_directInstallsInReach;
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
	const bool render = deluge::memory::onRenderTier();
	// The player reading this set stops before its snapshots are freed, and a waiting batch lets go of it: the render
	// takes a batch only at a block's top
	if (deluge::players::Binding* binding = collection.binding()) {
		AudioExcludedSection section;
		binding->sourceGone(collection);
		if (!render) {
			[[maybe_unused]] const uint32_t dropped = withdraw(collection);
#ifdef DELUGE_HOST
			g_laneEntriesDropped += dropped;
#endif
		}
	}
	else if (!render) {
		// Held alone, the render reaches none of it; a waiting batch the render may be taking is held off
		std::optional<AudioExcludedSection> section;
		if (waitingNames(collection)) {
			section.emplace();
		}
		[[maybe_unused]] const uint32_t dropped = withdraw(collection);
#ifdef DELUGE_HOST
		g_laneEntriesDropped += dropped;
#endif
	}
	// Freed now, not retired: the render reaches a snapshot only through its collection, within a block, and a
	// collection being destroyed is already out of the render's reach (or the collection itself would be read freed).
	// Retiring would also hold back a load's wait for the outgoing song, whose collections go when it is freed. Each
	// snapshot lets go of its lanes, a lane going with the last snapshot holding it, whichever order they go in.
	const std::array held{collection.handed_back_.exchange(nullptr, std::memory_order_acq_rel),
	                      collection.next_repeat_.exchange(nullptr, std::memory_order_acq_rel),
	                      collection.played_.exchange(nullptr, std::memory_order_acq_rel)};
	collection.newest_ = nullptr;
	if (render) {
#if ALPHA_OR_BETA_VERSION
		renderLaneReleases++; // the interaction tier alone counts lanes' holders: these are left unfreed
#endif
		return;
	}
	for (LaneSnapshot* snapshot : held) {
		if (snapshot != nullptr) {
			LaneSnapshot::release(snapshot);
		}
	}
}

uint32_t LanePublication::withdraw(ParamCollection& collection) noexcept {
	uint32_t dropped = 0;
	// Held: never handed over, so the render reaches none of it
	dropped += static_cast<uint32_t>(std::erase_if(g_held.lanes, [&](const LaneBatch::Lane& lane) {
		if (lane.collection != &collection) {
			return false;
		}
		discardSnapshot(lane.snapshot);
		return true;
	}));
	dropped += static_cast<uint32_t>(std::erase_if(g_held.repeats, [&](const LaneBatch::Repeat& repeat) {
		if (repeat.collection != &collection) {
			return false;
		}
		if (repeat.snapshot != nullptr) {
			discardSnapshot(repeat.snapshot);
		}
		return true;
	}));
	// Waiting: the caller holds the render off, so no take can run meanwhile
	for (LaneBatch* waiting = g_waiting; waiting != nullptr; waiting = waiting->nextWaiting_) {
		if (waiting->taken()) {
			continue;
		}
		for (LaneBatch::Lane& lane : waiting->lanes) {
			if (lane.collection == &collection) {
				discardSnapshot(std::exchange(lane.snapshot, nullptr));
				lane.collection = nullptr;
				dropped++;
			}
		}
		for (LaneBatch::Repeat& repeat : waiting->repeats) {
			if (repeat.collection == &collection) {
				if (LaneSnapshot* snapshot = std::exchange(repeat.snapshot, nullptr)) {
					discardSnapshot(snapshot);
				}
				repeat.collection = nullptr;
				dropped++;
			}
		}
	}
	return dropped;
}

bool LanePublication::waitingNames(const ParamCollection& collection) noexcept {
	for (const LaneBatch* waiting = g_waiting; waiting != nullptr; waiting = waiting->nextWaiting_) {
		if (waiting->taken()) {
			continue;
		}
		if (std::ranges::any_of(waiting->lanes, [&](const LaneBatch::Lane& l) { return l.collection == &collection; })
		    || std::ranges::any_of(waiting->repeats,
		                           [&](const LaneBatch::Repeat& r) { return r.collection == &collection; })) {
			return true;
		}
	}
	return false;
}

void LanePublication::newer(ParamCollection& collection, const LaneSnapshot* snapshot) noexcept {
	collection.newest_ = snapshot;
	collection.newestPublications_++;
	// Either snapshot changing is a publication: a player refreshed on either tier sees the one that tier reads
	collection.publications_.fetch_add(1, std::memory_order_release);
	collection.repeatBuilt_ = false; // a next repeat holds the collection's own lanes too
}

bool LanePublication::reclaim(ParamCollection& collection) {
	if (collection.handed_back_.load(std::memory_order_acquire) == nullptr) {
		return true;
	}
	try {
		AudioEngine::reserveRetirements(1);
	} catch (...) {
		return false; // no room to retire it: it stays, and the render swaps nothing more in meanwhile
	}
	// The render writes it only while it is empty: once taken here, a later swap hands back another
	LaneSnapshot* replaced = collection.handed_back_.exchange(nullptr, std::memory_order_acq_rel);
	if (collection.newest_ == replaced) {
		// Nothing built since the swap: the repeat it swapped in is the newest. The render changes played_ again only
		// at a take of a later batch, which a build here would have made newest, or at a swap whose hand-back the next
		// reclaim takes
		newer(collection, collection.played());
	}
	AudioEngine::retireMemoryReserved(replaced, &LaneSnapshot::release);
	return true;
}

bool LanePublication::stagedAgainst(const ParamCollection& collection, uint32_t sourcePublications) {
	return collection.repeatBuilt_ && collection.stagedAgainst_ == sourcePublications;
}

bool LanePublication::stage(ParamCollection& collection, LaneSource lanes, uint32_t sourcePublications,
                            uint32_t builtFor) {
	if (!reclaim(collection)) {
		return false;
	}
	// The bases are the collection's own: a repeat appends nodes, never a base
	LaneSnapshot* staged = buildSnapshot(
	    lanes, [&](BaseVisit visit) { collection.forEachBase(visit); }, collection.newest(),
	    collection.cableStructure(), collection.paramRange());
	if (staged == nullptr) {
		return false;
	}
	const LaneBatch::Repeat repeat{.collection = &collection, .snapshot = staged, .built_for = builtFor};
	holdForCurrentSong(); // a job's end stages the current song's takes alone
	const auto held = std::ranges::find(g_held.repeats, &collection, &LaneBatch::Repeat::collection);
	if (held != g_held.repeats.end()) {
		if (held->snapshot != nullptr) {
			discardSnapshot(held->snapshot); // never handed over
		}
		*held = repeat;
	}
	else {
		try {
			g_held.repeats.push_back(repeat);
		} catch (...) {
			discardSnapshot(staged);
			return false;
		}
	}
	collection.stagedAgainst_ = sourcePublications;
	collection.repeatBuilt_ = true;
	return true;
}

bool LanePublication::dropRepeat(ParamCollection& collection) {
	if (!reclaim(collection)) {
		return false;
	}
	collection.repeatBuilt_ = false;
	holdForCurrentSong();
	const auto held = std::ranges::find(g_held.repeats, &collection, &LaneBatch::Repeat::collection);
	if (held != g_held.repeats.end()) {
		if (LaneSnapshot* snapshot = std::exchange(held->snapshot, nullptr)) {
			discardSnapshot(snapshot); // never handed over: the entry clears what the render holds
		}
		return true;
	}
	// The render's next repeat is its own: a batch's take clears it. Nothing to clear where it holds none, nor will
	if (collection.next_repeat_.load(std::memory_order_acquire) == nullptr && !waitingNames(collection)) {
		return true;
	}
	try {
		g_held.repeats.push_back({.collection = &collection, .snapshot = nullptr, .built_for = 0});
	} catch (...) {
		return false;
	}
	return true;
}

bool LanePublication::canSwap(const ParamCollection& collection, uint32_t appended) {
	return collection.next_repeat_.load(std::memory_order_relaxed) != nullptr && collection.nextRepeatFor_ == appended
	       && collection.handed_back_.load(std::memory_order_acquire) == nullptr;
}

void LanePublication::swap(ParamCollection& collection) {
	// The render's own: only a batch's take installs one, and only the render takes
	LaneSnapshot* next = collection.next_repeat_.exchange(nullptr, std::memory_order_acq_rel);
	if (next == nullptr) {
		return;
	}
	collection.handed_back_.store(collection.played_.exchange(next, std::memory_order_acq_rel),
	                              std::memory_order_release);
	collection.publications_.fetch_add(1, std::memory_order_release);
	ParamCollection::noteSetChanged();
}

bool LanePublication::holding() noexcept {
	return !g_held.empty();
}

LaneBatch LanePublication::handOver() {
	g_held.seal();
	g_heldSong = nullptr;
	return std::move(g_held); // the move leaves it empty
}

void LanePublication::handedOver(LaneBatch& lanes) noexcept {
	if (lanes.empty()) {
		return; // names no collection: nothing to withdraw from it
	}
	lanes.nextWaiting_ = g_waiting;
	g_waiting = &lanes;
}

void LanePublication::holdForCurrentSong() noexcept {
	if (g_heldSong != nullptr && g_heldSong != currentSong) {
		untaken(g_held); // built for a song swapped out since: never handed over with the current song's
	}
	g_heldSong = currentSong;
}

void LanePublication::untaken(LaneBatch& lanes) noexcept {
	for (LaneBatch::Lane& lane : lanes.lanes) {
		LaneSnapshot* snapshot = std::exchange(lane.snapshot, nullptr);
		if (lane.collection != nullptr && lane.collection->newest_ == snapshot) {
			newer(*lane.collection, lane.collection->played()); // nothing newer held: the render plays on what it does
			mark(*lane.collection);
		}
		if (snapshot != nullptr) {
			discardSnapshot(snapshot);
		}
	}
	for (LaneBatch::Repeat& repeat : lanes.repeats) {
		if (LaneSnapshot* snapshot = std::exchange(repeat.snapshot, nullptr)) {
			discardSnapshot(snapshot);
		}
		if (repeat.collection != nullptr) {
			repeat.collection->repeatBuilt_ = false; // the next restage builds it again
		}
	}
	lanes.lanes.clear();
	lanes.repeats.clear();
}

void LanePublication::dropHeldNotOf(const Song& song) noexcept {
	if (g_heldSong == nullptr || g_heldSong == &song) {
		return;
	}
	untaken(g_held);
	g_heldSong = nullptr;
}

void LanePublication::forget(LaneBatch& lanes) noexcept {
	for (LaneBatch** link = &g_waiting; *link != nullptr; link = &(*link)->nextWaiting_) {
		if (*link == &lanes) {
			*link = lanes.nextWaiting_;
			lanes.nextWaiting_ = nullptr;
			return;
		}
	}
}

void LanePublication::retireDisplaced(const LaneBatch& lanes) noexcept {
	if (!lanes.taken()) {
		return; // the render may still be writing them
	}
	const auto held = static_cast<std::size_t>(
	    std::ranges::count_if(lanes.displaced_, [](const LaneSnapshot* s) { return s != nullptr; }));
	if (held == 0) {
		return;
	}
	try {
		AudioEngine::reserveRetirements(held);
	} catch (...) {
		return; // no room: the batch frees them when it goes
	}
	// The render may still be in a block that reads one: retired, not freed
	for (LaneSnapshot*& displaced : lanes.displaced_) {
		if (displaced != nullptr) {
			AudioEngine::retireMemoryReserved(std::exchange(displaced, nullptr), &LaneSnapshot::release);
		}
	}
}

void LanePublication::giveBack(LaneBatch&& lanes, const Song& song) noexcept {
	forget(lanes);
	if (&song != currentSong) {
		untaken(lanes); // held for the current song alone
		return;
	}
	dropHeldNotOf(song);
	if (g_held.empty()) {
		g_held = std::move(lanes);
		// Entries withdrawn while it waited are no longer held
		std::erase_if(g_held.lanes, [](const LaneBatch::Lane& lane) { return lane.collection == nullptr; });
		std::erase_if(g_held.repeats, [](const LaneBatch::Repeat& repeat) { return repeat.collection == nullptr; });
		g_heldSong = g_held.empty() ? nullptr : &song;
		return;
	}
	// What was held since is newer, built from these: theirs go
	const auto rehold = [](auto& entry, auto& into) noexcept {
		if (entry.collection == nullptr) {
			return true;
		}
		if (std::ranges::contains(into, entry.collection, [](const auto& e) { return e.collection; })) {
			if (auto* snapshot = std::exchange(entry.snapshot, nullptr)) {
				discardSnapshot(snapshot);
			}
			return true;
		}
		try {
			into.push_back(entry);
		} catch (...) {
			return false;
		}
		entry.snapshot = nullptr;
		return true;
	};
	for (LaneBatch::Lane& lane : lanes.lanes) {
		if (!rehold(lane, g_held.lanes)) {
			// No room to hold it: the render plays on what it plays, and the next walk builds it again
			discardSnapshot(std::exchange(lane.snapshot, nullptr));
			newer(*lane.collection, lane.collection->played());
			mark(*lane.collection);
		}
	}
	for (LaneBatch::Repeat& repeat : lanes.repeats) {
		if (!rehold(repeat, g_held.repeats)) {
			// No room: the next restage builds it again
			if (LaneSnapshot* snapshot = std::exchange(repeat.snapshot, nullptr)) {
				discardSnapshot(snapshot);
			}
			repeat.collection->repeatBuilt_ = false;
		}
	}
	lanes.lanes.clear();
	lanes.repeats.clear();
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
	const LaneSnapshot* published = collection.newest();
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

/// @p old's lane for @p key, held once more, where it holds @p lane unchanged; else a copy of @p lane (nullptr when out
/// of memory).
const PublishedLane* sharedOrCopied(const LaneSnapshot* old, int32_t key, const project::DocAutoParam& lane) {
	const PublishedLane* kept = (old != nullptr) ? old->find(key) : nullptr;
	if (kept != nullptr && kept->equals(lane)) {
		PublishedLane::hold(*kept);
		return kept;
	}
	return PublishedLane::copyOf(lane);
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
			LaneSnapshot::release_filled(next, filled);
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
		LaneSnapshot::release_filled(next, filled);
		return nullptr;
	}
	// Both passes read the same collection: a release walks every entry, so none may be left unfilled
	deluge::contract::check(filled == entries.size(), "E501"_f);
	std::ranges::sort(entries, {}, &LaneSnapshot::Entry::key);
	return next;
}

void discardSnapshot(const LaneSnapshot* snapshot) {
	LaneSnapshot::release(const_cast<LaneSnapshot*>(snapshot));
}

bool LanePublication::publish(ParamCollection& collection) {
	// What the render's last swap handed back first: the newest may be the repeat it swapped in
	if (!reclaim(collection)) {
		return false;
	}
	// One read of the collection. Out of memory for it, the newest snapshot stays and the collection marked
	if (!gatherScratch(collection)) {
		return false;
	}
	const std::span<const LaneRow> rows = scratchRows();
	if (collection.newest() != nullptr && matches(collection, rows)) {
		return true;
	}
	LaneSnapshot* next = buildSnapshot(rows, collection.newest(), collection.cableStructure(), collection.paramRange());
	if (next == nullptr) {
		return false;
	}
	// Held for the next batch, in place of one held since the last: that one never reached the render
	holdForCurrentSong(); // the walk visits the current song alone
	const auto held = std::ranges::find(g_held.lanes, &collection, &LaneBatch::Lane::collection);
	if (held != g_held.lanes.end()) {
		discardSnapshot(std::exchange(held->snapshot, next));
	}
	else {
		try {
			g_held.lanes.push_back({.collection = &collection, .snapshot = next});
		} catch (...) {
			discardSnapshot(next);
			return false;
		}
	}
	newer(collection, next);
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
		if (!collection.lanesDirty_ && collection.newest() != nullptr) {
			return;
		}
		if (!publish(collection)) {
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

int32_t LanePublication::check(Song& song) {
	int32_t differing = 0;
	forEachPlayedCollection(song, [&](ParamCollection& collection, ParamManagerForTimeline&) {
		if (collection.newest() != nullptr && !matches(collection)) {
			differing++;
		}
	});
	return differing;
}

std::optional<LaneSnapshot*> LanePublication::buildDirect(ParamCollection& collection) {
	if (!reclaim(collection) || !gatherScratch(collection)) {
		return std::nullopt;
	}
	const std::span<const LaneRow> rows = scratchRows();
	const bool newestIsLanes = collection.newest() != nullptr && matches(collection, rows);
	// Inside an operation a bind builds only a set whose lanes are whole: one never built (made whole before it is
	// bound: a preset's, a clone's, a replaced instrument's), or one the operation has not written since its lanes were
	// last built
	deluge::contract::check(
	    g_operations == 0 || collection.newest() == nullptr || !collection.lanesDirty_ || newestIsLanes, "E499"_f);
	// What the render plays is its lanes only where nothing newer is held or waits for it. The interaction tier reads
	// played_ here with the render running: a take or swap only ever replaces it with a snapshot held alive meanwhile
	const LaneSnapshot* played = collection.played_.load(std::memory_order_acquire);
	if (played != nullptr && played == collection.newest() && newestIsLanes) {
		return nullptr;
	}
	LaneSnapshot* next = buildSnapshot(rows, collection.newest(), collection.cableStructure(), collection.paramRange());
	return next != nullptr ? std::optional{next} : std::nullopt;
}

void LanePublication::installDirect(ParamCollection& collection, ParamManagerForTimeline& manager,
                                    LaneSnapshot* snapshot) noexcept {
	// Nothing older may be taken after it: what is held or waits for the collection goes (built before it)
	static_cast<void>(withdraw(collection));
	newer(collection, snapshot);
	LaneSnapshot* replaced = collection.played_.exchange(snapshot, std::memory_order_acq_rel);
	if (replaced != nullptr) {
		AudioEngine::retireMemoryReserved(replaced, &LaneSnapshot::release); // into the room its build made
	}
	collection.publications_.fetch_add(1, std::memory_order_release);
	ParamCollection::noteSetChanged();
	if (replaced != nullptr) { // a first install replaces the model the render read, which holds the same lanes
		collection.scheduleNow();
		manager.scheduleNow();
	}
}

namespace {
/// Whether a DirectInstall may build now: on the interaction tier, no section holding the render off (the build
/// allocates). Inside an operation too: a bind there needs its snapshot at once, and builds only whole sets (E499).
bool mayBuildDirect() {
	return !deluge::memory::onRenderTier() && deluge_tier_current() == DELUGE_TIER_INTERACTION
	       && deluge_audio_excluded_depth() == 0;
}
} // namespace

DirectInstall::~DirectInstall() {
	for (const Entry& entry : entries_) {
		discardSnapshot(entry.snapshot);
	}
}

bool DirectInstall::build(ParamCollection& collection, ParamManagerForTimeline& manager) {
	if (!mayBuildDirect()) {
		return false;
	}
	const std::optional<LaneSnapshot*> built = LanePublication::buildDirect(collection);
	if (!built) {
		return false;
	}
	if (*built == nullptr) {
		return true; // the render plays its lanes
	}
	try {
		entries_.push_back({.collection = &collection, .manager = &manager, .snapshot = *built});
		// Room to retire what each install replaces, made now so the install cannot fail
		AudioEngine::reserveRetirements(entries_.size());
	} catch (...) {
		if (!entries_.empty() && entries_.back().snapshot == *built) {
			entries_.pop_back();
		}
		discardSnapshot(*built);
		return false;
	}
	return true;
}

bool DirectInstall::build(ParamManagerForTimeline& manager) {
	bool built = true;
	for (ParamCollectionSummary& summary : manager.summaries) {
		if (summary.paramCollection == nullptr) {
			break;
		}
		built = build(*summary.paramCollection, manager) && built;
	}
	return built;
}

void DirectInstall::install(Reach reach) noexcept {
	const deluge::memory::NoAllocationScope noAllocation;
	for (const Entry& entry : entries_) {
#ifdef DELUGE_HOST
		// Held with the render running; or Unreached, yet named by a batch handed over for the render to take. A song
		// not yet current binds its own players, which the render does not play, and may keep entries held from when
		// it was current, which never reached the render: neither is reach
		const bool inReach = reach == Reach::Held ? deluge_audio_excluded_depth() == 0
		                                          : LanePublication::waitingNames(*entry.collection);
		g_directInstallsInReach += inReach ? 1 : 0;
#else
		static_cast<void>(reach);
#endif
		LanePublication::installDirect(*entry.collection, *entry.manager, entry.snapshot);
	}
	entries_.clear();
}

int32_t LanePublication::stagedLeft(Song& song) {
	int32_t left = 0;
	forEachPlayedCollection(song, [&](ParamCollection& collection, ParamManagerForTimeline&) {
		if (collection.next_repeat_.load(std::memory_order_acquire) != nullptr
		    || collection.handed_back_.load(std::memory_order_acquire) != nullptr) {
			left++;
		}
	});
	return left;
}

bool installUnreached(ParamManagerForTimeline& manager) {
	DirectInstall direct;
	const bool built = direct.build(manager);
	direct.install(DirectInstall::Reach::Unreached);
	return built;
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
		// The engine sets follow the operation's structural edits now, and its lanes are built, held for the job's
		// batch: the render plays neither before it takes that batch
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

LaneBatch::LaneBatch(LaneBatch&& other) noexcept
    : lanes(std::move(other.lanes)), repeats(std::move(other.repeats)), displaced_(std::move(other.displaced_)),
      taken_(other.taken_.exchange(false, std::memory_order_relaxed)) {
	other.lanes.clear();
	other.repeats.clear();
	other.displaced_.clear();
}

LaneBatch& LaneBatch::operator=(LaneBatch&& other) noexcept {
	if (this != &other) {
		release();
		lanes = std::exchange(other.lanes, {});
		repeats = std::exchange(other.repeats, {});
		displaced_ = std::exchange(other.displaced_, {});
		taken_.store(other.taken_.exchange(false, std::memory_order_relaxed), std::memory_order_relaxed);
	}
	return *this;
}

LaneBatch::~LaneBatch() {
	release();
}

void LaneBatch::release() noexcept {
	LanePublication::forget(*this);
	if (taken()) {
		for (LaneSnapshot* displaced : displaced_) {
			if (displaced != nullptr) {
				LaneSnapshot::release(displaced);
			}
		}
	}
	else {
		LanePublication::untaken(*this); // a collection whose newest it holds plays on, marked
	}
	lanes.clear();
	repeats.clear();
	displaced_.clear();
	taken_.store(false, std::memory_order_relaxed);
}

void LaneBatch::seal() {
	displaced_.assign(lanes.size() + repeats.size(), nullptr);
}

void LaneBatch::take() const noexcept {
	std::size_t at = 0;
	for (const Lane& lane : lanes) {
		LaneSnapshot* displaced = nullptr;
		if (lane.collection != nullptr) {
			displaced = lane.collection->played_.exchange(lane.snapshot, std::memory_order_acq_rel);
			lane.collection->publications_.fetch_add(1, std::memory_order_release);
			if (displaced != nullptr) { // a first snapshot replaces nothing the render played
				lane.collection->scheduleNow();
				if (deluge::players::Binding* binding = lane.collection->binding()) {
					binding->schedule_all_now(); // the player's engine too, as its manager's scheduleNow brings it
				}
			}
		}
		displaced_[at++] = displaced;
	}
	for (const Repeat& repeat : repeats) {
		LaneSnapshot* displaced = nullptr;
		if (repeat.collection != nullptr) {
			displaced = repeat.collection->next_repeat_.exchange(repeat.snapshot, std::memory_order_acq_rel);
			repeat.collection->nextRepeatFor_ = repeat.built_for;
		}
		displaced_[at++] = displaced;
	}
	if (!lanes.empty()) {
		ParamCollection::noteSetChanged();
	}
	// Last: until it is stored, a going collection's withdrawal holds the render off, as the take may still reach it
	taken_.store(true, std::memory_order_release);
}

void publishDirtyLanes(bool settle) {
	LanePublication::publishDirty(settle);
}

bool publishSongLanes(Song& song) {
	uint32_t collections = 0;
	return publishSongLanes(song, collections);
}

bool publishSongLanes(Song& song, uint32_t& collections) {
	collections = 0;
	// The current song's lanes ride its batch, with its rows
	deluge::contract::check(&song != currentSong, "E498"_f);
	if (!mayBuildDirect()) {
		return false;
	}
	DirectInstall direct;
	bool built = true;
	forEachPlayedCollection(song, [&](ParamCollection& collection, ParamManagerForTimeline& manager) {
		collections++;
		built = direct.build(collection, manager) && built;
	});
	direct.install(DirectInstall::Reach::Unreached); // the render reaches none of it before the swap
	return built;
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

/// @brief [task] DirectInstall installs of a collection the render may be reading (directInstallsInReach()), for the
///        golden harness's exit check.
extern "C" uint32_t deluge_lane_direct_installs_in_reach(void) {
#ifdef DELUGE_HOST
	return deluge::modulation::directInstallsInReach();
#else
	return 0;
#endif
}

/// @brief [task] Collections that went on the render, their lane snapshots left unfreed, for the golden harness's exit
///        check.
extern "C" uint32_t deluge_render_lane_releases(void) {
#if ALPHA_OR_BETA_VERSION
	return deluge::modulation::renderLaneReleases;
#else
	return 0;
#endif
}
