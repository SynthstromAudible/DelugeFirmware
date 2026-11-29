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
#include "model/clip/clip_instance.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/output.h"
#include "model/song/song.h"

#include <unordered_map>
#include <utility>

namespace deluge::model {
namespace {

/// The song's runtime objects by id: outputs, drums and clips.
struct RuntimeIndex {
	std::unordered_map<uint32_t, Output*> outputs;
	std::unordered_map<uint32_t, Drum*> drums;
	std::unordered_map<uint32_t, Clip*> clips;
};

void index_clips(const ClipArray& clips, RuntimeIndex& index) {
	for (size_t i = 0; i < clips.size(); ++i) {
		index.clips.emplace(clips[i]->id(), clips[i]);
	}
}

[[nodiscard]] RuntimeIndex index_of(const project::Topology& topology, ::Song& song) {
	RuntimeIndex index;
	// Room for what the records name, made before the render is held off, so the walk below allocates nothing while
	// the records are current
	size_t rows = 0;
	for (const project::Track& track : topology.tracks) {
		rows += track.device.kit ? track.device.kit->rows.size() : 0;
	}
	index.outputs.reserve(topology.tracks.size());
	index.drums.reserve(rows);
	index.clips.reserve(topology.clips.size());
	// The render edits these lists itself (launches, arrangement recording): it waits until they are read
	AudioExcludedSection section;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (const std::optional<uint32_t> id = output->id()) {
			index.outputs.emplace(*id, output);
		}
		if (output->type == OutputType::KIT) {
			for (Drum* drum = static_cast<::Kit*>(output)->firstDrum; drum != nullptr; drum = drum->next) {
				if (const std::optional<uint32_t> id = drum->id()) {
					index.drums.emplace(*id, drum);
				}
			}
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

[[nodiscard]] std::optional<std::vector<Clip*>> resolve_clips(const project::model_vector<project::ClipId>& ids,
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
	TrackView view{.id = track.id, .runtime = output};
	if (track.device.kit) {
		view.rows.reserve(track.device.kit->rows.size());
		for (const project::KitRow& row : track.device.kit->rows) {
			Drum* drum = lookup(index.drums, std::to_underlying(row.id));
			if (drum == nullptr) {
				return std::nullopt;
			}
			view.rows.push_back(drum);
		}
	}
	view.instances.reserve(track.instances.size());
	for (const project::Instance& instance : track.instances) {
		Clip* clip = nullptr;
		if (std::to_underlying(instance.clip) != 0) {
			clip = lookup(index.clips, std::to_underlying(instance.clip));
			if (clip == nullptr) {
				return std::nullopt;
			}
		}
		view.instances.push_back(
		    InstanceView{.id = instance.id, .clip = clip, .pos = instance.pos, .length = instance.length});
	}
	return view;
}

/// Whether @p snapshot holds exactly the outputs on @p song's list, in its order, and exactly each kit's drums, in
/// theirs: the same objects, not only as many (two outputs on one id resolve to one).
[[nodiscard]] bool holds_every_object(const TopologySnapshot& snapshot, const ::Song& song) {
	const Output* output = song.live.media.first_output;
	for (const TrackView& track : snapshot.tracks) {
		if (output == nullptr || track.runtime != output) {
			return false;
		}
		if (output->type == OutputType::KIT) {
			const Drum* drum = static_cast<const ::Kit*>(output)->firstDrum;
			for (const Drum* row : track.rows) {
				if (drum == nullptr || row != drum) {
					return false;
				}
				drum = drum->next;
			}
			if (drum != nullptr) {
				return false;
			}
		}
		output = output->next;
	}
	return output == nullptr;
}

} // namespace

std::optional<TopologySnapshot> build_topology_snapshot(const project::Topology& topology, ::Song& song) {
	const RuntimeIndex index = index_of(topology, song);
	TopologySnapshot snapshot;
	snapshot.tracks.reserve(topology.tracks.size());
	for (const project::Track& track : topology.tracks) {
		std::optional<TrackView> view = resolve_track(track, index);
		if (!view) {
			return std::nullopt;
		}
		snapshot.tracks.push_back(std::move(*view));
	}
	std::optional<std::vector<Clip*>> session = resolve_clips(topology.session_clips, index);
	std::optional<std::vector<Clip*>> arrangement_only = resolve_clips(topology.arrangement_only_clips, index);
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
