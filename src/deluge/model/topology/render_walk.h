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

#include "memory/heaps.h"
#include "model/output.h"
#include "model/topology/topology_generation.h"
#include "model/topology/topology_publication.h"
#include "model/topology/topology_snapshot.h"

#include <concepts>
#include <cstdint>
#include <functional>

namespace deluge::model {

#ifdef DELUGE_HOST
/// How the render's walks over the outputs went.
struct RenderWalkCounts {
	uint32_t snapshot;         ///< Walks that took the published snapshot.
	uint32_t missing;          ///< Walks that found no published snapshot of their song, and visited nothing.
	uint32_t changed_mid_walk; ///< Snapshot walks during which a change to the lists was noted.
};

/// @brief [audio] [interaction] Counts one walk: for for_each_output() and for_each_track() only.
/// @param snapshot Whether it found the song's snapshot.
/// @param changed  Whether a change to the lists was noted while it ran.
void note_render_walk(bool snapshot, bool changed) noexcept;

/// @brief [audio] [interaction] The walks counted so far.
/// @return The counts.
[[nodiscard]] RenderWalkCounts render_walk_counts() noexcept;

/// @brief [interaction] Takes back one changed_mid_walk a test caused on purpose, leaving any other counted.
void discount_deliberate_changed_walk() noexcept;

#endif

/// @brief [interaction] The first output of @p song's lists, which the interaction tier owns.
/// @param song The song.
/// @return The output, or nullptr when the song has none.
[[nodiscard]] Output* first_listed_output(const ::Song& song) noexcept;

/// @brief [audio] [interaction] Visits @p song's outputs in order: its published snapshot's tracks. With none (a song
///        not yet published, a retire with no spare, a swap whose publish failed) the render visits nothing, which host
///        builds count as missing, and the interaction tier, which owns the lists, walks them.
///
/// The visitor must not change the song's lists: the walk would not see the change. Host builds count a change noted
/// during a walk, and the harness fails on one.
/// @param song  The song whose outputs to visit.
/// @param visit Called with each output.
template <class Visit>
requires std::invocable<Visit&, Output&>
void for_each_output(const ::Song& song, Visit&& visit) {
	if (const TopologySnapshot* snapshot = render_topology(song)) {
#ifdef DELUGE_HOST
		const uint32_t generation = topology_generation();
#endif
		for (const TrackView& track : snapshot->tracks) {
			std::invoke(visit, *track.runtime);
		}
#ifdef DELUGE_HOST
		note_render_walk(true, topology_generation() != generation);
#endif
		return;
	}
	if (!memory::onRenderTier()) {
		for (Output* output = first_listed_output(song); output != nullptr; output = output->next) {
			std::invoke(visit, *output);
		}
		return;
	}
#ifdef DELUGE_HOST
	note_render_walk(false, false);
#endif
}

} // namespace deluge::model
