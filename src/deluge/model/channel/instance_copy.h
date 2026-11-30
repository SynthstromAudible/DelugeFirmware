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

#include "project/topology/ids.h"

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

/// @brief [interaction] Brings every copy's entries into the store (no undo record but a linear take's), compacts the
///        applied closed ones, and releases the copies whose take ended. Before every job, and before the interaction
///        tier reads a take's instances.
void commit_instance_copies(::Song& song);

/// @brief [render] or [interaction] The take on @p output has ended (unless its linear take still records): its copy is
///        released at the next commit.
void end_take_instances(Output& output);

/// @brief [interaction] The take is over: ends every copy (an instance still open ends where it stands; a linear take
///        still recording keeps its copy), commits them, then records the take's undo in its ARRANGEMENT_RECORD step
///        (the arrangement-only clips it made, then a removal of each instance it added, so undo and redo keep clips
///        and instances valid both ways), and forgets the take. A linear take's own undo is in its RECORD step.
void finish_take(::Song& song);

/// @brief [interaction] Forgets the take on @p output's added ids, recording no undo for them (a spec's teardown).
void forget_take_added(const Output& output);

#ifdef DELUGE_HOST
/// @brief Counts an instance-vector edit made on the render tier (it must stay 0).
void note_render_instance_write() noexcept;
/// @return Instance-vector edits made on the render tier.
[[nodiscard]] uint32_t render_instance_writes() noexcept;
#endif
/// @return Take instances dropped for want of a copy or of room in one.
[[nodiscard]] uint32_t take_instance_overflows() noexcept;

} // namespace deluge::channel
