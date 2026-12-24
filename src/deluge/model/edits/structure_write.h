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

/// @brief Runs @p write, a structure write that notes each lane it makes, moves or drops before it writes it, in its
///        own capture frame; what it replaced goes to structure_step() as record pairs (newer than what the step holds
///        already). Inside a recorded write's open frame (an edit under way) that frame notes its lanes
///        instead, so the edit's step holds one pair per lane; the param managers' pairs are still its own. A write
///        that changed nothing opens no step; with no step (steps off) nothing is recorded, and the history stays.
/// @return What @p write returns.
Error in_structure_step(::Song& song, deluge::base::function_ref<Error()> write);

} // namespace deluge::edits
