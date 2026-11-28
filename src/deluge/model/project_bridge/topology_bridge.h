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

class Song;

namespace deluge::bridge {

/// @brief Rewrites @p song's topology records from its runtime lists: the output list's order (hibernating instruments
///        are not tracks), each kit's drum list, the session and arrangement-only clip arrays, each clip's output, and
///        each output's clip instances. An instance keeps the id its runtime instance carries; one without is given a
///        new one, written back onto it.
/// @param song The song whose runtime is read and whose records are rewritten.
void refresh_topology(::Song& song);

/// @brief [task] [audio] Notes that a list the topology mirrors has changed. Safe from either tier.
void mark_topology_dirty() noexcept;

/// @brief [task] Refreshes the current song's topology when a change was noted since the last refresh.
void refresh_topology_if_dirty();

} // namespace deluge::bridge
