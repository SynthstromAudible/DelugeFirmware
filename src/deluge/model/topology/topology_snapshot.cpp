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

#include "model/topology/topology_snapshot.h"

#include "libdeluge/system.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/drum/drum.h"
#include "model/output.h"
#include "model/song/song.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;

namespace deluge::model {
namespace {

/// The song's runtime objects by id: outputs and clips.
struct RuntimeIndex {
	std::unordered_map<uint32_t, Output*> outputs;
	std::unordered_map<uint32_t, Clip*> clips;
};

void index_clips(const ClipArray& clips, RuntimeIndex& index) {
	for (size_t i = 0; i < clips.size(); ++i) {
		index.clips.emplace(clips[i]->id(), clips[i]);
	}
}

[[nodiscard]] RuntimeIndex index_of(const project::Topology& topology, const project::ClipPlaces& places,
                                    ::Song& song) {
	RuntimeIndex index;
	// Room for what the records name, made before the render is held off, so the walk below allocates nothing while
	// the records are current
	index.outputs.reserve(topology.track_count());
	index.clips.reserve(places.size());
	// The render edits these lists itself (launches, arrangement recording): it waits until they are read
	AudioExcludedSection section;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (const std::optional<uint32_t> id = output->id()) {
			index.outputs.emplace(*id, output);
		}
	}
	index_clips(song.live.clips.session_clips, index);
	index_clips(song.live.clips.arrangement_only_clips, index);
	return index;
}

/// The object indexed under @p id, or nullptr.
template <class T>
[[nodiscard]] T* lookup(const std::unordered_map<uint32_t, T*>& map, uint32_t id) {
	const auto found = map.find(id);
	return found != map.end() ? found->second : nullptr;
}

[[nodiscard]] std::optional<std::vector<Clip*>> resolve_clips(std::span<const project::ClipId> ids,
                                                              const RuntimeIndex& index) {
	std::vector<Clip*> clips;
	clips.reserve(ids.size());
	for (const project::ClipId id : ids) {
		Clip* clip = lookup(index.clips, std::to_underlying(id));
		if (clip == nullptr) {
			return std::nullopt;
		}
		clips.push_back(clip);
	}
	return clips;
}

[[nodiscard]] std::optional<TrackView> resolve_track(const project::Track& track, const RuntimeIndex& index) {
	Output* output = lookup(index.outputs, std::to_underlying(track.id));
	if (output == nullptr) {
		return std::nullopt;
	}
	return TrackView{.id = track.id, .runtime = output};
}

/// Whether @p snapshot holds exactly the outputs on @p song's list, in its order: the same objects, not only as many
/// (two outputs on one id resolve to one).
[[nodiscard]] bool holds_every_object(const TopologySnapshot& snapshot, const ::Song& song) {
	const Output* output = song.live.media.first_output;
	for (const TrackView& track : snapshot.tracks) {
		if (output == nullptr || track.runtime != output) {
			return false;
		}
		output = output->next;
	}
	return output == nullptr;
}

} // namespace

std::optional<TopologySnapshot> build_topology_snapshot(::Song& song) {
	return build_topology_snapshot(song.project.topology, song.project.clip_places, song);
}

std::optional<TopologySnapshot> build_topology_snapshot(const project::Topology& topology,
                                                        const project::ClipPlaces& places, ::Song& song) {
	const RuntimeIndex index = index_of(topology, places, song);
	TopologySnapshot snapshot;
	snapshot.tracks.reserve(topology.track_count());
	for (const project::Track& track : topology.tracks()) {
		std::optional<TrackView> view = resolve_track(track, index);
		if (!view) {
			return std::nullopt;
		}
		snapshot.tracks.push_back(std::move(*view));
	}
	std::optional<std::vector<Clip*>> session = resolve_clips(places.session(), index);
	std::optional<std::vector<Clip*>> arrangement_only = resolve_clips(places.arrangement_only(), index);
	if (!session || !arrangement_only) {
		return std::nullopt;
	}
	snapshot.session_clips = std::move(*session);
	snapshot.arrangement_only_clips = std::move(*arrangement_only);
	snapshot.song = &song;
	snapshot.complete = holds_every_object(snapshot, song);
	return snapshot;
}

} // namespace deluge::model
