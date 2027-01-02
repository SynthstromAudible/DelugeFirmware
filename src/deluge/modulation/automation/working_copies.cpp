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

#include "modulation/automation/working_copies.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "model/channel/instance_copy.h"
#include "model/edits/lane_capture.h"
#include "model/edits/write_recorder.h"
#include "model/lane_owner.h"
#include "modulation/action/action_type.h"
#include "project/lane_write_scope.h"

#include "model/channel/working_copy_table.h"

#include "base/function_ref.h"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/action/history.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/lane_target.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/staged_repeat.h"
#include "playback/recording_pass.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/playing_value.h"
#include "project/edit_guard.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"

import std.compat;

namespace deluge::modulation {

#if ALPHA_OR_BETA_VERSION
uint32_t workingCopyOverflows = 0;
uint32_t latchWritesWithoutCopy = 0;
uint32_t renderTakeEnds = 0;
#endif

void noteLatchWithoutCopy() {
#if ALPHA_OR_BETA_VERSION
	latchWritesWithoutCopy++;
#endif
}

namespace {
/// One lane's working copy: what it is a copy of, and the copy. A payload with no copy is an empty slot's.
struct LaneCopy {
	ParamCollection* collection = nullptr; ///< compared by address; reached only while it is alive
	uint32_t serial = 0;
	int32_t paramId = 0;
	/// The lane's address, which the commit notes it by for the take's step; none for a lane with no owner in a song.
	std::optional<project::ParamAddress> address;
	project::DocAutoParam* copy = nullptr;
	/// [render] or [interaction]: the repeats of its arrangement take (deluge::modulation::TakeRepeats) the copy holds
	/// the automation of. The render appends the next into a live copy at the take's loop end; the interaction tier
	/// appends each counted into a copy that does not hold it yet.
	uint32_t held = 0;

	/// @return Whether the slot holds a copy.
	[[nodiscard]] bool holds_copy() const noexcept { return copy != nullptr; }
	/// @return The copy's memory to free; the payload is left empty.
	[[nodiscard]] channel::RetiredCopy take_copy() noexcept;
};

using Table = channel::WorkingCopyTable<LaneCopy, kWorkingCopies>;
using Entry = Table::Slot;

/// [interaction] -> [render] Changed only with the render held off, but for `written` and `ended`.
Table g_table;

/// [interaction] A take ended for some lanes since the commit last asked.
bool g_takeEnded = false;

void countOverflow() {
#if ALPHA_OR_BETA_VERSION
	workingCopyOverflows++;
#endif
}

void destroyCopy(void* copy) {
	static_cast<project::DocAutoParam*>(copy)->~DocAutoParam();
	memory::dealloc(copy);
}

channel::RetiredCopy LaneCopy::take_copy() noexcept {
	return {.memory = std::exchange(copy, nullptr), .destroy = &destroyCopy};
}

/// A copy of @p model with room for @p room more nodes, or nullptr when out of memory.
project::DocAutoParam* copyOf(const project::DocAutoParam& model, size_t room) {
	void* memory = memory::alloc_sdram(sizeof(project::DocAutoParam), alignof(project::DocAutoParam));
	if (memory == nullptr) {
		return nullptr;
	}
	try {
		auto* copy = new (memory) project::DocAutoParam(model);
		if (copy->write_nodes().reserveExtra(static_cast<int32_t>(room))) {
			return copy;
		}
		copy->~DocAutoParam();
	} catch (...) {
		// out of memory copying the nodes
	}
	memory::dealloc(memory);
	return nullptr;
}

/// Call @p visit with the stack of each param manager @p song plays: its own, each clip's and each note row's.
void forEachOwner(Song& song, deluge::base::function_ref<void(ModelStackWithThreeMainThings&)> visit) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	visit(*song.setupModelStackWithSongAsTimelineCounter(memory));
	const auto visitClip = [&](Clip* clip) {
		const deluge::model::LaneOwner output =
		    (clip->output != nullptr) ? deluge::model::owner_of(*clip->output) : deluge::model::LaneOwner{};
		visit(*setupModelStackWithThreeMainThingsButNoNoteRow(memory, &song, output, clip, &clip->paramManager));
		if (clip->type != ClipType::INSTRUMENT) {
			return;
		}
		auto* instrumentClip = static_cast<InstrumentClip*>(clip);
		for (int32_t i = 0; i < std::ssize(instrumentClip->noteRows); i++) {
			NoteRow& row = instrumentClip->noteRows[i];
			const deluge::model::LaneOwner owner = (row.drum != nullptr) ? deluge::model::owner_of(*row.drum) : output;
			visit(*setupModelStackWithThreeMainThingsIncludingNoteRow(
			    memory, &song, clip, instrumentClip->getNoteRowId(&row, i), &row, owner, &row.params()));
		}
	};
	for (Clip* clip : AllClips::everywhere(&song)) {
		visitClip(clip);
	}
	for (Clip* clip : deluge::channel::pending_made_clips(song)) {
		visitClip(clip); // a take the render made since the last commit plays too
	}
}

/// The lane @p paramId of @p summary's collection, owned by @p owner; none where the collection holds no such param.
std::optional<bridge::LaneTarget> laneIn(ModelStackWithThreeMainThings& owner, ParamCollectionSummary& summary,
                                         int32_t paramId) {
	ParamCollection& collection = *summary.paramCollection;
	const ModelStackWithAutoParam* stack =
	    collection.getAutoParamFromId(owner.addParamCollectionAndId(&collection, &summary, paramId));
	if (stack == nullptr || stack->autoParam == nullptr) {
		return std::nullopt;
	}
	return bridge::target_of(*stack, std::nullopt);
}

/// Empty @p entry, with the render held off.
void clear(Entry& entry) {
	WorkingCopies::count(*entry.payload.collection, -1);
	Table::empty(entry);
}

/// The handle of the copy @p entry holds.
CopyHandle handleOf(const Entry& entry) {
	return g_table.handle_of(entry);
}

/// The entry holding the working copy of lane @p key of @p collection, live or ended, if any.
Entry* entryOf(const ParamCollection& collection, int32_t key) {
	if (!collection.hasWorkingCopies()) {
		return nullptr;
	}
	for (Entry& entry : g_table.slots()) {
		if (entry.payload.copy != nullptr && entry.payload.collection == &collection && entry.payload.paramId == key
		    && entry.payload.serial == collection.serial()) {
			return &entry;
		}
	}
	return nullptr;
}

#if ALPHA_OR_BETA_VERSION
/// [render] Working copies whose take ended at an arrangement take's loop end because the render could not append the
/// repeat into them.
uint32_t g_copiesEndedAtLoopEnd = 0;
#endif

/// Whether @p entry holds a copy whose take goes on.
bool live(const Entry& entry) {
	return Table::live(entry);
}

/// Free the copies of the entries @p pick picks, each once the render cannot be reading it (the table's release); a
/// collection whose ended copy is freed is marked for the next publish, which plays its lanes from the model again.
/// @return Whether an ended copy was freed.
template <typename Pick>
bool release(Pick pick) {
	return g_table.release(pick, [](LaneCopy& lane, bool ended) {
		if (ended) {
			markLanesChanged(*lane.collection);
		}
		WorkingCopies::count(*lane.collection, -1);
	});
}
} // namespace

void WorkingCopies::count(ParamCollection& collection, int32_t delta) {
	collection.workingCopies_ = static_cast<uint8_t>(collection.workingCopies_ + delta);
	collection.workingCopyChanges_++;
	ParamCollection::noteSetChanged();
}

WorkingCopy makeWorkingCopy(const bridge::LaneTarget& lane, size_t room, Hold hold) {
	const deluge::project::LaneWriteScope lane_scope{deluge::project::LaneWrite::Fresh}; // a copy being built
	ParamCollection& collection = *lane.collection;
	if (WorkingCopy existing = find_working_copy(collection, lane.param_id); existing.copy != nullptr) {
		if (hold == Hold::TAKE) {
			g_table.slots()[existing.handle.index].hold = Hold::TAKE;
		}
		return existing;
	}
	Entry* slot = g_table.free_slot();
	if (slot == nullptr) {
		countOverflow();
		return {};
	}
	// The take's step, opened here where none is: the commit lands the copy's lane in it as a pair
	(void)actionLogger.step_for(ActionType::RECORD, playback::current_pass());
	// A lane of an arrangement take: the model holds every repeat counted, so the copy does
	const TakeRepeats* repeats = takeRepeatsOf(lane);
	if (repeats != nullptr && repeats->inModel != repeats->appended.load(std::memory_order_acquire)) {
		catchUpArrangementTakes(*lane.song);
	}
	project::DocAutoParam* copy = copyOf(*bridge::doc_of(lane), room);
	if (copy == nullptr) {
		countOverflow();
		return {};
	}
	std::optional<AudioExcludedSection> section{std::in_place};
	(void)g_table.install(*slot,
	                      LaneCopy{.collection = &collection,
	                               .serial = collection.serial(),
	                               .paramId = lane.param_id,
	                               .address = bridge::address_of(lane),
	                               .copy = copy,
	                               .held = repeats != nullptr ? repeats->inModel : 0},
	                      hold);
	WorkingCopies::count(collection, 1);
	section.reset();
	// A loop end since the take was caught up counted a repeat the copy, made before it was live, lacks
	if (repeats != nullptr && repeats->appended.load(std::memory_order_acquire) != slot->payload.held) {
		catchUpArrangementTakes(*lane.song);
	}
	return {.copy = copy, .handle = handleOf(*slot)};
}

WorkingCopy find_working_copy(const ParamCollection& collection, int32_t paramId) {
	if (!collection.hasWorkingCopies()) {
		return {};
	}
	for (const Entry& entry : g_table.slots()) {
		if (entry.payload.collection == &collection && entry.payload.paramId == paramId
		    && entry.payload.serial == collection.serial() && live(entry)) {
			return {.copy = entry.payload.copy, .handle = handleOf(entry)};
		}
	}
	return {};
}

project::DocAutoParam* copy_at(CopyHandle handle) {
	const Entry* entry = g_table.at(handle);
	return entry != nullptr ? entry->payload.copy : nullptr;
}

project::DocAutoParam* workingCopy(const ParamCollection& collection, int32_t paramId) {
	if (!collection.hasWorkingCopies()) {
		return nullptr;
	}
	for (const Entry& entry : g_table.slots()) {
		if (entry.payload.collection == &collection && entry.payload.paramId == paramId
		    && entry.payload.serial == collection.serial() && live(entry)) {
			return entry.payload.copy;
		}
	}
	return nullptr;
}

void noteWorkingCopyWritten(const project::DocAutoParam& copy) {
	for (Entry& entry : g_table.slots()) {
		if (entry.payload.copy == &copy) {
			entry.written = true;
			return;
		}
	}
}

void commitWorkingCopies() {
	// Held while written, and not written since the last commit: released below unless the render writes it first
	std::array<bool, kWorkingCopies> idle{};
	{
		// The arrangement takes caught up first, with the render held off until the copies are committed: a committed
		// copy then holds the repeats the model counts, and no more
		AudioExcludedSection section;
		if (currentSong != nullptr) {
			catchUpArrangementTakes(*currentSong);
		}
		// The pass's step holds each lane committed as a pair, through the pass's records-behind run: its before is
		// the lane before the render wrote anything, the render writing only its copies until a commit. A record that
		// opens no step (an arrangement record's) lands in the newest step. A commit an undo makes (releasing the
		// copies) lands in none: the step reverting is the take's
		std::optional<edits::LaneCapture> capture;
		if (currentSong != nullptr && !actionLogger.reverting()) {
			if (actionLogger.may_open_step(ActionType::RECORD)) {
				capture.emplace(model::pass_run(playback::current_pass()), *currentSong);
			}
			else {
				capture.emplace(*currentSong);
			}
		}
		const project::EditGuard guard{project::ModelEdit::NodeKernel};
		for (size_t i = 0; i < g_table.slots().size(); i++) {
			Entry& entry = g_table.slots()[i];
			// An ended copy the render wrote before its take ended is committed too: the render no longer writes it
			if (entry.payload.copy == nullptr) {
				continue;
			}
			if (!entry.written) {
				idle[i] = live(entry) && entry.hold == Hold::WRITES;
				continue;
			}
			if (project::DocAutoParam* model = entry.payload.collection->findDocParamForKey(entry.payload.paramId)) {
				if (capture && entry.payload.address) {
					const project::LaneWriteScope commit_scope{project::LaneWrite::RecordingCommit};
					currentSong->project.note_lane(*entry.payload.address, *model, deluge::edits::recorder());
				}
				*model = *entry.payload.copy;
				// The model and the copy share the committed version: the copy takes one of its own, with room, so
				// the render writes it without allocating
				const project::LaneWriteScope copy_scope{project::LaneWrite::Fresh};
				reserveForRecordedWrite(entry.payload.copy->write_nodes());
				markLanesChanged(*entry.payload.collection);
			}
			entry.written = false;
		}
	}
	const Entry* first = g_table.slots().data();
	if (release([&](const Entry& entry) {
		    return entry.ended.load(std::memory_order_relaxed) || (idle[&entry - first] && !entry.written);
	    })) {
		g_takeEnded = true;
	}
}

void releaseWorkingCopies() {
	commitWorkingCopies();
	(void)release([](const Entry&) { return true; });
	g_takeEnded = true;
}

void endTake(ParamCollection& collection) {
	if (!collection.hasWorkingCopies()) {
		return;
	}
	if (memory::onRenderTier()) {
#if ALPHA_OR_BETA_VERSION
		renderTakeEnds++;
#endif
		for (Entry& entry : g_table.slots()) {
			if (entry.payload.collection == &collection && live(entry)) {
				entry.ended.store(true, std::memory_order_relaxed);
			}
		}
		return;
	}
	applyRecordQueue();
	commitWorkingCopies();
	(void)release([&](const Entry& entry) { return entry.payload.collection == &collection; });
	g_takeEnded = true;
}

bool takeEndedSinceLastAsked() {
	return std::exchange(g_takeEnded, false);
}

void dropWorkingCopies(ParamCollection& collection) {
	if (!collection.hasWorkingCopies()) {
		return;
	}
	std::optional<AudioExcludedSection> section;
	if (!memory::onRenderTier()) {
		section.emplace();
	}
	for (Entry& entry : g_table.slots()) {
		if (entry.payload.collection == &collection) {
			project::DocAutoParam* copy = entry.payload.copy;
			clear(entry);
			destroyCopy(copy);
		}
	}
}

void copyOverriddenLanes(Song& song) {
	// Which lanes are overriding is the players' state: read with the render held off, one owner at a time; the copies
	// are made after.
	struct Overridden {
		ParamCollectionSummary* summary;
		int32_t paramId;
	};
	std::vector<Overridden> overridden;
	overridden.reserve(kWorkingCopies);
	forEachOwner(song, [&](ModelStackWithThreeMainThings& owner) {
		overridden.clear();
		{
			AudioExcludedSection section;
			for (ParamCollectionSummary& summary : owner.paramManager->summaries) {
				if (summary.paramCollection == nullptr) {
					break;
				}
				summary.paramCollection->forEachLane([&](int32_t paramId, const project::DocAutoParam&) {
					const std::optional<bridge::LaneTarget> lane = laneIn(owner, summary, paramId);
					// The player's cursor, where one plays the lane: overrides are the executor's
					if (lane
					    && players::playingOverride(*lane).value_or(false)) { // a set no player plays has no override
						overridden.push_back({&summary, paramId});
					}
				});
			}
		}
		for (const Overridden& lane : overridden) {
			if (const std::optional<bridge::LaneTarget> found = laneIn(owner, *lane.summary, lane.paramId)) {
				(void)makeWorkingCopy(*found, kNodesPerRecordedWrite);
			}
		}
	});
}

bool appendRepeatToCopy(ParamCollection& collection, int32_t key, uint32_t repeat, const project::DocAutoParam* src,
                        const RepeatArgs& args) {
	Entry* entry = entryOf(collection, key);
	if (entry == nullptr) {
		return false;
	}
	// A copy behind the take (none is, as made from a caught-up take) still takes the repeat at its own place
	if (entry->payload.held <= repeat) {
		if (src != nullptr && !src->nodes().empty()) {
			// A live copy is the render's while it plays: written with it held off
			std::optional<AudioExcludedSection> section;
			if (live(*entry)) {
				section.emplace();
			}
			project::appendParam(collection.frameOf(key), *entry->payload.copy, *src, args.offset,
			                     args.reverseThisRepeatWithLength, args.pingpongingGenerally);
			entry->written = true;
		}
		entry->payload.held = repeat + 1;
	}
	return true;
}

void appendRepeatIntoCopies(ParamCollection& collection, ParamCollection& source,
                            const ParamCollectionSummary& sourceSummary, uint32_t repeat, const RepeatArgs& args) {
	if (!collection.hasWorkingCopies()) {
		return;
	}
	const LaneSnapshot* published = source.played();
	collection.forEachAppendedKey(source, sourceSummary, [&](int32_t key) {
		Entry* entry = entryOf(collection, key);
		if (entry == nullptr || !live(*entry)) {
			return;
		}
		const PublishedLane* src = published != nullptr ? published->find(key) : nullptr;
		const size_t room = src != nullptr ? project::appendParamRoom(src->count) : 0;
		project::DocAutoParam& copy = *entry->payload.copy;
		if (entry->payload.held != repeat || published == nullptr
		    || copy.nodes().capacity() < copy.nodes().size() + room) {
			// Behind the take, its source lane not published, or no room: the take ends for it, as for lanes edited
			// all at once, and the next commit carries it into the model, which the repeat is appended to
			entry->ended.store(true, std::memory_order_relaxed);
#if ALPHA_OR_BETA_VERSION
			g_copiesEndedAtLoopEnd++;
#endif
			return;
		}
		if (src != nullptr) {
			// The take's copy and its source are one owner's: the baseline published with the source is the copy's
			project::appendParam(published->frame(key), copy, src->view(published->frame(key)), args.offset,
			                     args.reverseThisRepeatWithLength, args.pingpongingGenerally);
			entry->written = true;
		}
		entry->payload.held++;
	});
}

void reserveRepeatInCopies(ParamCollection& collection, ParamCollection& source,
                           const ParamCollectionSummary& sourceSummary) {
	if (!collection.hasWorkingCopies()) {
		return;
	}
	// The render appends from what it plays: the newest once its batch is taken, what it played until then
	const LaneSnapshot* newest = source.newest();
	const LaneSnapshot* played = source.played();
	collection.forEachAppendedKey(source, sourceSummary, [&](int32_t key) {
		Entry* entry = entryOf(collection, key);
		const PublishedLane* fromNewest = newest != nullptr ? newest->find(key) : nullptr;
		const PublishedLane* fromPlayed = played != nullptr ? played->find(key) : nullptr;
		if (entry == nullptr || !live(*entry) || (fromNewest == nullptr && fromPlayed == nullptr)) {
			return;
		}
		const uint32_t count =
		    std::max(fromNewest != nullptr ? fromNewest->count : 0U, fromPlayed != nullptr ? fromPlayed->count : 0U);
		// Room for the repeat beside the room the copy keeps for recorded writes
		const size_t room = project::appendParamRoom(count) + kNodesPerRecordedWrite;
		AudioExcludedSection section;
		if (entry->payload.copy->nodes().capacity() < entry->payload.copy->nodes().size() + room) {
			(void)entry->payload.copy->write_nodes().reserveExtra(static_cast<int32_t>(room));
		}
	});
}

uint32_t copiesEndedAtLoopEnd() {
#if ALPHA_OR_BETA_VERSION
	return g_copiesEndedAtLoopEnd;
#else
	return 0;
#endif
}

size_t workingCopiesHeld() {
	return g_table.held();
}

} // namespace deluge::modulation
