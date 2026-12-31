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

#include "model/note/note.h"
#include "playback/recording_pass.h"
#include "project/topology/ids.h"

import std.compat;

class Action;
class AudioClip;
class InstrumentClip;
class Song;

/// The changes the render makes to a recording take, on their way to undo.
///
/// The render records no undo, and writes no record of a take: of its extend, its early notes or its finish, it notes
/// what happened here, with the recording pass it happened in, in a fixed table it allocates nothing for. The
/// interaction tier drains the table where no gesture holds a step (the commit before every job, an undo or redo, a
/// live note's entry, an interaction-tier start) and makes the writes, each a frame of the take's whose version pairs
/// its pass's RECORD step holds (edits::record_take_writes). An audio take's sample the render writes into the clip's
/// holder; the drain lands it in the record.
namespace deluge::channel {

/// The early notes (or notes waiting for their row) the takes beginning in one render block may report between them:
/// a player's chord with MIDI's held notes. A chord held into many takes begun at once may exceed it.
inline constexpr std::size_t kEarlyNotesPerBlock = 32;
/// The takes one render block may reach the end of at once: a scene launch's.
inline constexpr std::size_t kTakesPerBlock = 16;
/// The changes noted between two drains: one render block's worst case. Each take holds one extend (a clip's newer
/// extend replaces its older) and reports one finish (TAKE_FINISHED, AUDIO_TAKE_FINISHED or TAKE_ABORTED), and an
/// arrangement take its end as well (ARRANGEMENT_TAKE_ENDED); the takes begun report their early notes. A drain runs
/// before every job, so a block's reports rarely meet another's.
inline constexpr std::size_t kRecordingChanges = (3 * kTakesPerBlock) + kEarlyNotesPerBlock;
/// Of those, the room only a take's finish and an arrangement take's end may use (TAKE_FINISHED, AUDIO_TAKE_FINISHED,
/// TAKE_ABORTED, ARRANGEMENT_TAKE_ENDED): two for each take, so early notes and extends that fill the rest cannot cost
/// a take its finish or its end.
inline constexpr std::size_t kKeptRoom = 2 * kTakesPerBlock;

/// @brief One change the render made to a recording take.
struct RecordingChange {
	/// @brief What changed.
	enum class Kind : uint8_t {
		NONE,                ///< Nothing: a change not filled in, which the drain skips.
		CLIP_EXTENDED,       ///< The take's length grew at its loop end, to @ref new_length.
		TAKE_FINISHED,       ///< The take finished, into the overdub @ref next_clip if any: its notes wait for the
		                     ///< drain (InstrumentClip::finish_take_notes()).
		NOTE_ADDED,          ///< The note @ref after waits for the drain to add it to @ref row.
		NOTE_DEFERRED,       ///< The note @ref after waits for the drain to make the clip's row at @ref y and add it.
		AUDIO_TAKE_FINISHED, ///< An audio take took its sample, which its clip's holder has: its record to land.
		TAKE_ABORTED,        ///< An audio take was aborted: a step holding only its start goes.
		ARRANGEMENT_TAKE_ENDED, ///< An arrangement take ended at @ref end_pos: its length to quantize, its instance to
		                        ///< end there (Output::land_arrangement_end()).
	};
	Kind kind = Kind::NONE;
	const ::Song* song = nullptr; ///< The song it was noted in (set when noted): clip ids are each song's own.
	project::ClipId clip{};       ///< The take's clip.
	project::NoteRowId row{};     ///< NOTE_ADDED: the row.
	std::optional<project::ClipId> next_clip; ///< TAKE_FINISHED: the overdub the take finished into.
	int16_t y = 0;                  ///< NOTE_DEFERRED: the pitch of the row (made if missing), or a kit row's index.
	bool record = true;             ///< NOTE_DEFERRED: whether its add is undone with the take (not a moved note's);
	                                ///< AUDIO_TAKE_FINISHED: whether its sample is (not an unfinished auto-overdub's).
	bool row_defaults = false;      ///< NOTE_ADDED, NOTE_DEFERRED: whether it takes the row's probability, iterance and
	                                ///< fill.
	bool still_active = false;      ///< NOTE_DEFERRED: whether its note may still sound into the row; when not, the row
	                                ///< ignores note-ons at its start, so the struck note is not played twice.
	bool arrangement = false;       ///< Noted while recording the arrangement, which records no undo (set when noted).
	playback::RecordingPass pass{}; ///< The pass it was noted in (set when noted): its undo goes in that pass's step.
	bool pre_margin = false;        ///< AUDIO_TAKE_FINISHED: whether the take kept a margin before its start, which
	                                ///< its attack softens.
	uint32_t new_length = 0;        ///< CLIP_EXTENDED: the length the render reached.
	int32_t end_pos = 0;            ///< ARRANGEMENT_TAKE_ENDED: where the take ended, in the arrangement.
	uint32_t time_remainder = 0;    ///< ARRANGEMENT_TAKE_ENDED: the time past @ref end_pos's tick it ended at.
	Note after;                     ///< NOTE_ADDED, NOTE_DEFERRED: the note to add.
	/// NOTE_DEFERRED in a kit: the clip row of this kit row, in place of @ref y (the render, playing a kit's rows as
	/// published, knows a drum's kit row, not its row's place).
	std::optional<project::KitRowId> kit_row;
};

/// @brief [audio] [interaction] Notes @p change. A full table counts it lost (recording_changes_lost()): the take
///        misses it, the history breaks at the next drain, and the render writes nothing instead.
void note_recording_change(RecordingChange change);

/// @return [interaction] The changes a full table could not hold, since the program began.
[[nodiscard]] uint32_t recording_changes_lost();

/// @brief [audio] [interaction] Notes that @p clip's audio take took its sample, which the clip's holder now has: the
///        drain lands it in the clip's record (land_audio_take()), its undo in the take's step when @p record.
/// @param pre_margin Whether the take kept a margin before its start.
void note_audio_take_finished(const AudioClip& clip, bool pre_margin, bool record);

/// @brief [interaction] Writes the sample @p clip's holder has into its record (the path, window and, with
///        @p pre_margin, the attack) and names the clip after it; with @p step, the step holds the writes as its undo,
///        which puts the record and the name back as they were.
void land_audio_take(::Song& song, AudioClip& clip, bool pre_margin, Action* step);

/// @brief [interaction] Lands @p take's finish: the render's length where the record's is behind it, then the notes
///        (InstrumentClip::finish_take_notes()), a frame whose pairs @p step holds (none: unrecorded); a note moved out
///        goes into @p overdub, unrecorded: that clip's own start undoes it.
void land_take_finish(::Song& song, InstrumentClip& take, InstrumentClip* overdub, Action* step);

/// @brief [interaction] Records every change noted in @p song, in order, by id into its pass's RECORD step, and makes
///        the notes that waited for a row. Only where no gesture holds a step.
void record_recording_changes(::Song& song);

/// @brief [interaction] Takes the noted changes off the table for record_taken_recording_changes(). The caller holds
///        the render off.
void take_recording_changes();

/// @brief [interaction] Records the changes take_recording_changes() took, as record_recording_changes() does.
void record_taken_recording_changes(::Song& song);

/// @brief [interaction] Records a take's noted changes and the recordings begun, both taken off the channel in one
///        moment, each into the step of the pass it was noted in: pass by pass, earliest first, each pass's changes
///        before its starts. Then closes the steps of the passes before the one current when it took them: nothing
///        is left to note in those. Only where no gesture holds a step; a drain inside a drain leaves what is noted
///        for the next.
void record_take(::Song& song);

/// @brief [interaction] [audio] Forgets the noted changes of @p clip in the current song: its take was aborted. An
///        extend forgotten is never written, so the render plays the record's length again.
void forget_recording_changes(project::ClipId clip);

/// @brief [interaction] The drain's next change throws, as an allocation the drain makes may: a spec's way to reach
///        the drain's recovery.
void throw_at_next_change_for_test();

/// @brief [interaction] Forgets the changes noted in @p song: it goes.
void forget_recording_changes_of(const ::Song& song);

} // namespace deluge::channel
