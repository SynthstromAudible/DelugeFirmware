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
/// @brief The engine song's lane access: the project song reaches the tree's lanes and those the engine holds outside
/// it (a melodic note row's MPE lanes) by their addresses.

#include "project/param_address.h"

import std;

class Song;

namespace deluge::project {
class DocAutoParam;
} // namespace deluge::project

namespace deluge::bridge {

/// @brief [interaction] Notes that @p value played while @p address held @p lane's version: a later undo or redo
///        putting that version back plays it, as the player found it (an expression lane plays a note's value, not
///        its lane's; a set no player plays shows its lane's). The newest note of a version wins; the oldest version
///        noted goes once the record is full.
void note_played(const project::ParamAddress& address, const project::DocAutoParam& lane, int32_t value);
/// @return What played while @p address held @p lane's version, where noted.
[[nodiscard]] std::optional<int32_t> played_at(const project::ParamAddress& address, const project::DocAutoParam& lane);

/// @brief @p song's project song reaches its lanes through the engine from now on (project::Song::set_lane_access).
void install_lane_access(::Song& song);

} // namespace deluge::bridge
