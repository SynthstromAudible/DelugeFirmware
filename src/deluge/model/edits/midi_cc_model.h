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
#include "definitions_cxx.hpp"
#include "project/param_address.h"
#include "project/param_automation.h"

import std.compat;

class Song;

/// @file
/// @brief A MIDI clip's CC lanes as model edits (P5-4a2c3b3): each changes the clip's CC list in the model (sorted by
/// CC) and marks the clip's CCs changed; the collection follows at its song's next publish point. Nothing here builds a
/// ModelStack or reads an engine manager.

/// @brief A CC structure edit's undo record, and the lane content it carries while that is out of the clip.
struct CcEdit {
	enum class Op : uint8_t {
		Add,   ///< @c cc joined the list.
		Rekey, ///< @c cc's lane moved to @c to (a knob's CC move); either may be an expression key (120 on).
	};
	Op op;
	uint8_t cc;
	uint8_t to{};          ///< Rekey: where the lane went.
	bool to_listed{false}; ///< Rekey: whether @c to was a listed CC before the move (an expression key never is).
	/// Add: the CC's lane while it is out of the list (after an undo). Rekey: the content @c to held before the move.
	deluge::project::DocAutoParam lane;
	int32_t played{}; ///< Rekey: the value @c to played before the move.
};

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

/// @name Edits on a store. Each changes the store and returns the undo record, or none when there is nothing to do.
/// @{
/// @brief Create-on-edit: @p cc joins the list in its sorted place, with an empty lane; none where it is there.
[[nodiscard]] std::optional<CcEdit> ensure(Store store, uint8_t cc);
/// @brief Put the store's CCs as an Add @p edit had them at @p time (BEFORE undoes, AFTER redoes), carrying
/// the CC's lane out with it or back in. A Rekey moves lanes, so only the song form applies it.
void apply(Store store, CcEdit& edit, TimeType time);
/// @}

/// @name Edits by the owner's address: the store at @p owner, then the clip's CCs marked changed for the player.
/// @{
/// @brief Whether a make is an undo step's.
enum class Record : uint8_t {
	Yes, ///< An edit's or a learned input's: recorded in the open Action, so one undo takes back the CC and the write.
	No,  ///< A display's (legacy's level indicator makes the lane it shows): no undo step, as legacy took none.
};
/// @brief ensure() on the clip's list, recorded into the open Action where @p record says (so one undo takes back the
/// CC and the write that made it), and the collection given the CC at once so the write finds its lane. None where
/// @p owner names no MIDI clip: nothing is made.
[[nodiscard]] std::optional<CcEdit> ensure(::Song& song, const project::ParamAddress& owner, uint8_t cc,
                                           Record record = Record::Yes);
/// @brief Move the lane of @p from to @p to in the MIDI clip @p owner names (a knob's CC move): its content (nodes,
/// base, played value) goes to @p to, whose own content the record keeps, a CC left empty leaves the list and an
/// expression key left empty plays 0; a playing player is told, as legacy's move told it. Recorded into the open
/// Action, so the knob's move undoes whole.
/// @return Error::NONE, also where @p from has no lane to move; Error::INSUFFICIENT_RAM where @p to's lane cannot be
/// had (the content moved out of @p from is lost, as legacy's was).
Error rekey(::Song& song, const project::ParamAddress& owner, uint8_t from, uint8_t to);
/// @brief apply() on the clip's list, followed by the collection at once (modulation::followStructureNow): the
/// consequences an undo or redo reverts after it resolve their lanes through the collection.
void apply(::Song& song, const project::ParamAddress& owner, CcEdit& edit, TimeType time);
/// @}

} // namespace deluge::edits::midi_ccs
