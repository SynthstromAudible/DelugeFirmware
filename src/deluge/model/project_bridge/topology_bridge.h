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

#include <atomic>
#include <cstdint>

class Song;

namespace deluge::project {
class Topology;
} // namespace deluge::project

namespace deluge::bridge {

/// @brief The topology @p song's runtime lists hold now, read under exclusion from the render. An instance that carries
///        no id yet is given one by @p ids, written back onto the runtime instance.
/// @param song The song to read.
/// @param ids  The records whose counter mints new instance ids.
/// @return The topology.
[[nodiscard]] project::Topology read_topology(::Song& song, project::Topology& ids);

/// @brief Rewrites @p song's topology records from its runtime lists: the output list's order (hibernating instruments
///        are not tracks), each kit's drum list, the session and arrangement-only clip arrays, each clip's output, and
///        each output's clip instances. An instance keeps the id its runtime instance carries; one without is given a
///        new one, written back onto it.
/// @param song The song whose runtime is read and whose records are rewritten.
void refresh_topology(::Song& song);

namespace detail {
/// How many changes to the lists the topology mirrors were noted. Inline, so the structural-edit hooks mark it without
/// linking the bridge.
inline std::atomic<uint32_t> topology_generation{0};
} // namespace detail

/// @brief [task] [audio] Notes that a list the topology mirrors has changed. Safe from either tier.
inline void mark_topology_dirty() noexcept {
	detail::topology_generation.fetch_add(1, std::memory_order_acq_rel);
}

/// @brief [task] [audio] Whether the published snapshot reflects every change noted so far.
/// @return True once the refresh that saw the latest noted change has published.
[[nodiscard]] bool topology_publication_current() noexcept;

/// @brief [task] Refreshes @p song's topology when a change was noted since the last refresh. On a failure the
///        records stay as they were and the change stays noted.
/// @param song The song to refresh: the current one, at a publish point.
void refresh_topology_if_dirty(::Song& song);

/// @brief [task] refresh_topology_if_dirty for the current song, if there is one.
void refresh_topology_if_dirty();

} // namespace deluge::bridge
