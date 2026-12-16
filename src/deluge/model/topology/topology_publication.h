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
#ifdef DELUGE_HOST
#include <string>
#endif

class Output;
class Song;

namespace deluge::model {

/// @brief [interaction] Builds @p song's snapshot from its records and publishes it for the render as reflecting
///        @p generation; the snapshot it replaces is retired through the engine's retire list. Records that name a
///        missing runtime object, or name one twice, publish nothing: the render keeps the snapshot it has.
/// @param song       The current song.
/// @param generation The generation of noted changes the records were refreshed from.
/// @return Whether a snapshot was published.
[[nodiscard]] bool publish_topology(::Song& song, uint32_t generation);

/// @brief [interaction] Withdraws the published snapshot, retiring it: an object it names, or its whole song, is
///        going. The next publish point publishes again.
void clear_published_topology();

/// @brief [interaction] Publishes the snapshot without @p object, which is going: off its list, about to be retired.
///        Built in a spare kept as roomy as the published snapshot, so it allocates nothing. A snapshot that does not
///        name it is kept; one of a song that is going, or with no spare, is withdrawn until the next publish.
/// @param object The output, clip or song being retired.
void republish_topology_without(const void* object) noexcept;

/// @brief [audio] [interaction] The snapshot published last.
/// @return The snapshot, or nullptr when none is published.
[[nodiscard]] const TopologySnapshot* published_topology() noexcept;

/// @brief [audio] [interaction] The generation of noted changes the published snapshot reflects.
/// @return The generation.
[[nodiscard]] uint32_t published_generation() noexcept;

/// @brief [audio] [interaction] The head of @p song's output list, for walks that do not see the song's definition.
/// @param song The song.
/// @return Its first output, or nullptr.
[[nodiscard]] Output* first_output(const ::Song& song) noexcept;

/// @brief [audio] [interaction] The published snapshot of @p song: every change to its lists is published before the
///        render runs again (at the end of the operation that made it), so it is the render's lists.
/// @param song The song the caller walks.
/// @return The snapshot, or nullptr when none of @p song is published.
[[nodiscard]] const TopologySnapshot* render_topology(const ::Song& song) noexcept;

#ifdef DELUGE_HOST
/// What the shadow check has seen, block by block.
struct TopologyShadowCounts {
	uint32_t agreed;     ///< Blocks whose snapshot matched the render's lists.
	uint32_t mismatches; ///< Blocks whose snapshot differed from them: a change the render did not see.
	uint32_t missing;    ///< Blocks with no snapshot of the song.
};

/// @brief [audio] Compares the published snapshot's pointer sequences with the render's own lists: the output list
///        and both clip arrays. A snapshot's pointer is compared, never dereferenced. Any difference is a mismatch,
///        whatever was noted: the render reads the snapshot. A mismatch keeps the site of the newest noted change.
/// @param song The current song.
void check_topology_shadow(const ::Song& song) noexcept;
/// @brief The shadow check's counts so far.
[[nodiscard]] TopologyShadowCounts topology_shadow_counts() noexcept;
/// @brief Snapshots built while the records named an output or drum twice, or missed one: never published.
[[nodiscard]] uint32_t incomplete_publishes() noexcept;
/// @brief The sites of the newest noted change at each mismatch seen, each once ("file:line ..."), or empty.
[[nodiscard]] std::string topology_mismatch_sites();

/// @brief [interaction] Counts a retire of @p object while the published snapshot still names it: an object must not
///        be freed before every snapshot that names it.
/// @param object The output, drum or clip being retired.
void check_retired_unnamed(const void* object) noexcept;

/// @brief Retires seen while the published snapshot still named the object.
[[nodiscard]] uint32_t topology_retired_while_named() noexcept;
#endif

} // namespace deluge::model
