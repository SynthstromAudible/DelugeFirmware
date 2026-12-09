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

#include "model/clip/clip_writes.h"
#include "playback/recording_pass.h"
#include "project/topology/ids.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

class Clip;
class Output;
class Song;

/// A take's arrangement instances on the working-copy channel (working_copy_table.h).
///
/// While a take records into the arrangement, the render writes the instances it makes into a copy it owns, one per
/// recording output, and reads its own from there; it writes no `Output::arrangement instances`. Before every job, and
/// before the interaction tier reads a take's instances, the commit brings each entry into the store with the instance
/// Edits (no undo record, except for a linear take's own instance, whose creation and final length the commit records
/// into the RECORD step). Applied entries that are closed leave the copy, their ids kept for the take's undo, so the
/// copy needs room only for what a job's span adds.
namespace deluge::channel {

/// The entries one copy holds between two commits.
inline constexpr std::size_t kTakeEntries = 64;

/// @brief [interaction] Arms @p output for a take: installs its instance copy, with room, if it has none.
/// @return Whether it has one (false when out of room: the take's instances on it are dropped, counted).
[[nodiscard]] bool arm_instance_copy(Output& output);

/// @brief [render] or [interaction] A new take instance at @p pos playing @p clip for @p length, closing the output's
///        open one there (cut to end at @p pos).
/// @param undoable A linear take's own instance: the commit records its creation and its final length.
/// @return Whether it was kept (false with no copy or no room: counted).
bool begin_take_instance(Output& output, Clip& clip, int32_t pos, int32_t length, bool undoable = false);

/// @brief [render] or [interaction] Whether @p output has a copy with room for another take instance.
[[nodiscard]] bool has_take_room(const Output& output);

/// @brief [render] or [interaction] The output's open take instance ends at @p pos, if it began before @p pos and plays
///        @p clip (or any clip, @p even_if_other); one that would end where it began is dropped.
void end_take_instance(Output& output, const Clip& clip, int32_t pos, bool even_if_other = false);

/// @brief [render] or [interaction] The open take instance's clip and length (a clone taking over, a linear take's
///        final length), keeping it open unless @p close.
void set_open_take_instance(Output& output, Clip& clip, int32_t length, bool close);

/// An open take instance as the render reads it.
struct OpenTakeInstance {
	Clip* clip;
	int32_t pos;
	int32_t length;
};
/// @brief [render] or [interaction] The output's open take instance, if any.
[[nodiscard]] std::optional<OpenTakeInstance> open_take_instance(const Output& output);

/// @brief [interaction] At a job's start: while recording, arms a copy for every output a take may record on (one
///        armed for linear recording; while the session records into the arrangement, each with a session clip), so
///        the render finds one; once recording is off, ends every copy but a linear take's still being written, and
///        finishes the take.
void arm_or_end_instance_copies(::Song& song);

/// @brief [interaction] Hands the clips made since the last commit to the model, then brings every copy's entries into
///        the store (no undo record but a linear take's), compacts the applied closed ones, and releases the copies
///        whose take ended. Before every job, and before the interaction tier reads a take's instances.
void commit_instance_copies(::Song& song);

/// @brief [interaction] Removes the pending overdubs the render discarded since the last time: one still pending is
///        taken off the channel and freed, a listed one leaves the session as deletePendingOverdubs removes one. Only
///        where no gesture holds a clip or a place in the lists: before every job's commit, and before an undo's.
void remove_dropped_clips(::Song& song);

/// @brief [render] or [interaction] The take on @p output has ended (unless its linear take still records): its copy is
///        released at the next commit.
void end_take_instances(Output& output);

/// @brief [interaction] The take is over: ends every copy (an instance still open ends where it stands; a linear take
///        still recording keeps its copy), commits them, then records the take's undo in its ARRANGEMENT_RECORD step
///        (the arrangement-only clips it made, then a removal of each instance it added, so undo and redo keep clips
///        and instances valid both ways), and forgets the take. A linear take's own undo is in its RECORD step.
void finish_take(::Song& song);

/// What made a pending clip, which decides how the commit records it.
enum class MadeKind : uint8_t {
	TAKE,        ///< an arrangement take's clip: recorded at the take's end (finish_take)
	LINEAR_TAKE, ///< a linear take's own clip: its addition recorded in the RECORD step
	OVERDUB,     ///< a pending overdub: its creation is not undoable
};

/// The clips the render can make between two commits.
inline constexpr std::size_t kPendingMadeClips = 16;

/// @brief [render] or [interaction] Notes @p clip, just made with its own recipe, as pending: it is in no list, and
///        reaches the model by id at the next commit (hand_in_made_clips), in @p list at @p index.
/// @return Whether it was noted (false with no room: the caller checked has_made_clip_room() first).
bool note_made_clip(Clip& clip, model::ClipList list, int32_t index, MadeKind kind);

/// @brief [render] or [interaction] Whether another made clip can be noted before the next commit.
[[nodiscard]] bool has_made_clip_room();

/// Pending made clips, copied out so a walk visits them outside the hold on the render; each with the list and place
/// it will take.
struct PendingMadeClips {
	std::array<Clip*, kPendingMadeClips> clips{};
	std::array<model::ClipList, kPendingMadeClips> lists{};
	std::array<int32_t, kPendingMadeClips> indexes{};
	std::size_t count = 0;
	/// @return The first pending clip.
	[[nodiscard]] Clip* const* begin() const noexcept { return clips.data(); }
	/// @return Past the last pending clip.
	[[nodiscard]] Clip* const* end() const noexcept { return clips.data() + count; }
};

/// @brief [render] or [interaction] The clips made since the last commit that @p song's lists do not hold yet: what a
///        walk of the lists visits after them, to reach every clip the song plays. Allocates nothing.
[[nodiscard]] PendingMadeClips pending_made_clips(const ::Song& song);

/// @brief [interaction] Hands every pending clip of @p song to the model by id: kept among the unlisted clips, then an
///        AddClip to its list at its place. A linear take's own records the AddClip's inverse in the RECORD step; the
///        other takes' clips are recorded at the take's end (finish_take); an overdub's creation records nothing. A
///        clip with no room stays pending until the next commit. The start of every commit.
/// @param only The one clip to hand in, a gesture's own (null: every pending clip). A gesture hands in only what it
///        made: a take's clip would record into the RECORD step while the gesture's own step is open.
void hand_in_made_clips(::Song& song, const Clip* only = nullptr);

/// @brief [interaction] Frees the pending clips that play on @p song's outputs: the song goes, and nothing can reach
///        them.
void free_pending_made_clips(::Song& song);

/// @brief [render] or [interaction] Notes @p clip, a pending overdub (listed, or still pending here), for removal at
///        the next remove_dropped_clips(), which records no undo for it: the render, which may neither write the lists
///        nor free a clip, discards one this way. The caller has disarmed it.
/// @return Whether it was noted (false with no room: counted; the clip stays, disarmed, for a later discard).
bool note_dropped_clip(Clip& clip);

/// @brief [interaction] Forgets every clip noted for removal: their song goes, and frees them with itself.
void forget_dropped_clips();

/// @brief [render] or [interaction] Whether @p clip is noted for removal: the walks that look for pending overdubs skip
///        it.
[[nodiscard]] bool dropped(const Clip& clip);

/// @brief [interaction] Takes @p clip, still pending, off the channel; the caller frees it.
/// @return Whether it was pending.
bool drop_made_clip(Clip& clip);

/// What a recording's start was, which decides its undo.
enum class RecordingStart : uint8_t {
	CLIP,               ///< a clip began linear recording
	OVERDUB,            ///< a pending overdub began recording
	OVERDUB_NEW_OUTPUT, ///< a pending overdub made an output to record on: a track made, so no undo (P5-5)
};

/// @brief [render] or [interaction] Notes that @p clip began linear recording: the next job's commit, or an undo's,
///        records its undo by id (on the interaction tier, the caller records it at once).
void note_recording_start(const Clip& clip, RecordingStart kind);

/// @brief [interaction] Forgets @p clip's noted recording start: it was aborted before its undo was recorded.
void forget_recording_start(const Clip& clip);

/// @brief [interaction] Forgets every noted recording start: their song goes.
void forget_recording_starts();

/// @brief [interaction] Records each noted recording start into its pass's RECORD step, at its oldest end, by id: a
/// clip's
///        begin; an overdub's play state, then its existence (the RemoveClip inverse, oldest); an overdub that made an
///        output, a clip the model does not hold, or more starts than were noted, break the history. Only where no
///        gesture holds a step: the commit before every job, and an undo's or redo's.
void record_recording_starts(::Song& song);
/// @brief [interaction] Takes the noted recording starts off the channel for record_taken_recording_starts(). The
///        caller holds the render off, so they are taken in one moment with the take's changes.
void take_recording_starts();
/// @brief [interaction] Records the starts take_recording_starts() took, as record_recording_starts() does, each
///        pass's into its step, earliest pass first.
void record_taken_recording_starts(::Song& song);
/// @return The earliest pass after @p after (any, after none) among the starts take_recording_starts() took.
[[nodiscard]] std::optional<playback::RecordingPass>
taken_start_pass_after(std::optional<playback::RecordingPass> after);
/// @brief [interaction] Records the taken starts of @p pass into its step, as record_taken_recording_starts() does.
void record_taken_recording_starts_of(::Song& song, playback::RecordingPass pass);
/// @brief [interaction] Lets go of the taken starts, all recorded; more noted than there was room for break the
///        history.
void end_taken_recording_starts();

/// @brief [interaction] Forgets the take on @p output's added ids, recording no undo for them (a spec's teardown).
void forget_take_added(const Output& output);

#ifdef DELUGE_HOST
/// The made clips, as the commits found them.
struct MadeClipCounts {
	uint32_t handed_in = 0;       ///< Brought into the model by a commit.
	uint32_t listed_early = 0;    ///< Already in a runtime list when the commit came (must stay 0).
	uint32_t render_overdubs = 0; ///< Overdubs the render made, handed in.
};
/// @return The made clips the commits have handed in so far, how many the render had listed itself, and how many of
///         them were overdubs the render made.
[[nodiscard]] MadeClipCounts made_clip_counts() noexcept;
/// @brief Counts an instance-vector edit made on the render tier (it must stay 0).
void note_render_instance_write() noexcept;
/// @return Instance-vector edits made on the render tier.
[[nodiscard]] uint32_t render_instance_writes() noexcept;
#endif
/// @return Take instances dropped for want of a copy or of room in one.
[[nodiscard]] uint32_t take_instance_overflows() noexcept;

} // namespace deluge::channel
