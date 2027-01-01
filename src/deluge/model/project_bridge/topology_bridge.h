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

#include "model/topology/topology_generation.h"

import std;
import deluge.project.clip_places;

class Output;
class Song;

namespace deluge::project {
class Topology;
struct Track;
} // namespace deluge::project

namespace deluge::bridge {

/// @brief The topology @p song's runtime lists hold now, read under exclusion from the render. Nothing else is read or
///        written, except that an instance carrying no id yet is given one by @p ids, written back onto the runtime
///        instance.
/// @param song The song to read.
/// @param ids  The records whose counter mints new instance ids.
/// @return The topology.
[[nodiscard]] project::Topology read_topology(::Song& song, project::Topology& ids);

/// @brief The clip places @p song's runtime lists make: each listed clip in its list's order, on its output's track.
///        Unnoted. The firmware reads the places it keeps; this is the runtime's side for the specs and the
///        edit-undo-redo driver to compare them with.
[[nodiscard]] project::ClipPlaces read_clip_places(::Song& song);

/// @brief Refreshes @p song's topology records from its runtime: each listed track's device (its kind, and a kit's
///        rows: the record's, else the kit's own), the track of each clip the records hold (its output's), and each
///        instance's id. Which tracks exist, and their order, are the records' own (the output list follows them,
///        model::reconcile_tracks): nothing here adds, drops or moves a track. The clip lists are the records' and
///        stay.
/// @param song The song whose runtime is read and whose records are refreshed.
void refresh_topology(::Song& song);

/// @brief [interaction] A song's read built its output list from its file: its records' tracks are taken from that
///        list once, in its order, unnoted (no history holds a read), and the list noted as the one they name.
/// @param song The song read.
void seed_tracks_from_list(::Song& song);

/// @return The track @p output starts with when it joins @p song's records: its id and device, a kit's rows its own.
[[nodiscard]] project::Track track_of(::Output& output);

/// @brief [task] [audio] Notes that a list the topology mirrors has changed. Safe from either tier.
inline void mark_topology_dirty(std::source_location where = std::source_location::current()) noexcept {
	model::note_topology_change(where);
}

/// @brief [task] At a publish point: refreshes @p song's topology when a change was noted since the last refresh, then
///        publishes it when the published snapshot is older than the records or was withdrawn. A step that fails is
///        tried again at the next publish point. A song that is not the current one is refreshed every time, and
///        never published.
/// @param song The song to refresh.
void refresh_topology_if_dirty(::Song& song);

/// @brief [interaction] At the end of a write to the current song's lists (RecordOperation): refreshes the records
///        and rebases the lanes when a change was noted, and holds the snapshot for the pass's batch, which the render
///        takes whole; readers off the render read it at once.
/// @param song The current song.
void stage_topology_at_operation_end(::Song& song);

/// @brief [interaction] Before a swap makes @p song current: refreshes its records and publishes its snapshot and
///        table into the incoming slots, so the render reads them from the swap's first block on.
/// @param song The song a swap is about to make current.
/// @return Whether both were published; on no room the swap's song has no snapshot until the next publish point.
bool publish_incoming(::Song& song) noexcept;

/// @brief [task] refresh_topology_if_dirty for the current song, if there is one.
void refresh_topology_if_dirty();

} // namespace deluge::bridge
