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
#include "model/topology/topology_generation.h"
#include "model/topology/topology_publication.h"
#include "model/topology/topology_snapshot.h"
#include "model/topology/track_table.h"
#include "project/topology/ids.h"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>

namespace deluge::model {

#ifdef DELUGE_HOST
/// How the instance reads went.
struct InstanceReadCounts {
	uint32_t snapshot;        ///< Reads that took the published track table.
	uint32_t render_snapshot; ///< Of those, the ones the render tier made.
	uint32_t lists;           ///< Reads that took an output's list (no table is the song's).
	uint32_t mismatches;      ///< Table reads whose instances were not the output's list's.
};

/// @brief [audio] [interaction] Counts one read, comparing a table read with @p output's records.
/// @param output The output read.
/// @param list   What the read gave.
void note_instance_read(const Output& output, const InstanceList& list) noexcept;

/// @return The reads counted so far.
[[nodiscard]] InstanceReadCounts instance_read_counts() noexcept;
#endif

/// @brief [audio] [interaction] The clip @p clip names in @p song: a ClipResolver for InstanceList.
/// @return The clip, or nullptr when neither of the song's clip lists holds it.
[[nodiscard]] Clip* clip_named(const ::Song& song, project::ClipId clip);

/// @brief [audio] [interaction] @p output's records, read as InstanceList reads them.
/// @return The list; empty for an output the records do not hold yet.
[[nodiscard]] InstanceList records_of(const ::Song& song, const Output& output);

/// @brief [audio] [interaction] @p output's instances: @p table's track for it, else (no table is the song's, or the
///        output joined the list since it was published) its records.
/// @param song   The song @p output is in.
/// @param table  The table, or nullptr.
/// @param output The output whose instances to read.
/// @param cursor Where the table's search starts (instances_in's walk keeps it across the outputs).
/// @return The list.
[[nodiscard]] inline InstanceList instances_in(const ::Song& song, const TrackTable* table, const Output& output,
                                               std::size_t& cursor) {
	const TrackEntry* track = table != nullptr ? table->find(output, cursor) : nullptr;
	const InstanceList list =
	    track != nullptr ? InstanceList{std::span<const InstanceView>{track->views}} : records_of(song, output);
#ifdef DELUGE_HOST
	note_instance_read(output, list);
#endif
	return list;
}

/// @brief [audio] [interaction] @p output's instances: the published track table's, which every instance write
///        republishes before the render resumes, else (no table is the song's) its records.
/// @param song   The song @p output is in.
/// @param output The output whose instances to read.
/// @return The list.
[[nodiscard]] InstanceList instances_of(const ::Song& song, const Output& output);

/// @brief [interaction] The instance @p id of @p output, as instances_of() reads it.
/// @return The instance, or nullopt when @p output has none with that id.
[[nodiscard]] std::optional<InstanceView> instance_view(const ::Song& song, const Output& output,
                                                        project::InstanceId id);

/// @brief [audio] [interaction] Visits @p song's outputs in order with their instances: the outputs from the published
///        snapshot when render_topology() allows it, else from the list; the instances from the published instance
///        table. Both choices are made once, when the walk starts. The visitor must not change the song's lists: a
///        snapshot walk would not see the change. Host builds count the walk with for_each_output's
///        (render_walk_counts()), a change noted during a snapshot walk included.
/// @param song  The song whose outputs to visit.
/// @param visit Called with each output and its instances.
template <class Visit>
requires std::invocable<Visit&, Output&, InstanceList>
void for_each_track(const ::Song& song, Visit&& visit) {
	const TrackTable* table = tracks_table_of(song);
	std::size_t cursor = 0;
	if (const TopologySnapshot* snapshot = render_topology(song)) {
#ifdef DELUGE_HOST
		const uint32_t generation = topology_generation();
#endif
		for (const TrackView& track : snapshot->tracks) {
			std::invoke(visit, *track.runtime, instances_in(song, table, *track.runtime, cursor));
		}
#ifdef DELUGE_HOST
		note_render_walk(true, topology_generation() != generation); // a change noted mid-walk is counted and fails
#endif
		return;
	}
	for (Output *output = first_output(song), *next; output != nullptr; output = next) {
		next = output->next; // read before the visit, beside the fields the visitor reads first
		std::invoke(visit, *output, instances_in(song, table, *output, cursor));
	}
#ifdef DELUGE_HOST
	note_render_walk(false, false);
#endif
}

} // namespace deluge::model
