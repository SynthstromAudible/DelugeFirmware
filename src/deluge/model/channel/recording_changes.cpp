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
#include "model/channel/recording_changes.h"

#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/edits/clip_length.h"
#include "model/edits/record_note.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/sample_writes.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "playback/recording_pass.h"
#include "project/lane_write_scope.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "util/exceptions.h"

import std.compat;

namespace deluge::channel {
namespace {

/// The noted changes: written by the render or the interaction tier, emptied by the drain, with the render held off.
std::array<RecordingChange, kRecordingChanges> g_changes{};
std::atomic<uint8_t> g_changes_count{0};
/// The audio takes' records before, which AUDIO_TAKE_FINISHED changes name by entry.
std::array<AudioTakeFinish, kAudioTakes> g_audio_takes{};
std::atomic<uint8_t> g_audio_takes_count{0};
/// A change was lost to a full table (or an audio take's state did not fit): the history breaks at the drain.
std::atomic<bool> g_changes_overflowed{false};

/// The changes taken off the table for recording: interaction tier only, filled and read in one drain.
std::array<RecordingChange, kRecordingChanges> g_taken_changes{};
std::array<AudioTakeFinish, kAudioTakes> g_taken_audio_takes{};
uint8_t g_taken_count = 0;
bool g_taken_overflowed = false;
/// A drain is recording: one inside it (nothing under it commits, but a row made may) leaves what is noted waiting.
bool g_recording_take = false;

/// Holds the render off while the interaction tier writes the table the render also writes.
class TableWrite {
public:
	TableWrite() {
		if (!memory::onRenderTier()) {
			section_.emplace();
		}
	}

private:
	std::optional<AudioExcludedSection> section_;
};

/// @return Whether @p text fits @p buffer with its terminator, copied there if so.
bool copy_bounded(std::array<char, kFilenameBufferSize>& buffer, std::string_view text) {
	if (text.size() >= buffer.size()) {
		return false;
	}
	std::ranges::copy(text, buffer.begin());
	buffer[text.size()] = '\0';
	return true;
}

/// @return The room for @p kind: a note waiting for its row may use the room kept for it.
std::size_t room_for(RecordingChange::Kind kind) {
	return kind == RecordingChange::Kind::NOTE_DEFERRED ? kRecordingChanges : kRecordingChanges - kDeferredNoteRoom;
}

/// The undo step the drain records into: its pass's, asked for once per run of one pass's changes.
class DrainStep {
public:
	/// @return The RECORD step of @p pass, or null: none opened (a menu up) breaks the history once per run.
	Action* get(playback::RecordingPass pass) {
		if (!asked_ || pass_ != pass) {
			asked_ = true;
			pass_ = pass;
			step_ = actionLogger.step_for(ActionType::RECORD, pass);
			if (step_ == nullptr) {
				actionLogger.note_record_failed();
			}
		}
		return step_;
	}
	/// @brief Forgets the step asked for: it may be gone. The next change asks again.
	void forget() {
		asked_ = false;
		step_ = nullptr;
	}

private:
	bool asked_ = false;
	playback::RecordingPass pass_{};
	Action* step_ = nullptr;
};

/// Records one entry of a take's notes on @p row into @p step.
void record_entry(Action& step, project::NoteRowAddress row, edits::RecordedNotes::Entry entry) {
	try {
		std::vector<edits::RecordedNotes::Entry> entries{entry};
		edits::record_inverse(step, edits::make_inverse<edits::RecordedNotes>(row, std::move(entries)));
	} catch (const deluge::exception&) {
		actionLogger.note_record_failed(); // no room for the entry
	}
}

/// Makes @p change's row in its clip and adds its note there; records the add into @p steps when it is undone with
/// the take.
void make_deferred_note(::Song& song, ::Clip& clip, const RecordingChange& change, DrainStep& steps) {
	if (clip.type != ClipType::INSTRUMENT) {
		return;
	}
	auto& instrument_clip = static_cast<::InstrumentClip&>(clip);
	NoteRow* row = instrument_clip.getNoteRowForYNote(change.y);
	if (row == nullptr) {
		row = instrument_clip.create_note_row_for_pitch(change.y); // unrecorded: undo keeps a row a note made
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* with_row =
	    row != nullptr ? bridge::row_stack_of(memory, song, instrument_clip, *row) : nullptr;
	if (with_row == nullptr) {
		actionLogger.note_record_failed(); // no room for the row: the note is lost
		return;
	}
	Note note = change.after;
	if (change.row_defaults) {
		note.probability = row->getDefaultProbability();
		note.iterance = row->getDefaultIterance();
		note.fill = row->getDefaultFill(with_row);
	}
	if (row->attemptNoteAdd(note.pos, note.length, note.velocity, note.probability, note.iterance, note.fill, with_row)
	    == 0) {
		return; // a note is there already
	}
	if (!change.still_active) {
		row->ignoreNoteOnsBefore_ = 1; // it sounded when struck: the row's first pass does not play it again
	}
	const std::optional<project::NoteRowId> row_id = row->row_id();
	if (!change.record || change.arrangement || !row_id) {
		return;
	}
	Action* step = steps.get(change.pass);
	const int32_t index = row->notes.firstAtOrAfter(note.pos);
	if (step != nullptr && index < std::ssize(row->notes)) {
		record_entry(*step, project::NoteRowAddress{.clip = change.clip, .row = *row_id},
		             {.kind = edits::RecordedNotes::Entry::Kind::ADDED, .after = row->notes[index]});
	}
}

/// Records @p change's inverse into @p steps, or makes what it waited for.
void record_change(::Song& song, const RecordingChange& change, DrainStep& steps,
                   const std::array<AudioTakeFinish, kAudioTakes>& audio_takes) {
	using Kind = RecordingChange::Kind;
	if (change.kind == Kind::NONE) {
		return;
	}
	::Clip* clip = song.clipForId(std::to_underlying(change.clip));
	if (clip == nullptr) {
		return; // its take went, and its undo with it
	}
	if (change.kind == Kind::NOTE_DEFERRED) {
		make_deferred_note(song, *clip, change, steps);
		return;
	}
	if (change.kind == Kind::TAKE_ABORTED) {
		actionLogger.drop_step_of_start_only(change.clip);
		steps.forget(); // the step it held may be the one dropped
		return;
	}
	if (change.kind == Kind::AUDIO_TAKE_FINISHED) {
		if (clip->type == ClipType::AUDIO) {
			Action* const step = change.record && !change.arrangement ? steps.get(change.pass) : nullptr;
			land_audio_take(song, *static_cast<AudioClip*>(clip), audio_takes[change.audio_take], step);
		}
		return;
	}
	if (change.arrangement) {
		return; // the arrangement's takes record no undo
	}
	Action* step = steps.get(change.pass);
	if (step == nullptr) {
		return;
	}
	const project::NoteRowAddress row{.clip = change.clip, .row = change.row};
	using Entry = edits::RecordedNotes::Entry;
	switch (change.kind) {
	case Kind::CLIP_EXTENDED:
		// It does not merge: a stop after it in the step restores its rows after the newer notes are undone
		edits::record_inverse(*step, edits::make_inverse<edits::ClipLengthState>(
		                                 change.clip, change.old_length, std::nullopt,
		                                 std::vector<edits::ClipLengthState::Row>{}, /*merges=*/false));
		break;
	case Kind::NOTE_LENGTHENED:
		record_entry(*step, row, {.kind = Entry::Kind::CHANGED, .before = change.before, .after = change.after});
		break;
	case Kind::NOTE_MOVED_OUT:
		record_entry(*step, row, {.kind = Entry::Kind::REMOVED, .before = change.before});
		break;
	case Kind::NOTE_ADDED:
		record_entry(*step, row, {.kind = Entry::Kind::ADDED, .after = change.after});
		break;
	case Kind::AUDIO_TAKE_FINISHED:
		break; // landed above
	default:
		break;
	}
}

} // namespace

std::optional<AudioTakeFinish> AudioTakeFinish::of(std::string_view path, uint64_t start_pos, uint64_t end_pos,
                                                   bool pre_margin) {
	AudioTakeFinish finish{.start_pos = start_pos, .end_pos = end_pos, .pre_margin = pre_margin};
	if (!copy_bounded(finish.path, path)) {
		return std::nullopt;
	}
	return finish;
}

void land_audio_take(::Song& song, AudioClip& clip, const AudioTakeFinish& finish, Action* step) {
	const std::string_view path{finish.path.data()};
	const auto write = [&] {
		clip.setSampleFilePath(finish.path.data());
		clip.setSampleStartPos(finish.start_pos);
		clip.setSampleEndPos(finish.end_pos);
		if (finish.pre_margin) {
			clip.setAttack(kAudioClipDefaultAttackIfPreMargin);
		}
	};
	if (step == nullptr) {
		const project::LaneWriteScope scope{project::LaneWrite::Runtime}; // no step holds an unfinished overdub's
		write();
		clip.setName(path);
		return;
	}
	edits::record_sample_writes(*step, song, clip, path, write);
}
void note_recording_change(RecordingChange change) {
	change.song = currentSong;
	change.arrangement = playbackHandler.recording == RecordingMode::ARRANGEMENT;
	change.pass = playback::current_pass();
	TableWrite write;
	const uint8_t count = g_changes_count.load(std::memory_order_relaxed);
	if (count >= room_for(change.kind)) {
		g_changes_overflowed.store(true, std::memory_order_relaxed);
		return;
	}
	g_changes[count] = change;
	g_changes_count.store(count + 1, std::memory_order_release);
}

void note_audio_take_finished(const AudioClip& clip, const AudioTakeFinish& finish, bool record) {
	uint8_t entry = 0;
	{
		TableWrite write;
		entry = g_audio_takes_count.load(std::memory_order_relaxed);
		if (entry == kAudioTakes) {
			g_changes_overflowed.store(true, std::memory_order_relaxed);
			return;
		}
		g_audio_takes[entry] = finish;
		g_audio_takes_count.store(entry + 1, std::memory_order_release);
	}
	note_recording_change({.kind = RecordingChange::Kind::AUDIO_TAKE_FINISHED,
	                       .clip = project::ClipId{clip.id()},
	                       .record = record,
	                       .audio_take = entry});
}
void take_recording_changes() {
	g_taken_count = g_changes_count.load(std::memory_order_relaxed);
	std::copy_n(g_changes.begin(), g_taken_count, g_taken_changes.begin());
	std::copy_n(g_audio_takes.begin(), g_audio_takes_count.load(std::memory_order_relaxed),
	            g_taken_audio_takes.begin());
	g_changes_count.store(0, std::memory_order_release);
	g_audio_takes_count.store(0, std::memory_order_release);
	g_taken_overflowed = g_changes_overflowed.exchange(false, std::memory_order_relaxed);
}

void record_taken_recording_changes(::Song& song) {
	const uint8_t count = std::exchange(g_taken_count, 0);
	if (std::exchange(g_taken_overflowed, false)) {
		actionLogger.note_record_failed();
	}
	DrainStep steps;
	for (const RecordingChange& change : std::span{g_taken_changes.data(), count}) {
		if (change.song == &song) { // another song's take went with that song
			record_change(song, change, steps, g_taken_audio_takes);
		}
	}
}

void record_recording_changes(::Song& song) {
	{
		AudioExcludedSection section;
		take_recording_changes();
	}
	record_taken_recording_changes(song);
}

void record_take(::Song& song) {
	if (g_recording_take) {
		return; // a drain inside a drain: what is noted waits for the next
	}
	g_recording_take = true;
	playback::RecordingPass taken_at{};
	{
		// In one moment: a take's changes, the starts noted with them, and the pass then, before which nothing is left
		// to note
		AudioExcludedSection section;
		take_recording_changes();
		take_recording_starts();
		taken_at = playback::current_pass();
	}
	const uint8_t count = std::exchange(g_taken_count, 0);
	if (std::exchange(g_taken_overflowed, false)) {
		actionLogger.note_record_failed();
	}
	const std::span<const RecordingChange> changes{g_taken_changes.data(), count};
	// The earliest pass after @p after among the changes and starts taken
	const auto pass_after = [&](std::optional<playback::RecordingPass> after) {
		std::optional<playback::RecordingPass> next = taken_start_pass_after(after);
		for (const RecordingChange& change : changes) {
			if ((!after || std::to_underlying(change.pass) > std::to_underlying(*after))
			    && (!next || std::to_underlying(change.pass) < std::to_underlying(*next))) {
				next = change.pass;
			}
		}
		return next;
	};
	// Pass by pass, earliest first, so an earlier pass's step is found or opened before a later one's: each pass's
	// changes, then its starts
	for (std::optional<playback::RecordingPass> pass = pass_after(std::nullopt); pass; pass = pass_after(pass)) {
		DrainStep steps;
		for (const RecordingChange& change : changes) {
			if (change.pass == *pass && change.song == &song) { // another song's take went with that song
				record_change(song, change, steps, g_taken_audio_takes);
			}
		}
		record_taken_recording_starts_of(song, *pass);
	}
	end_taken_recording_starts();
	actionLogger.close_passes_before(taken_at);
	g_recording_take = false;
}

void forget_recording_changes(project::ClipId clip) {
	TableWrite write;
	const uint8_t count = g_changes_count.load(std::memory_order_relaxed);
	const auto kept =
	    std::remove_if(g_changes.begin(), g_changes.begin() + count, [clip](const RecordingChange& change) {
		    return change.clip == clip && change.song == currentSong;
	    });
	g_changes_count.store(static_cast<uint8_t>(kept - g_changes.begin()), std::memory_order_release);
}

void forget_recording_changes_of(const ::Song& song) {
	TableWrite write;
	const uint8_t count = g_changes_count.load(std::memory_order_relaxed);
	const auto kept = std::remove_if(g_changes.begin(), g_changes.begin() + count,
	                                 [&song](const RecordingChange& change) { return change.song == &song; });
	g_changes_count.store(static_cast<uint8_t>(kept - g_changes.begin()), std::memory_order_release);
}

} // namespace deluge::channel
