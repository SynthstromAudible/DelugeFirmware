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

#include "model/clip/clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "project/song.h"
#include "project/topology/topology.h"

#include <algorithm>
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
	// Every clip either list holds, by id, so each instance's clip is found once per publish
	std::vector<std::pair<uint32_t, Clip*>> clips;
	clips.reserve(song.live.clips.session_clips.size() + song.live.clips.arrangement_only_clips.size());
	for (const ClipArray* list : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (Clip* clip : *list) {
			clips.emplace_back(clip->id(), clip);
		}
	}
	std::ranges::sort(clips, {}, &std::pair<uint32_t, Clip*>::first);
	const auto clip_for = [&](project::ClipId id) -> Clip* {
		const auto at = std::ranges::lower_bound(clips, std::to_underlying(id), {}, &std::pair<uint32_t, Clip*>::first);
		return at != clips.end() && at->first == std::to_underlying(id) ? at->second : nullptr;
	};

	auto table = std::make_unique<InstanceTable>();
	table->song = &song;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		const project::TrackId id{output->id().value_or(0)};
		TrackInstances& track = table->tracks.emplace_back(TrackInstances{.id = id, .runtime = output});
		const project::Track* record = output->id() ? song.project.topology.track(id) : nullptr;
		if (record == nullptr) {
			continue; // an output the records do not hold yet holds no instance
		}
		track.views.reserve(record->instances.size());
		for (const project::Instance& instance : record->instances) {
			track.views.push_back(
			    InstanceView{.id = instance.id,
			                 .clip = std::to_underlying(instance.clip) != 0 ? clip_for(instance.clip) : nullptr,
			                 .pos = instance.pos,
			                 .length = instance.length});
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
	// The table is the current song's: a write to a song not yet current (a load) publishes nothing
	if (g_depth.fetch_sub(1, std::memory_order_relaxed) == 1 && song_ != nullptr && song_ == currentSong) {
		publish_instances(*song_);
	}
}

#ifdef DELUGE_HOST
bool instance_table_agrees(const ::Song& song) noexcept {
	const InstanceTable* table = instances_table_of(song);
	if (table == nullptr) {
		return true;
	}
	// Each output's track against its records; an output the table has no track for must hold none
	for (const Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		const project::Track* record =
		    output->id() ? song.project.topology.track(project::TrackId{*output->id()}) : nullptr;
		const std::size_t held = record != nullptr ? record->instances.size() : 0;
		const TrackInstances* track = table->find(*output);
		if (track == nullptr) {
			if (held != 0) {
				return false;
			}
			continue;
		}
		if (track->views.size() != held) {
			return false;
		}
		for (size_t i = 0; i < held; i++) {
			const InstanceView& view = track->views[i];
			const project::Instance& instance = record->instances[i];
			const uint32_t clip = view.clip != nullptr ? view.clip->id() : 0;
			if (view.id != instance.id || clip != std::to_underlying(instance.clip) || view.pos != instance.pos
			    || view.length != instance.length) {
				return false;
			}
		}
	}
	return true;
}

void check_instance_shadow(const ::Song& song) noexcept {
	if (instances_table_of(song) == nullptr || g_depth.load(std::memory_order_relaxed) != 0) {
		return;
	}
	(instance_table_agrees(song) ? g_agreed : g_mismatches).fetch_add(1, std::memory_order_relaxed);
}

InstanceShadowCounts instance_shadow_counts() noexcept {
	return {.agreed = g_agreed.load(std::memory_order_relaxed),
	        .mismatches = g_mismatches.load(std::memory_order_relaxed),
	        .publishes = g_publishes.load(std::memory_order_relaxed)};
}
#endif

} // namespace deluge::model

#ifdef DELUGE_HOST
/// @brief [task] Checks whose published instance table differed from the instances, for the golden harness's exit
/// check.
extern "C" uint32_t deluge_instance_table_mismatches(void) {
	return deluge::model::instance_shadow_counts().mismatches;
}
#endif
