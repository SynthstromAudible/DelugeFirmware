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
#include "model/topology/instance_table.h"

#include "model/output.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"

#include <atomic>
#include <memory>
#include <utility>

namespace deluge::model {
namespace {

/// The slot owns its table: mutable here so it can be destroyed, handed out const.
std::atomic<InstanceTable*> g_published{nullptr};
/// [interaction] How deep the InstanceOperations open now are; the host shadow skips a check that lands inside one.
std::atomic<uint32_t> g_depth{0};

#ifdef DELUGE_HOST
std::atomic<uint32_t> g_agreed{0};
std::atomic<uint32_t> g_mismatches{0};
std::atomic<uint32_t> g_publishes{0};
#endif

void destroy_table(void* table) {
	delete static_cast<InstanceTable*>(table);
}

/// Puts @p next in the slot and retires what it held.
void swap_in(std::unique_ptr<InstanceTable> next) {
	AudioEngine::reserveRetirements(1);
	if (InstanceTable* old = g_published.exchange(next.release(), std::memory_order_acq_rel); old != nullptr) {
		AudioEngine::retireMemory(old, &destroy_table);
	}
}

} // namespace

const TrackInstances* InstanceTable::find(const Output& output) const noexcept {
	for (const TrackInstances& track : tracks) {
		if (track.runtime == &output) {
			return &track;
		}
	}
	return nullptr;
}

std::span<const InstanceView> InstanceTable::of(const Output& output) const noexcept {
	const TrackInstances* track = find(output);
	return track != nullptr ? std::span<const InstanceView>{track->views} : std::span<const InstanceView>{};
}

void publish_instances(::Song& song) {
	auto table = std::make_unique<InstanceTable>();
	table->song = &song;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		TrackInstances& track = table->tracks.emplace_back(
		    TrackInstances{.id = project::TrackId{output->id().value_or(0)}, .runtime = output});
		track.views.reserve(output->clipInstances.size());
		for (const ClipInstance& instance : output->clipInstances) {
			track.views.push_back(view_of(instance));
		}
	}
	AudioExcludedSection section; // the render reads the slot: swap it with the render held off
	swap_in(std::move(table));
#ifdef DELUGE_HOST
	g_publishes.fetch_add(1, std::memory_order_relaxed);
#endif
}

void clear_published_instances() {
	AudioExcludedSection section;
	swap_in(nullptr);
}

const InstanceTable* published_instances() noexcept {
	return g_published.load(std::memory_order_acquire);
}

const InstanceTable* instances_table_of(const ::Song& song) noexcept {
	const InstanceTable* table = published_instances();
	return table != nullptr && table->song == &song ? table : nullptr;
}

InstanceOperation::InstanceOperation(::Song& song) : InstanceOperation{&song} {
}

InstanceOperation::InstanceOperation(::Song* song) : song_{song} {
	g_depth.fetch_add(1, std::memory_order_relaxed);
}

InstanceOperation::~InstanceOperation() {
	if (g_depth.fetch_sub(1, std::memory_order_relaxed) == 1 && song_ != nullptr) {
		publish_instances(*song_);
	}
}

#ifdef DELUGE_HOST
void check_instance_shadow(const ::Song& song) noexcept {
	const InstanceTable* table = instances_table_of(song);
	if (table == nullptr || g_depth.load(std::memory_order_relaxed) != 0) {
		return;
	}
	// Each output against its track; an output that joined the list since the publish must have no instances yet
	bool same = true;
	for (const Output* output = song.live.media.first_output; same && output != nullptr; output = output->next) {
		const TrackInstances* track = table->find(*output);
		if (track == nullptr) {
			same = output->clipInstances.empty();
			continue;
		}
		same = track->views.size() == output->clipInstances.size();
		for (size_t i = 0; same && i < track->views.size(); i++) {
			const InstanceView& view = track->views[i];
			const ClipInstance& held = output->clipInstances[static_cast<int32_t>(i)];
			same = view.clip == held.clip && view.pos == held.pos && view.length == held.length;
		}
	}
	(same ? g_agreed : g_mismatches).fetch_add(1, std::memory_order_relaxed);
}

InstanceShadowCounts instance_shadow_counts() noexcept {
	return {.agreed = g_agreed.load(std::memory_order_relaxed),
	        .mismatches = g_mismatches.load(std::memory_order_relaxed),
	        .publishes = g_publishes.load(std::memory_order_relaxed)};
}
#endif

} // namespace deluge::model
