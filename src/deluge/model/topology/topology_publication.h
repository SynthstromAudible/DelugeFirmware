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

#include "model/topology/topology_snapshot.h"

#include <cstdint>

class Song;

namespace deluge::model {

/// @brief [interaction] Builds @p song's snapshot from its records and publishes it for the render; the snapshot it
///        replaces is retired through the engine's retire list. Records that name a missing runtime object publish
///        nothing: they are stale, and their refresh publishes again.
/// @param song The current song.
/// @return Whether a snapshot was published.
[[nodiscard]] bool publish_topology(::Song& song);

/// @brief [interaction] Withdraws the published snapshot, retiring it: the song it describes is going.
void clear_published_topology();

/// @brief [audio] [interaction] The snapshot published last.
/// @return The snapshot, or nullptr when none is published.
[[nodiscard]] const TopologySnapshot* published_topology() noexcept;

/// @brief [audio] Compares the published snapshot's pointer sequences with the render's own lists: the output list,
///        each kit's drums, each output's instances, both clip arrays. A snapshot's pointer is compared, never
///        dereferenced. A difference counts as a mismatch, or as a stale block while a noted change is not yet
///        published.
/// @param song The current song.
void check_topology_shadow(const ::Song& song) noexcept;

/// @brief Blocks whose published snapshot differed from the render's lists with every noted change published.
[[nodiscard]] uint32_t topology_mismatches() noexcept;

/// @brief Blocks whose published snapshot differed from the render's lists while a noted change was unpublished.
[[nodiscard]] uint32_t topology_stale_blocks() noexcept;

} // namespace deluge::model
