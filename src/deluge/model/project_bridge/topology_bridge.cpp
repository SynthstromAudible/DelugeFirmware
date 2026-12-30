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
#include "definitions_cxx.hpp"
#include "model/clip/clip_array.h"
#include "model/edits/recording.h"
#include "model/edits/write_recorder.h"
#include "model/song/settings_publication.h"
#include "model/topology/topology_generation.h"
#include "project/lane_write_scope.h"

#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/clip/clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/output.h"
#include "model/project_bridge/param_build.h"
#include "model/song/song.h"
#include "model/song/track_reconciler.h"
#include "model/topology/topology_publication.h"
#include "model/topology/track_table.h"
#include "project/arrangement.h"
#include "project/capture_stores.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "project/unrecorded.h"

import std.compat;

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
using project::Track;
using project::TrackId;

/// The generation of noted changes the current song's records were last refreshed from; empty before the first
/// refresh and after a publish found the records stale, so the next publish point reads the runtime again.
std::optional<uint32_t> refreshed_generation;
/// The song publish_incoming() refreshed, and the generation it refreshed at: once a swap makes it current, the first
/// publish point takes that refresh as its own rather than refreshing again.
const ::Song* incoming_song = nullptr;
uint32_t incoming_generation = 0;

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

[[nodiscard]] Device device_of(Output& output) {
	return Device{.kind = device_kind(output.type)};
}

/// The session macro slots that launch @p clip in @p song, a bit each.
[[nodiscard]] uint8_t launch_macros_of(const ::Song& song, ClipId clip) {
	uint8_t macros = 0;
	const auto& slots = song.project.arrangement.session_macros;
	for (std::size_t i = 0; i < slots.size(); ++i) {
		if (slots[i].kind == project::SessionMacroKind::CLIP_LAUNCH && slots[i].clip_id == std::to_underlying(clip)) {
			macros |= static_cast<uint8_t>(1U << i);
		}
	}
	return macros;
}

[[nodiscard]] TrackId track_of_clip(const Clip& clip) {
	const std::optional<uint32_t> output = clip.output != nullptr ? clip.output->id() : std::nullopt;
	return TrackId{output.value_or(0)};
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
		Track track{.id = TrackId{*id}, .device = device_of(*output), .instances = {}};
		// The instances are the records' own: every write changes them there, so the track keeps what it held; so are a
		// kit's rows, once the records have seen the kit
		const Track* held = ids.track(TrackId{*id});
		if (held != nullptr) {
			track.instances = held->instances;
		}
		if (output->type == OutputType::KIT) {
			// The track's record keeps the kit's rows once it holds them; a kit the records first see brings its own
			track.device.kit =
			    held != nullptr && held->device.kit ? *held->device.kit : static_cast<const ::Kit&>(*output).own_rows();
		}
		(void)read.add_track(std::move(track), deluge::project::kUnrecorded, deluge::project::kUnrecorded);
	}
	return read;
}

project::ClipPlaces read_clip_places(::Song& song) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // places of no song's: no history holds them
	std::vector<ClipId> session;
	std::vector<ClipId> arrangement_only;
	for (const auto& [array, ids] : {std::pair{&song.live.clips.session_clips, &session},
	                                 std::pair{&song.live.clips.arrangement_only_clips, &arrangement_only}}) {
		for (const Clip* clip : *array) {
			ids->push_back(ClipId{clip->id()});
		}
	}
	project::ClipPlaces places;
	places.adopt_loaded(
	    session, arrangement_only,
	    [&](ClipId id) {
		    const Clip* clip = song.clipForId(std::to_underlying(id));
		    return clip != nullptr ? track_of_clip(*clip) : TrackId{0};
	    },
	    [&](ClipId id) { return launch_macros_of(song, id); }, deluge::project::kUnrecorded);
	return places;
}

namespace {

/// @brief Each clip place's track becomes its runtime clip's output's: the places are the records' own, but device
///        replace moves a clip to another output without an Edit (the arranger's audio drag is `SetClipTrack`).
void follow_clip_tracks(::Song& song) {
	project::ClipPlaces& places = song.project.clip_places;
	// The runtime moved the clip first: no step holds the record following it
	const deluge::edits::Shield<project::ClipPlaceRecords> shield{song.project};
	for (const project::ClipList list : {project::ClipList::Session, project::ClipList::ArrangementOnly}) {
		const std::vector<ClipId> clips{places.list(list).begin(), places.list(list).end()};
		for (const ClipId id : clips) {
			const Clip* clip = song.clipForId(std::to_underlying(id));
			if (clip == nullptr) {
				continue;
			}
			if (const TrackId track = track_of_clip(*clip); places.track_of(id) != track) {
				places.set_track(id, track, deluge::edits::sink<project::ClipPlaceRecords>(song.project));
			}
		}
	}
}

/// [interaction] Refreshes @p song's records from its runtime: devices and clips, the tracks and their order kept.
void refresh_topology_records(::Song& song) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // the records re-read from the runtime: no history holds the read
	Topology& records = song.project.topology;
	Topology listed = read_topology(song, records);
	Topology read;
	for (const Track& track : records.tracks()) {
		const Track* now = listed.track(track.id);
		(void)read.add_track(now != nullptr ? *now : track, deluge::project::kUnrecorded,
		                     deluge::project::kUnrecorded); // a track whose output is off the list keeps its record
	}
	follow_clip_tracks(song);
	// The render reads an output's instance records when the table does not hold it: they are replaced with it held off
	AudioExcludedSection section;
	records.assign_tracks(std::move(read));
}

} // namespace

void seed_tracks_from_list(::Song& song) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Load}; // a read's tracks: no history holds them
	Topology& records = song.project.topology;
	Topology read = read_topology(song, records);
	follow_clip_tracks(song);
	{
		AudioExcludedSection section;
		records.assign_tracks(std::move(read));
	}
	model::note_list_built(song);
}

Track track_of(::Output& output) {
	Track track{.id = TrackId{output.id().value_or(0)}, .device = device_of(output), .instances = {}};
	if (output.type == OutputType::KIT) {
		track.device.kit = static_cast<const ::Kit&>(output).own_rows();
	}
	return track;
}

void refresh_topology(::Song& song) {
	refresh_topology_records(song);
	// A clip bound before its track had an id, or moved to another track, takes its track's baselines now
	if (!memory::onRenderTier()) {
		rebase_all_to_owner(song);
	}
}

void refresh_topology_if_dirty(::Song& song) {
	if (&song != currentSong) {
		refresh_topology(song);
		return;
	}
	const uint32_t generation = model::topology_generation();
	if (incoming_song == &song) {
		// Swapped in: its records were refreshed, and its snapshot and table published, before the swap
		refreshed_generation = incoming_generation;
		incoming_song = nullptr;
		model::retire_swapped_out_publications(); // the outgoing song's, which nothing below may replace
	}
	// What this builds waits for the pass's batch (RowPublishing::publish()), which the render takes whole
	if (refreshed_generation != generation) {
		refresh_topology(song); // on a failure nothing below runs: the change stays unrefreshed for the next try
		refreshed_generation = generation;
		// The outputs the list gained or lost, and the ids the refresh minted
		model::stage_tracks(song);
	}
	else if (model::newest_tracks(song) == nullptr) {
		model::stage_tracks(song); // a song with no table yet (a load, a new song)
	}
	if (model::newest_topology(song) == nullptr || model::newest_generation(song) != *refreshed_generation) {
		if (!model::stage_topology(song, *refreshed_generation)) {
			refreshed_generation.reset(); // the records name an object that is gone: read the runtime again
		}
	}
}

void stage_topology_at_operation_end(::Song& song) {
	const uint32_t generation = model::topology_generation();
	if (refreshed_generation == generation && model::newest_topology(song) != nullptr
	    && model::newest_generation(song) == generation) {
		return;
	}
	if (refreshed_generation != generation) {
		// The lanes are rebased with the records, so nothing reads one refreshed and the other not
		refresh_topology(song); // on a failure nothing below runs: the next publish point tries again
		refreshed_generation = generation;
	}
	if (!model::stage_topology(song, generation)) {
		refreshed_generation.reset(); // the records name an object that is gone: read the runtime again
	}
}

bool publish_incoming(::Song& song) noexcept {
	// What an earlier publish left incoming is another song's, or this one's out of date: a swap must never promote it
	const auto failed = [] {
		incoming_song = nullptr;
		model::discard_incoming();
		return false;
	};
	try {
		if (currentSong != nullptr) {
			currentSong->live.rows.settle_staged(*currentSong); // the incoming snapshot and table take the slots
		}
		refresh_topology(song);
		const uint32_t generation = model::topology_generation();
		if (!model::publish_incoming_topology(song, generation) || !model::publish_incoming_tracks(song)) {
			return failed();
		}
		model::publish_incoming_settings(song);
		incoming_song = &song;
		incoming_generation = generation;
		return true;
	} catch (...) {
		return failed();
	}
}

void refresh_topology_if_dirty() {
	if (currentSong != nullptr) {
		refresh_topology_if_dirty(*currentSong);
	}
}

} // namespace deluge::bridge
