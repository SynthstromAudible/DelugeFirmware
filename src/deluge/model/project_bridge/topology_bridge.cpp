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

#include "model/project_bridge/topology_bridge.h"

#include "libdeluge/system.h"
#include "model/clip/clip.h"
#include "model/clip/clip_instance.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/instance_table.h"
#include "model/topology/topology_publication.h"
#include "project/topology/topology.h"

#include <optional>

namespace deluge::bridge {
namespace {

using project::ClipId;
using project::Device;
using project::DeviceKind;
using project::Instance;
using project::Kit;
using project::KitRow;
using project::KitRowId;
using project::Topology;
using project::TopologyClip;
using project::Track;
using project::TrackId;

/// The generation of noted changes the current song's records were last refreshed from; empty before the first
/// refresh and after a publish found the records stale, so the next publish point reads the runtime again.
std::optional<uint32_t> refreshed_generation;

[[nodiscard]] DeviceKind device_kind(OutputType type) {
	switch (type) {
	case OutputType::KIT:
		return DeviceKind::KIT;
	case OutputType::MIDI_OUT:
		return DeviceKind::MIDI_OUT;
	case OutputType::CV:
		return DeviceKind::CV_OUT;
	case OutputType::AUDIO:
		return DeviceKind::CLIP_PLAYER;
	case OutputType::SYNTH:
	case OutputType::NONE:
		break;
	}
	return DeviceKind::SYNTH;
}

[[nodiscard]] Kit kit_rows(const ::Kit& kit) {
	Kit rows;
	for (const Drum* drum = kit.firstDrum; drum != nullptr; drum = drum->next) {
		if (const std::optional<uint32_t> id = drum->id()) {
			rows.rows.push_back(KitRow{.id = KitRowId{*id}});
		}
	}
	return rows;
}

[[nodiscard]] Device device_of(Output& output) {
	Device device{.kind = device_kind(output.type)};
	if (output.type == OutputType::KIT) {
		device.kit = kit_rows(static_cast<const ::Kit&>(output));
	}
	return device;
}

/// The output's instances, each keeping the id it carries or given a new one by @p ids.
void read_instances(Output& output, Track& track, Topology& ids) {
	for (ClipInstance& instance : output.clipInstances) {
		if (!instance.id) {
			instance.id = ids.mint_instance();
		}
		track.instances.push_back(Instance{
		    .id = *instance.id,
		    .clip = ClipId{instance.clip != nullptr ? instance.clip->id() : 0},
		    .pos = instance.pos,
		    .length = instance.length,
		});
	}
}

void read_clips(const ClipArray& clips, project::model_vector<ClipId>& order, Topology& topology) {
	for (size_t i = 0; i < clips.size(); ++i) {
		const Clip* clip = clips[i];
		const ClipId id{clip->id()};
		order.push_back(id);
		const std::optional<uint32_t> output = clip->output != nullptr ? clip->output->id() : std::nullopt;
		topology.clips.insert_or_assign(id, TopologyClip{.id = id, .track = TrackId{output.value_or(0)}});
	}
}

} // namespace

Topology read_topology(::Song& song, Topology& ids) {
	Topology read;
	// The render edits these lists itself (launches, arrangement recording): it waits until they are read
	AudioExcludedSection section;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		const std::optional<uint32_t> id = output->id();
		if (!id) {
			continue;
		}
		Track& track = read.tracks.emplace_back(Track{.id = TrackId{*id}, .device = device_of(*output)});
		read_instances(*output, track, ids);
	}
	read_clips(song.live.clips.session_clips, read.session_clips, read);
	read_clips(song.live.clips.arrangement_only_clips, read.arrangement_only_clips, read);
	return read;
}

void refresh_topology(::Song& song) {
	Topology& records = song.project.topology;
	records.assign_lists(read_topology(song, records));
}

void refresh_topology_if_dirty(::Song& song) {
	if (&song != currentSong) {
		refresh_topology(song);
		return;
	}
	const uint32_t generation = model::topology_generation();
	if (refreshed_generation != generation) {
		refresh_topology(song); // on a failure nothing below runs: the change stays unrefreshed for the next try
		refreshed_generation = generation;
		// Every instance write republished it; this brings in the outputs the list gained or lost, and the ids the
		// refresh minted
		model::publish_instances(song);
	}
	else if (model::instances_table_of(song) == nullptr) {
		model::publish_instances(song); // a song with no table yet (a load, a new song)
	}
	if (model::published_topology() == nullptr || model::published_generation() != *refreshed_generation) {
		if (!model::publish_topology(song, *refreshed_generation)) {
			refreshed_generation.reset(); // the records name an object that is gone: read the runtime again
		}
	}
}

void refresh_topology_if_dirty() {
	if (currentSong != nullptr) {
		refresh_topology_if_dirty(*currentSong);
	}
}

} // namespace deluge::bridge
