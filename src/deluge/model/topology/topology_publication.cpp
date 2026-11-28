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

#include "model/clip/clip.h"
#include "model/clip/clip_instance.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/output.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"

#include <atomic>
#include <memory>
#include <optional>
#include <utility>

namespace deluge::model {
namespace {

std::atomic<TopologySnapshot*> published{nullptr};

void destroy_snapshot(void* snapshot) {
	delete static_cast<TopologySnapshot*>(snapshot);
}

/// Puts @p next in the slot and retires what it held.
void swap_in(TopologySnapshot* next) {
	AudioEngine::reserveRetirements(1);
	if (TopologySnapshot* old = published.exchange(next, std::memory_order_acq_rel); old != nullptr) {
		AudioEngine::retireMemory(old, &destroy_snapshot);
	}
}

} // namespace

bool publish_topology(::Song& song) {
	std::optional<TopologySnapshot> built = build_topology_snapshot(song.project.topology, song);
	if (!built) {
		return false;
	}
	auto next = std::make_unique<TopologySnapshot>(std::move(*built));
	swap_in(next.get());
	(void)next.release(); // the slot owns it now
	return true;
}

void clear_published_topology() {
	swap_in(nullptr);
}

const TopologySnapshot* published_topology() noexcept {
	return published.load(std::memory_order_acquire);
}

namespace {

std::atomic<uint32_t> mismatches{0};
std::atomic<uint32_t> stale_blocks{0};

[[nodiscard]] bool clips_agree(const ClipArray& clips, const std::vector<Clip*>& snapshot) {
	if (clips.size() != snapshot.size()) {
		return false;
	}
	for (size_t i = 0; i < clips.size(); ++i) {
		if (clips[i] != snapshot[i]) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool track_agrees(Output& output, const TrackView& view) {
	if (&output != view.runtime) {
		return false;
	}
	size_t row = 0;
	if (output.type == OutputType::KIT) {
		for (Drum* drum = static_cast<::Kit&>(output).firstDrum; drum != nullptr; drum = drum->next) {
			if (!drum->id()) {
				continue;
			}
			if (row >= view.rows.size() || view.rows[row] != drum) {
				return false;
			}
			++row;
		}
	}
	if (row != view.rows.size() || output.clipInstances.size() != view.instances.size()) {
		return false;
	}
	size_t i = 0;
	for (const ClipInstance& instance : output.clipInstances) {
		const InstanceView& seen = view.instances[i++];
		if (instance.clip != seen.clip || instance.pos != seen.pos || instance.length != seen.length) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool snapshot_agrees(const ::Song& song, const TopologySnapshot& snapshot) {
	size_t track = 0;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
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
	const TopologySnapshot* snapshot = published_topology();
	if (snapshot != nullptr && snapshot_agrees(song, *snapshot)) {
		return;
	}
	if (bridge::topology_publication_current()) {
		mismatches.fetch_add(1, std::memory_order_relaxed);
	}
	else {
		stale_blocks.fetch_add(1, std::memory_order_relaxed);
	}
}

uint32_t topology_mismatches() noexcept {
	return mismatches.load(std::memory_order_relaxed);
}

uint32_t topology_stale_blocks() noexcept {
	return stale_blocks.load(std::memory_order_relaxed);
}

} // namespace deluge::model

/// @brief [task] Blocks whose topology snapshot differed from the render's lists with nothing unpublished, for the
///        golden harness's exit check.
extern "C" uint32_t deluge_topology_mismatches(void) {
	return deluge::model::topology_mismatches();
}
