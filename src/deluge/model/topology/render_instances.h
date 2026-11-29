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

#include "model/output.h"
#include "model/topology/instance_list.h"
#include "model/topology/render_walk.h"
#include "model/topology/topology_publication.h"

#include <concepts>
#include <cstdint>
#include <functional>

namespace deluge::model {

#ifdef DELUGE_HOST
/// How the render's instance reads went.
struct InstanceReadCounts {
	uint32_t snapshot;        ///< Reads that took a snapshot track.
	uint32_t render_snapshot; ///< Of those, the ones the render tier made.
	uint32_t lists;           ///< Reads that took an output's list.
	uint32_t mismatches;      ///< Snapshot reads whose instances were not the output's list's.
};

/// @brief [audio] [interaction] Counts one read, comparing a snapshot read with @p output's list (clip, position and
///        length: a list instance may not have its id yet).
/// @param output The output read.
/// @param list   What the read gave.
void note_instance_read(const Output& output, const InstanceList& list) noexcept;

/// @return The reads counted so far.
[[nodiscard]] InstanceReadCounts instance_read_counts() noexcept;
#endif

/// @brief [audio] [interaction] @p output's instances: the current snapshot's track for it, else its list.
/// @param song   The song @p output is in.
/// @param output The output whose instances to read.
/// @return The list.
[[nodiscard]] InstanceList instances_of(const ::Song& song, const Output& output);

/// @brief [audio] [interaction] Visits @p song's outputs in order with their instances: all from the published
///        snapshot when render_topology() allows it, else all from the lists. The choice is made once, when the walk
///        starts. The visitor must not change the song's lists: a snapshot walk would not see the change. Host builds
///        count the walk with for_each_output's (render_walk_counts()), a change noted during a snapshot walk included.
/// @param song  The song whose outputs to visit.
/// @param visit Called with each output and its instances.
template <class Visit>
requires std::invocable<Visit&, Output&, InstanceList>
void for_each_track(const ::Song& song, Visit&& visit) {
	if (const TopologySnapshot* snapshot = render_topology(song)) {
#ifdef DELUGE_HOST
		const uint32_t generation = topology_generation();
#endif
		for (const TrackView& track : snapshot->tracks) {
			const InstanceList list{std::span<const InstanceView>{track.instances}};
#ifdef DELUGE_HOST
			note_instance_read(*track.runtime, list);
#endif
			std::invoke(visit, *track.runtime, list);
		}
#ifdef DELUGE_HOST
		note_render_walk(true, topology_generation() != generation); // a change noted mid-walk is counted and fails
#endif
		return;
	}
	for (Output *output = first_output(song), *next; output != nullptr; output = next) {
		next = output->next; // read before the visit, beside the fields the visitor reads first
		const InstanceList list{output->clipInstances};
#ifdef DELUGE_HOST
		note_instance_read(*output, list);
#endif
		std::invoke(visit, *output, list);
	}
#ifdef DELUGE_HOST
	note_render_walk(false, false);
#endif
}

} // namespace deluge::model
