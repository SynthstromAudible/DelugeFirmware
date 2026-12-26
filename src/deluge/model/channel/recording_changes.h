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
class Song;

/// The changes the render makes to a recording take, on their way to undo.
///
/// The render records no undo, and writes no record of a take's extend or its early notes: it notes what happened here,
/// with the recording pass it happened in, in a fixed table it allocates nothing for. The interaction tier drains the
/// table where no gesture holds a step (the commit before every job, an undo or redo, a live note's entry, an
/// interaction-tier start) and makes the writes, each a frame of the take's whose version pairs its pass's RECORD step
/// holds (edits::record_take_writes). A finish's lengthen and move, and an audio take's sample, the render writes; the
/// drain records their undo by id.
namespace deluge::channel {

/// The changes noted between two drains.
inline constexpr std::size_t kRecordingChanges = 64;
/// Of those, the room kept for the changes whose loss loses more than their undo: a note waiting for its row loses the
/// note, a finished audio take its sample's record.
inline constexpr std::size_t kKeptRoom = 8;

/// @brief One change the render made to a recording take.
struct RecordingChange {
	/// @brief What changed.
	enum class Kind : uint8_t {
		NONE,                ///< Nothing: a change not filled in, which the drain skips.
		CLIP_EXTENDED,       ///< The take's length grew at its loop end, to @ref new_length.
		NOTE_LENGTHENED,     ///< The note on @ref row became @ref after from @ref before.
		NOTE_MOVED_OUT,      ///< The note @ref before left @ref row (moved into the next overdub).
		NOTE_ADDED,          ///< The note @ref after waits for the drain to add it to @ref row.
		NOTE_DEFERRED,       ///< The note @ref after waits for the drain to make the clip's row at @ref y and add it.
		AUDIO_TAKE_FINISHED, ///< An audio take took its sample, which its clip's holder has: its record to land.
		TAKE_ABORTED,        ///< An audio take was aborted: a step holding only its start goes.
	};
	Kind kind = Kind::NONE;
	const ::Song* song = nullptr;   ///< The song it was noted in (set when noted): clip ids are each song's own.
	project::ClipId clip{};         ///< The take's clip.
	project::NoteRowId row{};       ///< NOTE_LENGTHENED, NOTE_MOVED_OUT, NOTE_ADDED: the row.
	int16_t y = 0;                  ///< NOTE_DEFERRED: the pitch of the row to make.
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
	Note before;                    ///< NOTE_LENGTHENED, NOTE_MOVED_OUT: the note as it was.
	Note after;                     ///< NOTE_LENGTHENED: the note as it is; NOTE_ADDED, NOTE_DEFERRED: the note to add.
};

/// @brief [audio] [interaction] Notes @p change; on a full table the history breaks at the next drain.
void note_recording_change(RecordingChange change);

/// @brief [audio] [interaction] Notes that @p clip's audio take took its sample, which the clip's holder now has: the
///        drain lands it in the clip's record (land_audio_take()), its undo in the take's step when @p record. It uses
///        the room kept for it: only a table full of kept changes loses it, and then the history breaks.
/// @param pre_margin Whether the take kept a margin before its start.
void note_audio_take_finished(const AudioClip& clip, bool pre_margin, bool record);

/// @brief [interaction] Writes the sample @p clip's holder has into its record (the path, window and, with
///        @p pre_margin, the attack) and names the clip after it; with @p step, the step holds the writes as its undo,
///        which puts the record and the name back as they were.
void land_audio_take(::Song& song, AudioClip& clip, bool pre_margin, Action* step);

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

/// @brief [interaction] [audio] Forgets the noted changes of @p clip in the current song: its take was aborted.
void forget_recording_changes(project::ClipId clip);

/// @brief [interaction] Forgets the changes noted in @p song: it goes.
void forget_recording_changes_of(const ::Song& song);

} // namespace deluge::channel
