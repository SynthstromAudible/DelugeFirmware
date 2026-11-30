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

#include "model/topology/topology_publication.h"

#include "model/song/song.h"
#include "model/topology/instance_table.h"
#include "model/topology/render_walk.h"
#include "model/topology/revert_probe.h"
#include "model/topology/topology_generation.h"
#include "processing/engines/audio_engine.h"

#include <atomic>
#include <memory>
#include <optional>
#include <utility>

#ifdef DELUGE_HOST
#include "model/clip/clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/output.h"

#include <algorithm>
#endif

namespace deluge::model {
namespace {

/// The slot owns its snapshot: mutable here so it can be destroyed, handed out const.
std::atomic<TopologySnapshot*> published{nullptr};
std::atomic<uint32_t> published_gen{0};

void destroy_snapshot(void* snapshot) {
	delete static_cast<TopologySnapshot*>(snapshot);
}

/// Puts @p next in the slot and retires what it held.
void swap_in(std::unique_ptr<TopologySnapshot> next) {
	AudioEngine::reserveRetirements(1);
	if (TopologySnapshot* old = published.exchange(next.release(), std::memory_order_acq_rel); old != nullptr) {
		AudioEngine::retireMemory(old, &destroy_snapshot);
	}
}

} // namespace

bool publish_topology(::Song& song, uint32_t generation) {
#ifdef DELUGE_HOST
	revert_probe::note_publish();
#endif
	std::optional<TopologySnapshot> built = build_topology_snapshot(song.project.topology, song);
	if (!built) {
		return false;
	}
	swap_in(std::make_unique<TopologySnapshot>(std::move(*built)));
	// After the swap: a reader that sees this generation sees this snapshot or a newer one
	published_gen.store(generation, std::memory_order_release);
	return true;
}

void clear_published_topology() {
	swap_in(nullptr);
}

const TopologySnapshot* published_topology() noexcept {
	return published.load(std::memory_order_acquire);
}

uint32_t published_generation() noexcept {
	return published_gen.load(std::memory_order_acquire);
}

Output* first_output(const ::Song& song) noexcept {
	return song.live.media.first_output;
}

const TopologySnapshot* render_topology(const ::Song& song) noexcept {
	// The generations before the snapshot: a snapshot loaded after them is the one they describe, or newer
	const uint32_t noted = topology_generation();
	const uint32_t published = published_generation();
	if (published != noted) {
		return nullptr; // a noted change is not published yet: the lists hold it
	}
	const TopologySnapshot* snapshot = published_topology();
	return snapshot != nullptr && snapshot->song == &song && snapshot->complete ? snapshot : nullptr;
}

#ifdef DELUGE_HOST
namespace {

std::atomic<uint32_t> agreed{0};
std::atomic<uint32_t> mismatches{0};
std::atomic<uint32_t> stale_blocks{0};
std::atomic<uint32_t> stale_run{0};
std::atomic<uint32_t> longest_stale_run{0};

[[nodiscard]] bool clips_agree(const ClipArray& clips, const std::vector<Clip*>& snapshot) {
	return std::ranges::equal(clips, snapshot);
}

[[nodiscard]] bool track_agrees(const Output& output, const TrackView& view) {
	if (&output != view.runtime) {
		return false;
	}
	size_t row = 0;
	if (output.type == OutputType::KIT) {
		for (const Drum* drum = static_cast<const ::Kit&>(output).firstDrum; drum != nullptr; drum = drum->next) {
			if (!drum->id()) {
				continue;
			}
			if (row >= view.rows.size() || view.rows[row] != drum) {
				return false;
			}
			++row;
		}
	}
	return row == view.rows.size();
}

[[nodiscard]] bool snapshot_agrees(const ::Song& song, const TopologySnapshot& snapshot) {
	size_t track = 0;
	for (const Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (!output->id()) {
			continue;
		}
		if (track >= snapshot.tracks.size() || !track_agrees(*output, snapshot.tracks[track])) {
			return false;
		}
		++track;
	}
	return track == snapshot.tracks.size() && clips_agree(song.live.clips.session_clips, snapshot.session_clips)
	       && clips_agree(song.live.clips.arrangement_only_clips, snapshot.arrangement_only_clips);
}

} // namespace

void check_topology_shadow(const ::Song& song) noexcept {
	// The generations before the snapshot: a snapshot loaded after them is the one they describe, or newer
	const bool current = published_generation() == topology_generation();
	const TopologySnapshot* snapshot = published_topology();
	if (snapshot != nullptr && snapshot_agrees(song, *snapshot)) {
		agreed.fetch_add(1, std::memory_order_relaxed);
		stale_run.store(0, std::memory_order_relaxed);
		return;
	}
	if (snapshot != nullptr && current) {
		mismatches.fetch_add(1, std::memory_order_relaxed);
		stale_run.store(0, std::memory_order_relaxed);
		return;
	}
	stale_blocks.fetch_add(1, std::memory_order_relaxed);
	const uint32_t run = stale_run.fetch_add(1, std::memory_order_relaxed) + 1;
	longest_stale_run.store(std::max(run, longest_stale_run.load(std::memory_order_relaxed)),
	                        std::memory_order_relaxed);
}

TopologyShadowCounts topology_shadow_counts() noexcept {
	return {
	    .agreed = agreed.load(std::memory_order_relaxed),
	    .mismatches = mismatches.load(std::memory_order_relaxed),
	    .stale = stale_blocks.load(std::memory_order_relaxed),
	    .longest_stale_run = longest_stale_run.load(std::memory_order_relaxed),
	};
}

namespace {
std::atomic<uint32_t> retired_while_named{0};

[[nodiscard]] bool names(const TopologySnapshot& snapshot, const void* object) {
	const auto is = [object](const void* pointer) { return pointer == object; };
	for (const TrackView& track : snapshot.tracks) {
		if (is(track.runtime) || std::ranges::any_of(track.rows, is)) {
			return true;
		}
	}
	return std::ranges::any_of(snapshot.session_clips, is) || std::ranges::any_of(snapshot.arrangement_only_clips, is);
}
} // namespace

namespace {
/// Whether the published instance table names @p object.
[[nodiscard]] bool instances_name(const void* object) {
	const InstanceTable* table = published_instances();
	if (table == nullptr) {
		return false;
	}
	return std::ranges::any_of(table->tracks, [&](const TrackInstances& track) {
		return track.runtime == object
		       || std::ranges::any_of(track.views, [&](const InstanceView& view) { return view.clip == object; });
	});
}
} // namespace

void check_retired_unnamed(const void* object) noexcept {
	const TopologySnapshot* snapshot = published_topology();
	if ((snapshot != nullptr && names(*snapshot, object)) || instances_name(object)) {
		retired_while_named.fetch_add(1, std::memory_order_relaxed);
	}
}

uint32_t topology_retired_while_named() noexcept {
	return retired_while_named.load(std::memory_order_relaxed);
}

} // namespace deluge::model

/// @brief [task] Retires seen while the published topology snapshot still named the object, for the golden harness's
///        exit check.
extern "C" uint32_t deluge_topology_retired_while_named(void) {
	return deluge::model::topology_retired_while_named();
}

namespace deluge::model {
namespace {
std::atomic<uint32_t> walks_snapshot{0};
std::atomic<uint32_t> walks_lists{0};
std::atomic<uint32_t> walks_changed{0};
} // namespace

void note_render_walk(bool snapshot, bool changed) noexcept {
	(snapshot ? walks_snapshot : walks_lists).fetch_add(1, std::memory_order_relaxed);
	if (changed) {
		walks_changed.fetch_add(1, std::memory_order_relaxed);
	}
}

RenderWalkCounts render_walk_counts() noexcept {
	return {
	    .snapshot = walks_snapshot.load(std::memory_order_relaxed),
	    .lists = walks_lists.load(std::memory_order_relaxed),
	    .changed_mid_walk = walks_changed.load(std::memory_order_relaxed),
	};
}

void discount_deliberate_changed_walk() noexcept {
	walks_changed.fetch_sub(1, std::memory_order_relaxed);
}

} // namespace deluge::model

/// @brief [task] Snapshot walks during which a change to the lists was noted, for the golden harness's exit check.
extern "C" uint32_t deluge_render_walks_changed(void) {
	return deluge::model::render_walk_counts().changed_mid_walk;
}

/// @brief [task] Blocks whose topology snapshot differed from the render's lists with nothing unpublished, for the
///        golden harness's exit check.
extern "C" uint32_t deluge_topology_mismatches(void) {
	return deluge::model::topology_shadow_counts().mismatches;
}
#else
} // namespace deluge::model
#endif
