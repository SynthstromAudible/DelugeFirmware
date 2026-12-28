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
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/song/song.h"
#include "model/topology/instance_list.h"
#include "model/topology/topology_snapshot.h"
#include "model/topology/track_table.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;

namespace deluge::model {

Clip* clip_named(const ::Song& song, project::ClipId clip) {
	for (const ClipArray* list : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (Clip* held : *list) {
			if (held->id() == std::to_underlying(clip)) {
				return held;
			}
		}
	}
	return nullptr;
}

InstanceList records_of(const ::Song& song, const Output& output) {
	const project::Track* track = output.id() ? song.project.topology.track(project::TrackId{*output.id()}) : nullptr;
	return InstanceList{track != nullptr ? std::span<const project::Instance>{track->instances}
	                                     : std::span<const project::Instance>{},
	                    song, &clip_named};
}

#ifdef DELUGE_HOST
namespace {
std::atomic<uint32_t> g_missing_reads{0};
} // namespace
#endif

InstanceList untabled_instances(const ::Song& song, const Output& output) {
	if (memory::onRenderTier()) {
#ifdef DELUGE_HOST
		g_missing_reads.fetch_add(1, std::memory_order_relaxed);
#endif
		return InstanceList{std::span<const InstanceView>{}};
	}
	return records_of(song, output);
}

InstanceList instances_of(const ::Song& song, const Output& output) {
	std::size_t cursor = 0;
	return instances_in(song, tracks_table_of(song), output, cursor);
}

std::optional<InstanceView> instance_view(const ::Song& song, const Output& output, project::InstanceId id) {
	const InstanceList instances = instances_of(song, output);
	const std::optional<int32_t> at = instances.index_of(id);
	return at ? std::optional{instances[*at]} : std::nullopt;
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
	const bool render = memory::onRenderTier();
	if (render) {
		g_render_snapshot_reads.fetch_add(1, std::memory_order_relaxed);
	}
	// The table read off the render is the newest, which holds the records' instances; the render's is the one its
	// last batch carried, compared only when no newer one waits
	const TrackTable* table =
	    render ? published_tracks() : (currentSong != nullptr ? newest_tracks(*currentSong) : nullptr);
	if (table == nullptr || table->song == nullptr || (render && tracks_behind_newest())) {
		return;
	}
	const InstanceList lists = records_of(*table->song, output);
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
	        .mismatches = g_mismatches.load(std::memory_order_relaxed),
	        .missing = g_missing_reads.load(std::memory_order_relaxed)};
}
#endif

} // namespace deluge::model
