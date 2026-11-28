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

void publish_topology(::Song& song) {
	std::optional<TopologySnapshot> built = build_topology_snapshot(song.project.topology, song);
	if (!built) {
		return;
	}
	auto next = std::make_unique<TopologySnapshot>(std::move(*built));
	swap_in(next.get());
	(void)next.release(); // the slot owns it now
}

void clear_published_topology() {
	swap_in(nullptr);
}

const TopologySnapshot* published_topology() noexcept {
	return published.load(std::memory_order_acquire);
}

} // namespace deluge::model
