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

#include "project/note_address.h"

#include <cstdint>
#include <optional>

class InstrumentClip;
class Kit;
class NoteRow;
class Song;
class ModelStackWithNoteRow;
class ModelStackWithThreeMainThings;
class ModelStackWithTimelineCounter;

namespace deluge::bridge {

/// @brief The song's instrument clip with id @p id, in the session or the arrangement only; nullptr when none.
[[nodiscard]] ::InstrumentClip* instrument_clip_at(::Song& song, project::ClipId id);

/// @brief The address of @p row in @p clip; nullopt for a row with no id (a clip with no records).
[[nodiscard]] std::optional<project::NoteRowAddress> address_of(const ::InstrumentClip& clip, const ::NoteRow& row);

/// @brief The row @p address names, and its place in its clip now; nullptr when the song holds no such clip or row.
[[nodiscard]] ::NoteRow* row_at(::Song& song, project::NoteRowAddress address, int32_t* index = nullptr);

/// @brief The note-row stack for @p row, a row of @p clip in hand (one the clip may not yet have given an id), built in
///        @p memory; nullptr when @p clip does not hold @p row.
[[nodiscard]] ::ModelStackWithNoteRow* row_stack_of(void* memory, ::Song& song, ::InstrumentClip& clip, ::NoteRow& row);

/// @brief The note-row stack for the row @p address names, built in @p memory (`MODEL_STACK_MAX_SIZE` bytes);
///        nullptr when the song holds no such clip or row.
[[nodiscard]] ::ModelStackWithNoteRow* row_stack_at(void* memory, ::Song& song, project::NoteRowAddress address);

/// @brief The stack for lane @p lane of @p kit in @p clip, built in @p memory (`MODEL_STACK_MAX_SIZE` bytes): its row
///        there when it has one, the drum as owner, and the row's params, or, with no row, the song's backup of a sound
///        drum's params (none for a MIDI or gate drum, or a sound drum the song has no backup for).
/// @param clip The clip, which may be null: then the stack has no clip and no row.
/// @return nullptr when @p kit holds no such lane.
[[nodiscard]] ::ModelStackWithThreeMainThings* drum_stack_at(void* memory, ::Song& song, ::Kit& kit,
                                                             ::InstrumentClip* clip, project::KitRowId lane);

/// @brief The clip a menu or the shell host means for @p kit's lanes: the song's current clip when it is one of @p
/// kit's,
///        as main reads it, else the clip @p kit plays; null when neither is.
[[nodiscard]] ::InstrumentClip* lane_clip(::Song& song, ::Kit& kit);

/// @brief As drum_stack_at, built over @p stack, which keeps its own clip: the row is lane @p lane's in @p clip.
[[nodiscard]] ::ModelStackWithThreeMainThings* drum_stack_on(::ModelStackWithTimelineCounter& stack, ::Kit& kit,
                                                             ::InstrumentClip* clip, project::KitRowId lane);

} // namespace deluge::bridge
