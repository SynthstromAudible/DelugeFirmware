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
#include "model/channel/instance_copy.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/clip/clip_writes.h"
#include "model/clip/unlisted_clips.h"
#include "model/consequence/consequence.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/recording.h"
#include "model/edits/take_edits.h"
#include "model/topology/instance_list.h"
#include "modulation/action/action_type.h"
#include "playback/recording_pass.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/step_owner.h"
#include "model/channel/working_copy_table.h"
#include "model/clip/clip.h"
#include "model/clip/clip_view.h"
#include "model/edits/instance_edits.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "project/containers.h"
#include "project/song.h"
#include "util/exceptions.h"

import std.compat;
import deluge.project.takes;
import deluge.project.transaction;

namespace deluge::channel {

namespace {

/// One instance a take made, as its copy holds it until the store has it whole.
struct TakeEntry {
	Clip* clip = nullptr;
	int32_t pos = 0;
	int32_t length = 0;
	bool open = false;     ///< still growing: the output's current take instance
	bool undoable = false; ///< a linear take's own: the commit records its creation and its final length
	bool removed = false;  ///< ended where it began: the commit takes it out of the store, if there
	std::optional<project::InstanceId> applied; ///< the store's id once committed
	int32_t applied_length = 0;                 ///< what the store holds
	Clip* applied_clip = nullptr;               ///< what the store holds
};

/// One recording output's take instances: a payload of the working-copy table.
struct InstanceCopy {
	Output* output = nullptr;
	TakeEntry* entries = nullptr; ///< room for kTakeEntries
	uint8_t count = 0;

	[[nodiscard]] bool holds_copy() const noexcept { return entries != nullptr; }
	[[nodiscard]] RetiredCopy take_copy() noexcept {
		return {.memory = std::exchange(entries, nullptr), .destroy = &destroy_entries};
	}
	static void destroy_entries(void* memory) {
		auto* entries = static_cast<TakeEntry*>(memory);
		for (std::size_t i = 0; i < kTakeEntries; i++) {
			entries[i].~TakeEntry();
		}
		memory::dealloc(memory);
	}

	/// @return The open entry, or nullptr.
	[[nodiscard]] TakeEntry* open_entry() noexcept {
		for (uint8_t i = count; i > 0; i--) {
			if (entries[i - 1].open) {
				return &entries[i - 1];
			}
		}
		return nullptr;
	}
};

/// The outputs a take can record on at once that have a copy.
inline constexpr std::size_t kInstanceCopies = 128;
using Table = WorkingCopyTable<InstanceCopy, kInstanceCopies>;
Table g_table;

std::atomic<uint32_t> g_overflows{0};
#ifdef DELUGE_HOST
MadeClipCounts g_made_clip_counts;
#endif

/// [interaction] The ids each output's take added, committed so far.
struct Added {
	const Output* output = nullptr;
	project::model_vector<project::InstanceId> ids;
};
std::vector<Added> g_added;

/// A clip made with its own recipe, until a commit hands it to the model.
struct MadeClip {
	Clip* clip = nullptr;
	model::ClipList list = model::ClipList::ArrangementOnly;
	int32_t index = 0;
	MadeKind kind = MadeKind::TAKE;
	bool by_render = false;
};
/// The pending made clips: written by the render, read and emptied by the interaction tier with the render held off.
std::array<MadeClip, kPendingMadeClips> g_made{};
std::atomic<uint8_t> g_made_count{0};
/// The clips noted for removal at the next commit: written by the render or the interaction tier, emptied by the
/// commit, with the render held off.
std::array<Clip*, kPendingMadeClips> g_dropped{};
std::atomic<uint8_t> g_dropped_count{0};

/// A recording's start, noted until the commit records its undo.
struct StartNote {
	project::ClipId clip{0};
	RecordingStart kind = RecordingStart::CLIP;
	playback::RecordingPass pass{}; ///< The pass it began in: its undo goes in that pass's step.
};
/// The noted starts: written by the render or the interaction tier, emptied by the commit, with the render held off.
std::array<StartNote, kPendingMadeClips> g_starts{};
std::atomic<uint8_t> g_starts_count{0};
/// More starts were noted than there was room for: their undo cannot be recorded.
std::atomic<bool> g_starts_overflowed{false};

void count_overflow() noexcept {
	g_overflows.fetch_add(1, std::memory_order_relaxed);
}

/// @return The slot holding @p output's copy (live, or ended and not yet released), or nullptr.
[[nodiscard]] Table::Slot* slot_of(const Output& output, bool live_only) noexcept {
	for (Table::Slot& slot : g_table.slots()) {
		if (slot.payload.output == &output && slot.payload.holds_copy() && (!live_only || Table::live(slot))) {
			return &slot;
		}
	}
	return nullptr;
}

/// Holds the render off while the interaction tier writes a copy the render owns.
class CopyWrite {
public:
	CopyWrite() {
		if (!memory::onRenderTier()) {
			section_.emplace();
		}
	}

private:
	std::optional<AudioExcludedSection> section_;
};

/// Whether @p clip plays on one of @p song's outputs. Compares pointers only.
[[nodiscard]] bool plays_in(const ::Song& song, const Clip& clip) {
	for (const Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (clip.output == output) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] std::optional<project::ClipId> clip_id(const Clip* clip) {
	return clip != nullptr ? std::optional{project::ClipId{clip->id()}} : std::nullopt;
}

/// Ends @p slot's copy unless its output's linear take is still recording into it.
/// @return Whether the slot holds a copy now ended.
bool end_copy(Table::Slot& slot) noexcept {
	if (!slot.payload.holds_copy() || slot.payload.output->recordingInArrangement) {
		return false;
	}
	slot.ended.store(true, std::memory_order_relaxed);
	return true;
}

/// Ends every copy whose take is over.
/// @return Whether any copy is ended.
bool end_copies() noexcept {
	bool ended = false;
	for (Table::Slot& slot : g_table.slots()) {
		ended = end_copy(slot) || ended;
	}
	return ended;
}

/// [interaction] The commit's snapshot of one copy's entries (the interaction tier's only, so one serves every copy).
std::array<TakeEntry, kTakeEntries> g_seen;

[[nodiscard]] Added& added_of(const Output& output) {
	for (Added& added : g_added) {
		if (added.output == &output) {
			return added;
		}
	}
	return g_added.emplace_back(Added{.output = &output});
}

} // namespace

bool arm_instance_copy(Output& output) {
	if (slot_of(output, true) != nullptr) {
		return true;
	}
	Table::Slot* slot = g_table.free_slot();
	void* memory = slot != nullptr ? memory::alloc_sdram(sizeof(TakeEntry) * kTakeEntries) : nullptr;
	if (memory == nullptr) {
		return false; // counted where a take then finds no copy
	}
	auto* entries = static_cast<TakeEntry*>(memory);
	for (std::size_t i = 0; i < kTakeEntries; i++) {
		new (&entries[i]) TakeEntry{};
	}
	AudioExcludedSection section; // the render finds the copy from here on
	(void)g_table.install(*slot, InstanceCopy{.output = &output, .entries = entries}, Hold::TAKE);
	return true;
}

bool begin_take_instance(Output& output, Clip& clip, int32_t pos, int32_t length, bool undoable) {
	if (!memory::onRenderTier()) {
		(void)arm_instance_copy(output); // the render finds one armed before every job while recording
	}
	CopyWrite write;
	Table::Slot* slot = slot_of(output, true);
	if (slot == nullptr) {
		count_overflow();
		return false;
	}
	InstanceCopy& copy = slot->payload;
	if (TakeEntry* open = copy.open_entry()) {
		// The open one ends where this begins (only a late start can make it reach further)
		open->length = std::min(open->length, pos - open->pos);
		open->open = false;
		open->removed = open->length <= 0;
	}
	if (copy.count == kTakeEntries) {
		count_overflow();
		slot->written = true;
		return false;
	}
	copy.entries[copy.count++] =
	    TakeEntry{.clip = &clip, .pos = pos, .length = length, .open = true, .undoable = undoable};
	slot->written = true;
	return true;
}

void end_take_instance(Output& output, const Clip& clip, int32_t pos, bool even_if_other) {
	CopyWrite write;
	Table::Slot* slot = slot_of(output, true);
	TakeEntry* open = slot != nullptr ? slot->payload.open_entry() : nullptr;
	if (open == nullptr || open->pos > pos || (open->clip != &clip && !even_if_other)) {
		return;
	}
	open->length = pos - open->pos;
	open->open = false;
	open->removed = open->length <= 0;
	slot->written = true;
}

void set_open_take_instance(Output& output, Clip& clip, int32_t length, bool close) {
	CopyWrite write;
	Table::Slot* slot = slot_of(output, true);
	TakeEntry* open = slot != nullptr ? slot->payload.open_entry() : nullptr;
	if (open == nullptr) {
		return;
	}
	open->clip = &clip;
	open->length = length;
	open->open = !close;
	slot->written = true;
}

std::optional<OpenTakeInstance> open_take_instance(const Output& output) {
	CopyWrite write;
	Table::Slot* slot = slot_of(output, true);
	const TakeEntry* open = slot != nullptr ? slot->payload.open_entry() : nullptr;
	if (open == nullptr) {
		return std::nullopt;
	}
	return OpenTakeInstance{.clip = open->clip, .pos = open->pos, .length = open->length};
}

void end_take_instances(Output& output) {
	if (Table::Slot* slot = slot_of(output, true)) {
		(void)end_copy(*slot);
	}
}

bool has_take_room(const Output& output) {
	CopyWrite write;
	const Table::Slot* slot = slot_of(output, true);
	return slot != nullptr && slot->payload.count < kTakeEntries;
}

void arm_or_end_instance_copies(::Song& song) {
	if (playbackHandler.recording != RecordingMode::OFF) {
		// Each output a take may record on has its copy before the render needs it: one armed for linear recording, and
		// while the session records into the arrangement, each with a session clip a launch or a clone can place
		for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
			if (output->wantsToBeginArrangementRecording()) {
				(void)arm_instance_copy(*output);
			}
		}
		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			for (Clip* clip : song.live.clips.session_clips) {
				(void)arm_instance_copy(*clip->output);
			}
		}
		return;
	}
	// A linear take still recording keeps its copy until its end is written (endAnyArrangementRecording)
	if (end_copies() || !g_added.empty()) {
		finish_take(song); // recording is off: whatever ended the take, its undo is recorded now
	}
}

void commit_instance_copies(::Song& song) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::RecordingCommit}; // a take's instances landing in the records
	// The clips made come into the model before the instances that play them
	hand_in_made_clips(song);
	if (g_table.held() == 0) {
		return;
	}
	edits::Context ctx{song, song.project};
	const auto handed_in = [&](const Clip* clip) {
		return clip == nullptr || song.project.clip_places.holds(project::ClipId{clip->id()});
	};
	for (Table::Slot& slot : g_table.slots()) {
		if (!slot.payload.holds_copy()) {
			continue;
		}
		// What the render wrote, read with it held off; the Edits then run with it free
		std::array<TakeEntry, kTakeEntries>& seen = g_seen;
		uint8_t count = 0;
		bool ended = false;
		{
			AudioExcludedSection section;
			if (!slot.written && !slot.ended.load(std::memory_order_relaxed)) {
				continue;
			}
			count = slot.payload.count;
			std::copy_n(slot.payload.entries, count, seen.begin());
			slot.written = false;
			ended = slot.ended.load(std::memory_order_relaxed);
		}
		Output& output = *slot.payload.output;
		const project::TrackId track{output.id().value_or(0)};
		Action* record_step = nullptr;
		// Applies @p edit; an undoable one's track versions either side go to the pass's step
		const auto apply_noted = [&](edits::ReversibleEdit& edit, bool undoable) {
			project::Transaction transaction{song.project};
			const bool applied = [&] {
				if (!undoable) {
					const edits::RecordNothing recording{song.project};
					const edits::InTransaction in{ctx, nullptr};
					return edit.apply(ctx).has_value();
				}
				const edits::RecordInto recording = edits::RecordInto::nested(transaction);
				const edits::InTransaction in{ctx, &transaction};
				return edit.apply(ctx).has_value();
			}();
			project::CapturedVersions taken = transaction.take();
			if (!applied || taken.empty()) {
				return applied;
			}
			if (record_step == nullptr) {
				record_step = actionLogger.step_for(ActionType::RECORD, playback::current_pass());
			}
			if (record_step != nullptr) {
				edits::record_pairs(*record_step, song, std::move(taken));
			}
			return applied;
		};
		std::array<std::optional<project::InstanceId>, kTakeEntries> applied{};
		for (uint8_t i = 0; i < count; i++) {
			TakeEntry& entry = seen[i];
			applied[i] = entry.applied;
			if (entry.removed) {
				if (entry.applied) {
					edits::RemoveInstance remove{track, *entry.applied};
					(void)apply_noted(remove, entry.undoable);
				}
				continue;
			}
			if (!handed_in(entry.clip)) {
				continue; // made after the hand-in above: applied at the next commit, once the model holds its clip
			}
			if (!entry.applied) {
				edits::AddInstance add{track, {.clip = clip_id(entry.clip), .pos = entry.pos, .length = entry.length}};
				// after its clip's addition, in the same step: undo takes the instance out first
				if (apply_noted(add, entry.undoable)) {
					applied[i] = add.added();
				}
				continue;
			}
			if (entry.length != entry.applied_length || entry.clip != entry.applied_clip) {
				edits::SetInstanceClip set{track, *entry.applied, clip_id(entry.clip), entry.length};
				(void)apply_noted(set, entry.undoable);
			}
		}
		// What the store now holds, and the entries it holds whole leave the copy (their ids kept for the take's undo)
		Added& added = added_of(output);
		{
			AudioExcludedSection section;
			InstanceCopy& copy = slot.payload;
			for (uint8_t i = 0; i < count; i++) {
				copy.entries[i].applied = applied[i];
				copy.entries[i].applied_length = seen[i].length;
				copy.entries[i].applied_clip = seen[i].clip;
			}
			uint8_t kept = 0;
			for (uint8_t i = 0; i < copy.count; i++) {
				TakeEntry& entry = copy.entries[i];
				// A take that ended keeps nothing open: what the store holds of it is the take's
				const bool whole =
				    entry.applied && !entry.removed
				    && (ended
				        || (!entry.open && entry.length == entry.applied_length && entry.clip == entry.applied_clip));
				// Removed as the snapshot saw it: one the render removed since is taken out at the next commit
				const bool gone = i < count && seen[i].removed;
				if (whole && !entry.undoable) {
					added.ids.push_back(*entry.applied); // a linear take's own undo is in its RECORD step already
				}
				if (whole || gone) {
					continue;
				}
				copy.entries[kept++] = entry;
			}
			copy.count = kept;
		}
		// An entry still waiting for its clip keeps the copy until a commit can apply it
		const bool waiting =
		    std::ranges::any_of(std::span{slot.payload.entries, slot.payload.count},
			                    [](const TakeEntry& entry) { return !entry.applied && !entry.removed; });
		if (ended && !waiting) {
			(void)g_table.release([&](const Table::Slot& candidate) { return &candidate == &slot; },
			                      [](InstanceCopy&, bool) {});
		}
	}
}

void finish_take(::Song& song) {
	// The take's open instances end where they stand, so the commit hands each one's id to the take's undo
	(void)end_copies();
	commit_instance_copies(song);
	if (g_added.empty()) {
		return;
	}
	// The take's own step: nothing else opens one while the session records into the arrangement
	Action* step = actionLogger.firstAction[BEFORE];
	if (step != nullptr && step->type != ActionType::ARRANGEMENT_RECORD) {
		step = nullptr;
	}
	if (step != nullptr) {
		// Each arrangement-only clip the take made: its hand-in listed it unrecorded, as no step opens while the
		// arrangement records, so the take's step claims each listing with the instances' pairs, which undo takes out
		// no later than their clips and redo adds no sooner
		std::vector<Clip*> recorded;
		for (const Added& added : g_added) {
			for (const project::InstanceId id : added.ids) {
				const model::InstanceList instances = model::instances_of(song, *added.output);
				const std::optional<int32_t> at = instances.index_of(id);
				Clip* clip = at ? instances[*at].clip : nullptr;
				if (clip != nullptr && clip->isArrangementOnlyClip()
				    && std::ranges::find(recorded, clip) == recorded.end()) {
					recorded.push_back(clip);
				}
			}
		}
		// A clip the take made goes on undo with its rows and fields: a pair the take's frame noted of one (a repeat
		// written as the clip was cloned) is past by the render's writes since, and would refuse the whole step
		std::vector<project::ClipId> made;
		made.reserve(recorded.size());
		for (const Clip* clip : recorded) {
			made.push_back(project::ClipId{clip->id()});
		}
		edits::drop_pairs_of_clips(*step, made);
		// Each clip's listing, with no place before, and each track the take added to, as its versions: before, the
		// track without the take's instances
		project::CapturedVersions taken;
		try {
			for (const Clip* clip : recorded) {
				const project::ClipId id{clip->id()};
				if (project::Shared<project::ClipPlace> place = song.project.clip_places.version(id)) {
					taken.of<project::ClipPlaceRecords>().push_back(
					    {.key = id, .before = {}, .after = std::move(place)});
				}
				else {
					actionLogger.note_record_failed(); // listed with no place: nothing for undo to take out
				}
			}
			for (const Added& added : g_added) {
				const project::TrackId track{added.output->id().value_or(0)};
				project::Shared<project::Track> now = song.project.topology.track_version(track);
				if (!now || added.ids.empty()) {
					continue;
				}
				taken.of<project::TrackRecords>().push_back(
				    {.key = track, .before = edits::without_instances(*now, added.ids), .after = std::move(now)});
			}
		} catch (deluge::exception&) {
			actionLogger.note_record_failed();
			taken = {};
		}
		if (!taken.empty()) {
			edits::record_pairs(*step, song, std::move(taken));
		}
	}
	g_added.clear();
}

void note_recording_start(const Clip& clip, RecordingStart kind) {
	CopyWrite write;
	const uint8_t count = g_starts_count.load(std::memory_order_relaxed);
	if (count == kPendingMadeClips) {
		g_starts_overflowed.store(true, std::memory_order_relaxed);
		return;
	}
	g_starts[count] = StartNote{.clip = project::ClipId{clip.id()}, .kind = kind, .pass = playback::current_pass()};
	g_starts_count.store(count + 1, std::memory_order_release);
}

void forget_recording_start(const Clip& clip) {
	if (g_starts_count.load(std::memory_order_acquire) == 0) {
		return;
	}
	AudioExcludedSection section;
	const uint8_t now = g_starts_count.load(std::memory_order_relaxed);
	uint8_t kept = 0;
	for (uint8_t i = 0; i < now; i++) {
		if (g_starts[i].clip != project::ClipId{clip.id()}) {
			g_starts[kept++] = g_starts[i];
		}
	}
	g_starts_count.store(kept, std::memory_order_release);
}

void forget_recording_starts() {
	AudioExcludedSection section;
	g_starts_count.store(0, std::memory_order_release);
	g_starts_overflowed.store(false, std::memory_order_relaxed);
}

namespace {
/// The starts taken off the channel for recording: interaction tier only, and filled and read in one drain.
std::array<StartNote, kPendingMadeClips> g_taken_starts{};
uint8_t g_taken_starts_count = 0;
bool g_taken_starts_overflowed = false;
} // namespace

void take_recording_starts() {
	g_taken_starts_count = g_starts_count.load(std::memory_order_relaxed);
	std::copy_n(g_starts.begin(), g_taken_starts_count, g_taken_starts.begin());
	g_starts_count.store(0, std::memory_order_release);
	g_taken_starts_overflowed = g_starts_overflowed.exchange(false, std::memory_order_relaxed);
}

void record_recording_starts(::Song& song) {
	if (g_starts_count.load(std::memory_order_acquire) == 0 && !g_starts_overflowed.load(std::memory_order_relaxed)) {
		return;
	}
	{
		AudioExcludedSection section;
		take_recording_starts();
	}
	record_taken_recording_starts(song);
}

namespace {
/// @return Whether @p pass comes after @p after (any pass does, after none).
bool after_pass(playback::RecordingPass pass, std::optional<playback::RecordingPass> after) {
	return !after || std::to_underlying(pass) > std::to_underlying(*after);
}
} // namespace

std::optional<playback::RecordingPass> taken_start_pass_after(std::optional<playback::RecordingPass> after) {
	std::optional<playback::RecordingPass> next;
	for (const StartNote& start : std::span{g_taken_starts.data(), g_taken_starts_count}) {
		if (after_pass(start.pass, after) && (!next || std::to_underlying(start.pass) < std::to_underlying(*next))) {
			next = start.pass;
		}
	}
	return next;
}

void record_taken_recording_starts_of(::Song& song, playback::RecordingPass pass) {
	const std::span<const StartNote> starts{g_taken_starts.data(), g_taken_starts_count};
	if (std::ranges::none_of(starts, [&](const StartNote& start) { return start.pass == pass; })) {
		return;
	}
	if (!actionLogger.may_open_step(ActionType::RECORD)) {
		actionLogger.note_record_failed(); // no step to undo them
		return;
	}
	edits::Context ctx{song, song.project};
	const project::TakeMark mark{.serial = std::to_underlying(pass)};
	bool listed = false;
	// Each the pass's take record, into its step: undone, the take follower stops each overdub once the step's
	// records have taken it out, then aborts each take; redone, it turns each take on, then each overdub, once they
	// are back
	for (const StartNote& start : starts) {
		if (start.pass != pass) {
			continue;
		}
		if (start.kind == RecordingStart::OVERDUB_NEW_OUTPUT || !song.project.clip_places.holds(start.clip)) {
			actionLogger.note_record_failed();
			continue;
		}
		const bool overdub = start.kind != RecordingStart::CLIP;
		edits::MarkTake began{
		    {.kind = overdub ? project::TakeKind::Overdub : project::TakeKind::Take, .clip = start.clip}, mark};
		if (edits::apply_in_pass(ctx, began, pass) != Error::NONE) {
			actionLogger.note_record_failed();
			continue;
		}
		if (overdub) {
			// Its hand-in listed it unrecorded: its pass's step claims the listing, so undo takes it out
			edits::ClaimListing listing{start.clip};
			if (edits::apply_in_pass(ctx, listing, pass) != Error::NONE) {
				actionLogger.note_record_failed();
				continue;
			}
			listed = true;
		}
	}
	Action* const step = actionLogger.open_step_of(StepOwner{pass});
	if (step == nullptr) {
		return;
	}
	if (listed) {
		actionLogger.note_clip_scroll_home(*step); // for undoing looping, as a clip's existence was recorded
	}
	if (step == actionLogger.firstAction[BEFORE]) {
		actionLogger.updateAction(step); // its view's scroll, now the recording is in it
	}
}

void end_taken_recording_starts() {
	g_taken_starts_count = 0;
	if (std::exchange(g_taken_starts_overflowed, false)) {
		actionLogger.note_record_failed();
	}
}

void record_taken_recording_starts(::Song& song) {
	for (std::optional<playback::RecordingPass> pass = taken_start_pass_after(std::nullopt); pass;
	     pass = taken_start_pass_after(pass)) {
		record_taken_recording_starts_of(song, *pass);
	}
	end_taken_recording_starts();
}

bool note_dropped_clip(Clip& clip) {
	CopyWrite write;
	const uint8_t count = g_dropped_count.load(std::memory_order_relaxed);
	if (std::ranges::contains(std::span{g_dropped.data(), count}, &clip)) {
		return true;
	}
	if (count == kPendingMadeClips) {
		count_overflow();
		return false;
	}
	g_dropped[count] = &clip;
	g_dropped_count.store(count + 1, std::memory_order_release);
	return true;
}

bool dropped(const Clip& clip) {
	if (g_dropped_count.load(std::memory_order_acquire) == 0) {
		return false;
	}
	CopyWrite write;
	return std::ranges::contains(std::span{g_dropped.data(), g_dropped_count.load(std::memory_order_relaxed)}, &clip);
}

bool drop_made_clip(Clip& clip) {
	if (g_made_count.load(std::memory_order_acquire) == 0) {
		return false;
	}
	AudioExcludedSection section;
	const uint8_t now = g_made_count.load(std::memory_order_relaxed);
	const auto at =
	    std::find_if(g_made.begin(), g_made.begin() + now, [&](const MadeClip& entry) { return entry.clip == &clip; });
	if (at == g_made.begin() + now) {
		return false;
	}
	std::copy(at + 1, g_made.begin() + now, at);
	g_made_count.store(now - 1, std::memory_order_release);
	return true;
}

void remove_dropped_clips(::Song& song) {
	if (g_dropped_count.load(std::memory_order_acquire) == 0) {
		return;
	}
	std::array<Clip*, kPendingMadeClips> going{};
	uint8_t count = 0;
	{
		AudioExcludedSection section;
		count = g_dropped_count.load(std::memory_order_relaxed);
		std::copy_n(g_dropped.begin(), count, going.begin());
		g_dropped_count.store(0, std::memory_order_release);
	}
	// A dropped clip leaves with no undo, the history kept, where no scope says otherwise
	const project::DefaultWriteScope record_scope{project::LaneWrite::Runtime};
	for (uint8_t i = 0; i < count; i++) {
		Clip& clip = *going[i];
		if (drop_made_clip(clip)) {
			song.persistentView.songViewYScroll--; // the step its making took, as a listed one's removal takes it back
			song.deleteClipObject(&clip, false, InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED);
		}
		else if (const int32_t at = song.live.clips.session_clips.getIndexForClip(&clip); at >= 0) {
			song.removeSessionClip(&clip, at, true); // as deletePendingOverdubs removes one: no undo, the history kept
		}
	}
}

void forget_dropped_clips() {
	AudioExcludedSection section;
	g_dropped_count.store(0, std::memory_order_release);
}

bool note_made_clip(Clip& clip, model::ClipList list, int32_t index, MadeKind kind) {
	CopyWrite write;
	const uint8_t count = g_made_count.load(std::memory_order_relaxed);
	if (count == kPendingMadeClips) {
		count_overflow();
		return false;
	}
	// The render may reach it from here on, before the commit lists it: it reads it as its records stand
	model::give_view(clip);
	g_made[count] =
	    MadeClip{.clip = &clip, .list = list, .index = index, .kind = kind, .by_render = memory::onRenderTier()};
	g_made_count.store(count + 1, std::memory_order_release);
	return true;
}

bool has_made_clip_room() {
	return g_made_count.load(std::memory_order_acquire) < kPendingMadeClips;
}

PendingMadeClips pending_made_clips(const ::Song& song) {
	PendingMadeClips pending;
	if (g_made_count.load(std::memory_order_acquire) == 0) {
		return pending;
	}
	CopyWrite write;
	const uint8_t count = g_made_count.load(std::memory_order_relaxed);
	for (uint8_t i = 0; i < count; i++) {
		// One the commit has listed and not yet forgotten here is the lists' to visit
		const MadeClip& made = g_made[i];
		const ClipArray& list = made.list == model::ClipList::Session ? song.live.clips.session_clips
		                                                              : song.live.clips.arrangement_only_clips;
		if (!std::ranges::contains(list, made.clip)) {
			pending.clips[pending.count] = made.clip;
			pending.lists[pending.count] = made.list;
			pending.indexes[pending.count] = made.index;
			pending.count++;
		}
	}
	return pending;
}

void hand_in_made_clips(::Song& song, const Clip* only) {
	if (g_made_count.load(std::memory_order_acquire) == 0) {
		return;
	}
	std::array<MadeClip, kPendingMadeClips> made{};
	uint8_t count = 0;
	{
		AudioExcludedSection section;
		count = g_made_count.load(std::memory_order_relaxed);
		std::copy_n(g_made.begin(), count, made.begin());
	}
	// A made clip is handed in behind the runtime, unrecorded, where no scope says otherwise: the take that made it
	// claims its listing (edits::ClaimListing)
	const project::DefaultWriteScope record_scope{project::LaneWrite::Runtime};
	edits::Context ctx{song, song.project};
	for (uint8_t i = 0; i < count; i++) {
		Clip& clip = *made[i].clip;
		const project::ClipId id{clip.id()};
		if ((only != nullptr && &clip != only) || !plays_in(song, clip)) {
			continue; // a gesture's hand-in takes its own clip only; another song's: its own teardown frees it
		}
#ifdef DELUGE_HOST
		if (std::ranges::contains(song.live.clips.session_clips, &clip)
		    || std::ranges::contains(song.live.clips.arrangement_only_clips, &clip)) {
			g_made_clip_counts.listed_early++;
		}
#endif
		song.live.unlisted_clips.keep_made(id, &clip);
		song.live.rows.mark(id, std::nullopt); // its rows, made where the song was not told of them
		edits::AddClip add{project::TrackId{clip.output != nullptr ? clip.output->id().value_or(0) : 0}, made[i].list,
		                   made[i].index, std::nullopt, id};
		const std::expected<edits::Inverse, Error> added = [&] {
			// No step holds the place it writes: its take's step claims the listing, a linear take's below
			const edits::RecordNothing recording{song.project};
			return add.apply(ctx);
		}();
		if (!added) {
			(void)song.live.unlisted_clips.take(id); // still the render's: the next commit tries again
			continue;
		}
#ifdef DELUGE_HOST
		g_made_clip_counts.handed_in++;
		if (made[i].kind == MadeKind::OVERDUB && made[i].by_render) {
			g_made_clip_counts.render_overdubs++;
		}
#endif
		if (made[i].kind == MadeKind::LINEAR_TAKE) {
			// Its take's step: the instance's pairs join this listing, so undo takes it out with the clip, and redo
			// lists the clip with it
			edits::ClaimListing listing{id};
			if (edits::apply_in_pass(ctx, listing, playback::current_pass()) != Error::NONE) {
				actionLogger.note_record_failed();
			}
		}
		// Listed now: the render reaches it through the lists from here on
		AudioExcludedSection section;
		const uint8_t now = g_made_count.load(std::memory_order_relaxed);
		const auto at = std::find_if(g_made.begin(), g_made.begin() + now,
		                             [&](const MadeClip& entry) { return entry.clip == &clip; });
		if (at != g_made.begin() + now) {
			std::copy(at + 1, g_made.begin() + now, at);
			g_made_count.store(now - 1, std::memory_order_release);
		}
	}
}

void free_pending_made_clips(::Song& song) {
	if (g_made_count.load(std::memory_order_acquire) == 0) {
		return;
	}
	std::array<Clip*, kPendingMadeClips> going{};
	uint8_t count = 0;
	{
		AudioExcludedSection section;
		uint8_t kept = 0;
		const uint8_t now = g_made_count.load(std::memory_order_relaxed);
		for (uint8_t i = 0; i < now; i++) {
			if (plays_in(song, *g_made[i].clip)) {
				going[count++] = g_made[i].clip;
			}
			else {
				g_made[kept++] = g_made[i];
			}
		}
		g_made_count.store(kept, std::memory_order_release);
	}
	for (uint8_t i = 0; i < count; i++) {
		song.deleteClipObject(going[i], true, InstrumentRemoval::NONE);
	}
}

void forget_take_added(const Output& output) {
	std::erase_if(g_added, [&](const Added& added) { return added.output == &output; });
}

#ifdef DELUGE_HOST
MadeClipCounts made_clip_counts() noexcept {
	return g_made_clip_counts;
}
#endif

uint32_t take_instance_overflows() noexcept {
	return g_overflows.load(std::memory_order_relaxed);
}

} // namespace deluge::channel
