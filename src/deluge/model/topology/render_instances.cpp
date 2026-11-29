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
#include "model/topology/render_instances.h"

#include "memory/heaps.h"

#include <atomic>

namespace deluge::model {

InstanceList instances_of(const ::Song& song, const Output& output) {
	if (const TopologySnapshot* snapshot = render_topology(song)) {
		for (const TrackView& track : snapshot->tracks) {
			if (track.runtime == &output) {
				const InstanceList list{std::span<const InstanceView>{track.instances}};
#ifdef DELUGE_HOST
				note_instance_read(output, list);
#endif
				return list;
			}
		}
	}
	const InstanceList list{output.clipInstances};
#ifdef DELUGE_HOST
	note_instance_read(output, list);
#endif
	return list;
}

#ifdef DELUGE_HOST
namespace {
std::atomic<uint32_t> g_snapshot_reads{0};
std::atomic<uint32_t> g_render_snapshot_reads{0};
std::atomic<uint32_t> g_list_reads{0};
std::atomic<uint32_t> g_mismatches{0};
} // namespace

void note_instance_read(const Output& output, const InstanceList& list) noexcept {
	if (!list.from_snapshot()) {
		g_list_reads.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	g_snapshot_reads.fetch_add(1, std::memory_order_relaxed);
	if (memory::onRenderTier()) {
		g_render_snapshot_reads.fetch_add(1, std::memory_order_relaxed);
	}
	// The interaction tier edits the lists with the render held off, and a snapshot is taken only while it reflects
	// every noted edit, so the two hold the same instances here
	const InstanceList lists{output.clipInstances};
	bool same = lists.size() == list.size();
	for (int32_t i = 0; same && i < list.size(); i++) {
		const InstanceView read = list[i];
		const InstanceView held = lists[i];
		same = read.clip == held.clip && read.pos == held.pos && read.length == held.length;
	}
	if (!same) {
		g_mismatches.fetch_add(1, std::memory_order_relaxed);
	}
}

InstanceReadCounts instance_read_counts() noexcept {
	return {.snapshot = g_snapshot_reads.load(std::memory_order_relaxed),
	        .render_snapshot = g_render_snapshot_reads.load(std::memory_order_relaxed),
	        .lists = g_list_reads.load(std::memory_order_relaxed),
	        .mismatches = g_mismatches.load(std::memory_order_relaxed)};
}
#endif

} // namespace deluge::model
