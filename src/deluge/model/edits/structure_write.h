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
#include "base/function_ref.h"

class Action;
class Song;

namespace deluge::edits {

/// @brief The step a structure write lands in (a cable or a CC made, moved or taken away, often deep in a lane's
///        look-up): the open step, whatever its type; with none open, a parameter change's (the take's step while
///        recording). None where steps are off.
[[nodiscard]] Action* structure_step();

/// @brief What a structure write did: its error, and whether it changed the model.
struct StructureWrite {
	Error error = Error::NONE;
	bool changed = false;
};

/// @brief Runs @p write, a structure write that notes each lane it makes, moves or drops before it writes it, so the
///        step holds what it replaced as record pairs. Inside an edit under way (its transaction is open) that
///        transaction notes the lanes and, past the shield a plain Edit puts on them, the param managers, so the edit's
///        step holds the list and its lanes as one transaction's pairs: its lane record stands older than the managers'
///        pairs, so undo puts the list back before the lanes onto it; on redo a cable it made comes back with its depth
///        in its manager's version (the lane pair, judged first, finds no cable and leaves it). With no edit under way,
///        its own frame notes them, and they go to structure_step(), newer than what it holds. Either way, a write that
///        changed something makes sure a step is open for it; with none (steps off) nothing is recorded, and the
///        history stays.
/// @return @p write's error.
Error in_structure_step(::Song& song, deluge::base::function_ref<StructureWrite()> write);

} // namespace deluge::edits
