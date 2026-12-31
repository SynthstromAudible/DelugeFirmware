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

/// @file
/// @brief The one place an id becomes a note-row stack: a clip row's address, and the stack for it.
///
/// Outside the engine's own internals a row is named by its address (`project::NoteRowAddress`), never by its place
/// in the clip. Code that still needs a note-row stack for an engine call asks here, uses the stack at once and keeps
/// only the address. The stack return is transitional: it goes with the engine methods that take one.

#include "base/function_ref.h"
#include "model/note/note.h"
#include "project/note_address.h"
#include "project/topology/ids.h"

import std.compat;

class Drum;
class InstrumentClip;
class Kit;
class NonAudioDrum;
class NoteRow;
class Song;
class ModelStackWithNoteRow;
class ModelStackWithThreeMainThings;
class ModelStackWithTimelineCounter;

namespace deluge::bridge {

/// @brief The song's instrument clip with id @p id, in the session or the arrangement only.
/// @param song The song.
/// @param id The clip's id.
/// @return The clip; nullptr when the song holds no instrument clip with that id.
[[nodiscard]] ::InstrumentClip* instrument_clip_at(::Song& song, project::ClipId id);

/// @brief The address of @p row in @p clip.
/// @param clip The clip holding @p row.
/// @param row The row.
/// @return Its address; nullopt for a row with no id (a clip with no records).
[[nodiscard]] std::optional<project::NoteRowAddress> address_of(const ::InstrumentClip& clip, const ::NoteRow& row);

/// @brief The row @p address names.
/// @param song The song.
/// @param address The row's address.
/// @param index Set to the row's place in its clip now, when given and the row is found.
/// @return The row; nullptr when the song holds no such clip or row.
[[nodiscard]] ::NoteRow* row_at(::Song& song, project::NoteRowAddress address, int32_t* index = nullptr);

/// @brief The note-row stack for @p row, a row of @p clip in hand (one the clip may not yet have given an id).
/// @param memory Where to build the stack, `MODEL_STACK_MAX_SIZE` bytes.
/// @param song The song.
/// @param clip The clip holding @p row.
/// @param row The row.
/// @return The stack; nullptr when @p clip does not hold @p row.
[[nodiscard]] ::ModelStackWithNoteRow* row_stack_of(void* memory, ::Song& song, ::InstrumentClip& clip, ::NoteRow& row);

/// @brief The note-row stack for the row @p address names.
/// @param memory Where to build the stack, `MODEL_STACK_MAX_SIZE` bytes.
/// @param song The song.
/// @param address The row's address.
/// @return The stack; nullptr when the song holds no such clip or row.
[[nodiscard]] ::ModelStackWithNoteRow* row_stack_at(void* memory, ::Song& song, project::NoteRowAddress address);

/// @brief The note-row stack for the row on screen row @p y of @p clip, with no row when the clip has none there (a
///        pitch with no notes yet).
/// @param memory Where to build the stack, `MODEL_STACK_MAX_SIZE` bytes.
/// @param song The song.
/// @param clip The clip.
/// @param y The screen row.
/// @return The stack, never null; its row may be.
[[nodiscard]] ::ModelStackWithNoteRow* row_stack_on_screen(void* memory, ::Song& song, ::InstrumentClip& clip,
                                                           int32_t y);

/// @brief The stack for lane @p lane of @p kit in @p clip: its row there when it has one, the drum as owner, and the
///        row's params, or, with no row, the song's backup of a sound drum's params (none for a MIDI or gate drum, or a
///        sound drum the song has no backup for).
/// @param memory Where to build the stack, `MODEL_STACK_MAX_SIZE` bytes.
/// @param song The song.
/// @param kit The kit holding the lane.
/// @param clip The clip, which may be null: then the stack has no clip and no row.
/// @param lane The lane.
/// @return The stack; nullptr when @p kit holds no such lane.
[[nodiscard]] ::ModelStackWithThreeMainThings* drum_stack_at(void* memory, ::Song& song, ::Kit& kit,
                                                             ::InstrumentClip* clip, project::KitRowId lane);

/// @brief The clip a menu or the shell host means for @p kit's lanes: the song's current clip when it is one of
///        @p kit's, as main reads the current clip, else the clip @p kit plays.
/// @param song The song.
/// @param kit The kit.
/// @return The clip; nullptr when neither is.
[[nodiscard]] ::InstrumentClip* lane_clip(::Song& song, ::Kit& kit);

/// @brief As drum_stack_at, built over @p stack, which keeps its own clip. The stack is written into @p stack's own
///        memory, so a stack built from @p stack before is overwritten, and this one lasts until the next is built
///        there.
/// @param stack The clip stack to build over.
/// @param kit The kit holding the lane.
/// @param clip The clip whose row for the lane the stack holds; may be null.
/// @param lane The lane.
/// @return The stack; nullptr when @p kit holds no such lane.
[[nodiscard]] ::ModelStackWithThreeMainThings* drum_stack_on(::ModelStackWithTimelineCounter& stack, ::Kit& kit,
                                                             ::InstrumentClip* clip, project::KitRowId lane);

/// @brief A gold knob's turn on @p kit's selected MIDI or gate drum, on the clip the kit plays (the drum's channel or
///        note, or the knob's other value).
/// @param song The song.
/// @param kit The kit.
/// @param drum The drum, one of @p kit's.
/// @param which The knob, 0 or 1.
/// @param offset The turn, in detents.
/// @return Whether the drum took the turn, so its name shows.
[[nodiscard]] bool turn_drum_knob(::Song& song, ::Kit& kit, ::NonAudioDrum& drum, int32_t which, int32_t offset);

/// @brief Whether @p row's notes draw their tails in @p clip: always for a MIDI or CV track, else as the row's sound (a
///        kit row's drum, a synth's sound) sustains.
/// @param song The song.
/// @param clip The clip.
/// @param row The row, which may be null: then a synth's own sound decides, and a kit draws tails.
[[nodiscard]] bool row_draws_tails(::Song& song, ::InstrumentClip& clip, ::NoteRow* row);

/// @brief The play position @p address's row is at, in ticks, while it plays at a position of its own (its own loop
///        length or direction).
/// @return The position; nullopt for no such row, or a row the clip's position stands for.
[[nodiscard]] std::optional<int32_t> independent_play_pos(::Song& song, project::NoteRowAddress address);

/// @brief Ticks from @p note on @p row to the next note the knobs' region stops at: on a kit's row with affect-entire
///        off, the row's next note; otherwise the next note of any row of @p clip.
[[nodiscard]] int32_t distance_to_next_note(::Song& song, ::InstrumentClip& clip, ::NoteRow& row, ::Note& note);

/// @brief @p clip's notes moved while it plays: its next event and its automation read again.
void reread_after_note_move(::Song& song, ::InstrumentClip& clip);

/// @brief @p row of @p clip, a kit clip, plays @p drum (`NoteRow::setDrum`).
void set_row_drum(::Song& song, ::InstrumentClip& clip, ::NoteRow& row, ::Drum* drum);

/// @brief @p row of @p clip stops the note it sounds now.
void stop_row_note(::Song& song, ::InstrumentClip& clip, ::NoteRow& row);

/// @brief @p row of @p clip, playing, resumes from the play position: a note under it starts late where it may.
void resume_row_note(::Song& song, ::InstrumentClip& clip, ::NoteRow& row);

/// @brief @p use run on a stack for @p clip in @p song, for a legacy body that takes one.
void with_clip_stack(::Song& song, ::InstrumentClip& clip,
                     base::function_ref<void(::ModelStackWithTimelineCounter*)> use);

/// @brief @p use run on a stack for @p row of @p clip in @p song; not run for a row the clip does not hold.
void with_row_stack(::Song& song, ::InstrumentClip& clip, ::NoteRow& row,
                    base::function_ref<void(::ModelStackWithNoteRow*)> use);

} // namespace deluge::bridge
