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

#include "base/error.h"
#include "project/param_address.h"
#include "project/param_automation.h"

import std.compat;

class Song;

/// @file
/// @brief A MIDI clip's CC lanes as model edits (P5-4a2c3b3): each changes the clip's CC list in the model (sorted by
/// CC) and marks the clip's CCs changed; the collection follows at its song's next publish point. Nothing here builds a
/// ModelStack or reads an engine manager.

namespace deluge::edits::midi_ccs {

/// @brief The CC list an edit changes: the clip's model slot, which its collection reads.
struct Store {
	std::vector<project::DocMidiParam>& ccs;
};

/// @brief The list the CC collection of the MIDI clip @p owner names reads (a track's: its active clip's). None where
/// @p owner names no MIDI clip, or its collection reads no model slot.
[[nodiscard]] std::optional<Store> store_at(::Song& song, const project::ParamAddress& owner);

/// @brief The clip's CC list (sorted by CC), or empty where the model holds none.
[[nodiscard]] std::span<const project::DocMidiParam> list_at(::Song& song, const project::ParamAddress& owner);

/// @name A listed CC lane's presence, as the lane store's restore makes and drops it (project::Song::make_lane,
///       drop_lane). An expression key is no listed CC: neither applies. The collection follows at once, as an edit's.
/// @{
/// @return Whether the clip holds @p lane's CC now: made, in its sorted place with an empty lane, where it lacked it.
[[nodiscard]] bool make_lane(::Song& song, const project::ParamAddress& lane);
/// @return Whether the clip held @p lane's CC, which it now lacks.
[[nodiscard]] bool drop_lane(::Song& song, const project::ParamAddress& lane);
/// @}

/// @name Edits by the owner's address: the store at @p owner, then the clip's CCs marked changed for the player.
/// @{
/// @brief Whether a make is an undo step's.
enum class Record : uint8_t {
	Yes, ///< An edit's or a learned input's: held by the structure step, so one undo takes back the CC and the write.
	No,  ///< A display's (legacy's level indicator makes the lane it shows): no undo step, as legacy took none.
};
/// @brief Create-on-edit: @p cc joins the clip's list in its sorted place with an empty lane, held where @p record
/// says by the structure step (edits::in_structure_step: its lane's pair, absent before, so one undo takes back the CC
/// and the write that made it), and the collection given the CC at once so the write finds its lane.
/// @return Whether it was made: false where the clip lists it already, or @p owner names no MIDI clip.
bool ensure(::Song& song, const project::ParamAddress& owner, uint8_t cc, Record record = Record::Yes);
/// @brief Move the lane of @p from to @p to in the MIDI clip @p owner names (a knob's CC move): its content (nodes,
/// base, played value) goes to @p to, whose own content the record keeps, a CC left empty leaves the list and an
/// expression key left empty plays 0; a playing player is told, as legacy's move told it. Both lanes are pairs of the
/// structure step (edits::in_structure_step), so the knob's move undoes whole.
/// @return Error::NONE, also where @p from has no lane to move; Error::INSUFFICIENT_RAM where @p to's lane cannot be
/// had (the content moved out of @p from is lost, as legacy's was).
Error rekey(::Song& song, const project::ParamAddress& owner, uint8_t from, uint8_t to);
/// @}

} // namespace deluge::edits::midi_ccs
