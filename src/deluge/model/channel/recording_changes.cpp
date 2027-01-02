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
#include "model/action/history.h"
#include "model/channel/instance_copy.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/edits/record_note.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/sample_writes.h"
#include "model/edits/take_writes.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "playback/recording_pass.h"
#include "processing/players/clip_player.h"
#include "processing/players/row_player.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "util/exceptions.h"

import std.compat;

namespace deluge::channel {
namespace {

/// The noted changes: written by the render or the interaction tier, emptied by the drain, with the render held off.
std::array<RecordingChange, kRecordingChanges> g_changes{};
std::atomic<uint8_t> g_changes_count{0};
/// A change was lost to a full table: the history breaks at the drain.
std::atomic<bool> g_changes_overflowed{false};
/// The changes lost to a full table.
std::atomic<uint32_t> g_changes_lost{0};

/// The changes taken off the table for recording: interaction tier only, filled and read in one drain.
std::array<RecordingChange, kRecordingChanges> g_taken_changes{};
uint8_t g_taken_count = 0;
bool g_taken_overflowed = false;
/// The next change the drain records throws (throw_at_next_change_for_test()).
bool g_throw_at_next_change = false;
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

/// @return The room for @p kind: a take's finish and an arrangement take's end may use the room kept for them, whose
///         loss loses more than their undo.
std::size_t room_for(RecordingChange::Kind kind) {
	using Kind = RecordingChange::Kind;
	const bool kept = kind == Kind::TAKE_FINISHED || kind == Kind::AUDIO_TAKE_FINISHED || kind == Kind::TAKE_ABORTED
	                  || kind == Kind::ARRANGEMENT_TAKE_ENDED;
	return kept ? kRecordingChanges : kRecordingChanges - kKeptRoom;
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

/// The outcome of add_to_row().
enum class Added : uint8_t {
	Added,  ///< The note is in the row.
	There,  ///< A note is there already.
	NoRoom, ///< No room for the row's stack: the note is lost.
};

/// Adds @p note to @p clip's @p row, with the row's probability, iterance and fill when @p row_defaults.
Added add_to_row(::Song& song, ::InstrumentClip& clip, NoteRow& row, Note note, bool row_defaults) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* with_row = bridge::row_stack_of(memory, song, clip, row);
	if (with_row == nullptr) {
		return Added::NoRoom;
	}
	if (row_defaults) {
		note.probability = row.getDefaultProbability();
		note.iterance = row.getDefaultIterance();
		note.fill = row.getDefaultFill(with_row);
	}
	return row.attemptNoteAdd(note.pos, note.length, note.velocity, note.probability, note.iterance, note.fill,
	                          with_row)
	               != 0
	           ? Added::Added
			   : Added::There;
}

/// Adds @p change's note to its row: the row it names (NOTE_ADDED), or (NOTE_DEFERRED) the clip's row at its y, made
/// where a melodic clip lacks one, a kit's row of the drum of its kit row where it names one (none: the drum has no
/// row now, and the note is dropped, as a drum with no row records nothing), else a kit's row at index y; unrecorded:
/// undo keeps a row a note made. The add is a frame of the take's in its pass's step when it is undone with the take.
void land_note(::Song& song, ::Clip& clip, const RecordingChange& change, DrainStep& steps) {
	if (clip.type != ClipType::INSTRUMENT) {
		return;
	}
	auto& instrument_clip = static_cast<::InstrumentClip&>(clip);
	NoteRow* row = nullptr;
	if (change.kind == RecordingChange::Kind::NOTE_ADDED) {
		row = instrument_clip.find_row(change.row);
		if (row == nullptr) {
			return; // its row went, and the note's undo with it
		}
	}
	else if (instrument_clip.output->type == OutputType::KIT && change.kit_row) {
		// A kit row named by its drum's kit row: the clip's row of that drum
		if (Drum* drum = static_cast<Kit*>(instrument_clip.output)->drumWithId(std::to_underlying(*change.kit_row))) {
			row = instrument_clip.getNoteRowForDrum(drum);
		}
		if (row == nullptr) {
			return; // the drum, or its row, went since its strike: no room was missed
		}
	}
	else if (instrument_clip.output->type == OutputType::KIT) {
		// A kit row is named by its index: no edit runs between the render's block and the drain to move it
		if (change.y >= 0 && change.y < std::ssize(instrument_clip.noteRows)) {
			row = &instrument_clip.noteRows[change.y];
		}
	}
	else {
		row = instrument_clip.getNoteRowForYNote(change.y);
		if (row == nullptr) {
			row = instrument_clip.create_note_row_for_pitch(change.y);
		}
	}
	if (row == nullptr) {
		actionLogger.note_record_failed(); // no room for the row: the note is lost
		return;
	}
	Action* const step = change.record && !change.arrangement ? steps.get(change.pass) : nullptr;
	Added added = Added::There;
	edits::record_take_writes(
	    song, step, [&] { added = add_to_row(song, instrument_clip, *row, change.after, change.row_defaults); });
	if (added == Added::NoRoom) {
		actionLogger.note_record_failed();
	}
	if (added == Added::Added && change.kind == RecordingChange::Kind::NOTE_DEFERRED && !change.still_active) {
		// it sounded when struck: the row's first pass does not play it again. The row's play state is the render's
		const AudioExcludedSection held;
		if (players::RowPlayer* player = players::row_player_to_write(instrument_clip, *row)) {
			player->set_ignore_note_ons_before(1);
		}
	}
}

/// Adds @p note, moved out of @p from in the take before @p overdub, at the overdub's start, in the row of @p from's
/// drum or pitch: a melodic row the overdub lacks is made. The row does not play it again at its start: it sounds on
/// from the take.
void take_moved_note(::Song& song, ::InstrumentClip& overdub, const NoteRow& from, Note note) {
	NoteRow* row = nullptr;
	if (overdub.output->type == OutputType::KIT) {
		row = overdub.getNoteRowForDrum(from.drum);
	}
	else {
		row = overdub.getNoteRowForYNote(from.y());
		if (row == nullptr) {
			row = overdub.create_note_row_for_pitch(from.y());
		}
	}
	note.pos = 0;
	if (row != nullptr && add_to_row(song, overdub, *row, note, false) == Added::Added) {
		const AudioExcludedSection held; // the row's play state is the render's
		if (players::RowPlayer* player = players::row_player_to_write(overdub, *row)) {
			player->set_ignore_note_ons_before(1);
		}
	}
}

/// Lands @p change's finished take (land_take_finish()), in its pass's step.
void land_finish(::Song& song, ::Clip& clip, const RecordingChange& change, DrainStep& steps) {
	if (clip.type != ClipType::INSTRUMENT) {
		return;
	}
	::Clip* const next = change.next_clip ? song.clipForId(std::to_underlying(*change.next_clip)) : nullptr;
	auto* const overdub =
	    next != nullptr && next->type == ClipType::INSTRUMENT ? static_cast<::InstrumentClip*>(next) : nullptr;
	land_take_finish(song, static_cast<::InstrumentClip&>(clip), overdub,
	                 change.arrangement ? nullptr : steps.get(change.pass));
}

void record_change(::Song& song, const RecordingChange& change, DrainStep& steps);

/// Records @p change as record_change() does; a change whose write throws (no room for an allocation) fails alone: the
/// history breaks, and the drain goes on to the next.
void record_change_alone(::Song& song, const RecordingChange& change, DrainStep& steps) {
	try {
		record_change(song, change, steps);
	} catch (const deluge::exception&) {
		actionLogger.note_record_failed();
		steps.forget(); // the step the throw left may be half written: the next change asks again
	}
}

/// Records @p change's inverse into @p steps, or makes what it waited for.
void record_change(::Song& song, const RecordingChange& change, DrainStep& steps) {
	using Kind = RecordingChange::Kind;
	if (std::exchange(g_throw_at_next_change, false)) {
		throw deluge::exception::BAD_ALLOC;
	}
	if (change.kind == Kind::NONE) {
		return;
	}
	::Clip* clip = song.clipForId(std::to_underlying(change.clip));
	if (clip == nullptr) {
		return; // its take went, and its undo with it
	}
	if (change.kind == Kind::NOTE_ADDED || change.kind == Kind::NOTE_DEFERRED) {
		land_note(song, *clip, change, steps);
		return;
	}
	if (change.kind == Kind::TAKE_FINISHED) {
		land_finish(song, *clip, change, steps);
		return;
	}
	if (change.kind == Kind::TAKE_ABORTED) {
		actionLogger.drop_step_of_start_only(change.clip);
		steps.forget(); // the step it held may be the one dropped
		return;
	}
	if (change.kind == Kind::CLIP_EXTENDED) {
		if (clip->playback_length() < static_cast<int32_t>(change.new_length)) {
			return; // the record's length was written or put back since, which the render plays instead
		}
		Action* const step = change.arrangement ? nullptr : steps.get(change.pass);
		edits::record_take_writes(song, step, [&] { clip->land_extend(static_cast<int32_t>(change.new_length)); });
		return;
	}
	if (change.kind == Kind::ARRANGEMENT_TAKE_ENDED) {
		clip->output->land_arrangement_end(song, *clip, change.end_pos, change.time_remainder);
		return;
	}
	if (change.kind == Kind::AUDIO_TAKE_FINISHED) {
		if (clip->type == ClipType::AUDIO) {
			Action* const step = change.record && !change.arrangement ? steps.get(change.pass) : nullptr;
			land_audio_take(song, *static_cast<AudioClip*>(clip), change.pre_margin, step);
		}
		return;
	}
}

} // namespace

void land_take_finish(::Song& song, ::InstrumentClip& take, ::InstrumentClip* overdub, Action* step) {
	struct Moved {
		const NoteRow* from;
		Note note;
	};
	std::vector<Moved> moved;
	edits::record_take_writes(song, step, [&] {
		// The render's length first, where its extend's report was lost: the notes past the record's length are the
		// take's
		if (take.playback_length() > take.loopLength()) {
			take.land_extend(take.playback_length());
		}
		take.finish_take_notes([&](const NoteRow& from, const Note& note) {
			if (overdub != nullptr) {
				moved.push_back({.from = &from, .note = note});
			}
		});
	});
	if (!moved.empty()) {
		edits::record_take_writes(song, nullptr, [&] {
			for (const Moved& m : moved) {
				take_moved_note(song, *overdub, *m.from, m.note);
			}
		});
	}
}

void land_audio_take(::Song& song, AudioClip& clip, bool pre_margin, Action* step) {
	// What the holder has, copied out: the record's setters write the holder too
	const std::string path = clip.sampleHolder.filePath;
	const uint64_t start_pos = clip.sampleHolder.startPos;
	const uint64_t end_pos = clip.sampleHolder.endPos;
	const auto write = [&] {
		clip.setSampleFilePath(path.c_str());
		clip.setSampleStartPos(start_pos);
		clip.setSampleEndPos(end_pos);
		if (pre_margin) {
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
	if (change.kind == RecordingChange::Kind::CLIP_EXTENDED) {
		// A length is absolute: a clip's newer extend in the same pass replaces its older, so a take holds one
		for (RecordingChange& noted : std::span{g_changes.data(), count}) {
			if (noted.kind == change.kind && noted.clip == change.clip && noted.song == change.song
			    && noted.pass == change.pass && noted.arrangement == change.arrangement) {
				noted.new_length = change.new_length;
				return;
			}
		}
	}
	if (count >= room_for(change.kind)) {
		g_changes_overflowed.store(true, std::memory_order_relaxed);
		g_changes_lost.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	g_changes[count] = change;
	g_changes_count.store(count + 1, std::memory_order_release);
}

uint32_t recording_changes_lost() {
	return g_changes_lost.load(std::memory_order_relaxed);
}

void note_audio_take_finished(const AudioClip& clip, bool pre_margin, bool record) {
	note_recording_change({.kind = RecordingChange::Kind::AUDIO_TAKE_FINISHED,
	                       .clip = project::ClipId{clip.id()},
	                       .record = record,
	                       .pre_margin = pre_margin});
}

void take_recording_changes() {
	g_taken_count = g_changes_count.load(std::memory_order_relaxed);
	std::copy_n(g_changes.begin(), g_taken_count, g_taken_changes.begin());
	g_changes_count.store(0, std::memory_order_release);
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
			record_change_alone(song, change, steps);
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
	// However the drain ends, the next may run
	struct Recording {
		Recording() = default;
		Recording(const Recording&) = delete;
		Recording& operator=(const Recording&) = delete;
		~Recording() { g_recording_take = false; }
	} const recording;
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
				record_change_alone(song, change, steps);
			}
		}
		record_taken_recording_starts_of(song, *pass);
	}
	end_taken_recording_starts();
	actionLogger.close_passes_before(taken_at);
	model::end_pass_runs_before(taken_at); // their steps are closed already: the runs go with them
}

void forget_recording_changes(project::ClipId clip) {
	TableWrite write;
	const uint8_t count = g_changes_count.load(std::memory_order_relaxed);
	const auto kept =
	    std::remove_if(g_changes.begin(), g_changes.begin() + count, [clip](const RecordingChange& change) {
		    return change.clip == clip && change.song == currentSong;
	    });
	g_changes_count.store(static_cast<uint8_t>(kept - g_changes.begin()), std::memory_order_release);
	// An extend forgotten is never written: the render plays the record's length again
	if (::Clip* forgotten = currentSong != nullptr ? currentSong->clipForId(std::to_underlying(clip)) : nullptr) {
		forgotten->play_record_length();
	}
}

void throw_at_next_change_for_test() {
	g_throw_at_next_change = true;
}

void forget_recording_changes_of(const ::Song& song) {
	TableWrite write;
	const uint8_t count = g_changes_count.load(std::memory_order_relaxed);
	const auto kept = std::remove_if(g_changes.begin(), g_changes.begin() + count,
	                                 [&song](const RecordingChange& change) { return change.song == &song; });
	g_changes_count.store(static_cast<uint8_t>(kept - g_changes.begin()), std::memory_order_release);
}

} // namespace deluge::channel
