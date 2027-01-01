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

#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;
import deluge.project.clip_places;

class Clip;
class Drum;
class Output;
class Song;

namespace deluge::model {

/// @brief One arrangement instance as the render would walk it.
struct InstanceView {
	project::InstanceId id{}; ///< The instance's durable id.
	Clip* clip{nullptr};      ///< The clip it plays, or nullptr for an instance with none.
	int32_t pos{0};           ///< Where it starts in the arrangement, in ticks.
	int32_t length{0};        ///< How long it plays, in ticks.
	bool operator==(const InstanceView&) const = default;
};

/// @brief One track as the render would walk it: its runtime output. Its instances and a kit's rows are the track
///        table's (model/topology/track_table.h).
struct TrackView {
	project::TrackId id{};    ///< The track's id: its output's.
	Output* runtime{nullptr}; ///< The output that plays it.
	bool operator==(const TrackView&) const = default;
};

/// @brief The song's topology as the render would walk it. Immutable once built.
struct TopologySnapshot {
	std::vector<TrackView> tracks;             ///< The tracks in order.
	std::vector<Clip*> session_clips;          ///< The session's clips in order.
	std::vector<Clip*> arrangement_only_clips; ///< The clips only the arrangement plays.
	const ::Song* song{nullptr};               ///< The song whose runtime objects it names.
	/// Whether it holds exactly the outputs on the song's list and each kit's drums, the same objects in the same
	/// order: an object with no id has no record, and two on one id resolve to one, so a snapshot that is not would
	/// walk other objects than the lists.
	bool complete{false};
	bool operator==(const TopologySnapshot&) const = default;
};

/// @brief The snapshot @p topology and @p places make of @p song: every id resolved to the runtime object that holds
///        it.
/// @param topology The track records to resolve.
/// @param places   The clip places to resolve: the lists, in order.
/// @param song     The song whose runtime objects hold the ids.
/// @return The snapshot, or nullopt when a recorded id names no runtime object (the records are stale).
[[nodiscard]] std::optional<TopologySnapshot> build_topology_snapshot(const project::Topology& topology,
                                                                      const project::ClipPlaces& places, ::Song& song);

/// @brief The snapshot @p song's records make of it (its topology and clip places).
[[nodiscard]] std::optional<TopologySnapshot> build_topology_snapshot(::Song& song);

} // namespace deluge::model
