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

#include "project/topology/topology.h"

#include <cstdint>
#include <optional>
#include <vector>

class Clip;
class Drum;
class Output;
class Song;

namespace deluge::model {

/// @brief One arrangement instance as the render would walk it.
struct InstanceView {
	project::InstanceId id{};
	Clip* clip{nullptr};
	int32_t pos{0};
	int32_t length{0};
	bool operator==(const InstanceView&) const = default;
};

/// @brief One track as the render would walk it: its runtime output, its kit rows' drums, its instances.
struct TrackView {
	project::TrackId id{};
	Output* runtime{nullptr};
	std::vector<Drum*> rows;
	std::vector<InstanceView> instances;
	bool operator==(const TrackView&) const = default;
};

/// @brief The song's topology as the render would walk it. Immutable once built.
struct TopologySnapshot {
	std::vector<TrackView> tracks;
	std::vector<Clip*> session_clips;
	std::vector<Clip*> arrangement_only_clips;
	bool operator==(const TopologySnapshot&) const = default;
};

/// @brief The snapshot @p topology makes of @p song: every id resolved to the runtime object that holds it.
/// @param topology The records to resolve.
/// @param song     The song whose runtime objects hold the ids.
/// @return The snapshot, or nullopt when a recorded id names no runtime object (the records are stale).
[[nodiscard]] std::optional<TopologySnapshot> build_topology_snapshot(const project::Topology& topology, ::Song& song);

} // namespace deluge::model
