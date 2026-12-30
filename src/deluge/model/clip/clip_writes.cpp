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

#include "model/clip/clip_writes.h"
#include "base/notify/dirty_set.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_reconciler.h"
#include "model/edits/recording.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_tree.h"

#include "model/clip/clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/topology_generation.h"
#include "model/topology/track_table.h"
#include "project/arrangement.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "project/unrecorded.h"

import std.compat;

namespace deluge::model::clip_writes {
namespace {

using project::ClipId;
using project::ClipPlaceRecords;
using project::ClipPlaces;
using project::TrackId;

[[nodiscard]] TrackId track_of(const ::Clip& clip) {
	const std::optional<uint32_t> output = clip.output != nullptr ? clip.output->id() : std::nullopt;
	return TrackId{output.value_or(0)};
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

/// The places' writes note nowhere: the clip edits' inverses and a take's facts undo them, so no step holds a place
/// pair.
using PlacesShield = deluge::edits::Shield<ClipPlaceRecords>;

/// What a write of the places notes into: the open recorder's sink, quiet where none is open.
[[nodiscard]] ClipPlaces::Noted noted(const ::Song& song) {
	return deluge::edits::sink<ClipPlaceRecords>(song.project);
}

/// Places @p clip at @p index of @p list, keeping the track and launch slots its place holds.
void replace(::Song& song, ClipId clip, ClipList list, int32_t index) {
	ClipPlaces& places = song.project.clip_places;
	const project::ClipPlace* held = places.find(clip);
	if (held == nullptr) {
		return;
	}
	const TrackId track = held->track;
	const uint8_t macros = held->launch_macros;
	places.place(clip, list, index, track, macros, noted(song));
}

} // namespace

void adopt(::Song& song, ::Clip& clip) {
	// The runtime changed first: where no scope says otherwise, no step holds the record following it
	const project::DefaultWriteScope record_scope{project::LaneWrite::Runtime};
	RecordOperation operation{song};
	const PlacesShield shield{song.project};
	ClipPlaces& places = song.project.clip_places;
	const ClipId id{clip.id()};
	if (const int32_t at = song.live.clips.session_clips.getIndexForClip(&clip); at >= 0) {
		places.place(id, ClipList::Session, at, track_of(clip), launch_macros_of(song, id), noted(song));
	}
	else if (const int32_t at = song.live.clips.arrangement_only_clips.getIndexForClip(&clip); at >= 0) {
		places.place(id, ClipList::ArrangementOnly, at, track_of(clip), launch_macros_of(song, id), noted(song));
	}
	else {
		places.erase(id, noted(song));
	}
	song.project.topology.note_clip_id(id);
	// A clip the records take reads its lanes from the model, as offsets from its owner's baselines: bound once it is
	// listed, since an audio, MIDI or CV clip's owner is the track the listing names
	bridge::bind_clip_to_tree(song.project, clip);
	note_topology_change();
}

void forget(::Song& song, ClipId clip) {
	const project::DefaultWriteScope record_scope{project::LaneWrite::Runtime}; // as adopt
	RecordOperation operation{song};
	const PlacesShield shield{song.project};
	song.project.clip_places.erase(clip, noted(song));
	note_topology_change();
}

void adopt_all(::Song& song) {
	for (ClipArray* list : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (::Clip* clip : *list) {
			bridge::bind_clip_to_tree(song.project, *clip); // as adopt binds one
		}
	}
	bridge::bind_all_clipless(song); // and every owner's clipless set, now every id is final
	const project::DefaultWriteScope record_scope{project::LaneWrite::Load}; // a read's lists: no history holds them
	RecordOperation operation{song};
	const PlacesShield shield{song.project};
	std::vector<ClipId> session;
	std::vector<ClipId> arrangement_only;
	std::vector<std::pair<ClipId, TrackId>> tracks;
	for (const auto& [array, ids] : {std::pair{&song.live.clips.session_clips, &session},
	                                 std::pair{&song.live.clips.arrangement_only_clips, &arrangement_only}}) {
		for (const ::Clip* clip : *array) {
			const ClipId id{clip->id()};
			ids->push_back(id);
			tracks.emplace_back(id, track_of(*clip));
			song.project.topology.note_clip_id(id);
		}
	}
	song.project.clip_places.adopt_loaded(
	    session, arrangement_only,
	    [&](ClipId id) {
		    const auto at = std::ranges::find(tracks, id, &std::pair<ClipId, TrackId>::first);
		    return at != tracks.end() ? at->second : TrackId{0};
	    },
	    [&](ClipId id) { return launch_macros_of(song, id); }, project::kUnrecorded);
	note_topology_change();
}

void insert(::Song& song, ClipId clip, ClipList list, TrackId track, int32_t index, uint8_t launch_macros) {
	RecordOperation operation{song};
	const PlacesShield shield{song.project};
	song.project.clip_places.place(clip, list, index, track, launch_macros, noted(song));
	note_topology_change();
}

void remove(::Song& song, ClipId clip) {
	RecordOperation operation{song};
	const PlacesShield shield{song.project};
	song.project.clip_places.erase(clip, noted(song));
	// kept unlisted where it stands: a move not yet made is dropped
	std::erase_if(song.live.clip_stage.moved, [&](const ClipMove& move) { return move.clip == clip; });
	note_topology_change();
}

void move_session(::Song& song, ClipId clip, int32_t index) {
	RecordOperation operation{song};
	const PlacesShield shield{song.project};
	replace(song, clip, ClipList::Session, index);
	note_topology_change();
}

void set_track(::Song& song, ClipId clip, TrackId track, bool keep_rows_with_midi_input) {
	RecordOperation operation{song};
	const PlacesShield shield{song.project};
	ClipPlaces& places = song.project.clip_places;
	if (!places.holds(clip)) {
		return;
	}
	places.set_track(clip, track, noted(song));
	std::vector<ClipMove>& moved = song.live.clip_stage.moved;
	if (const auto at = std::ranges::find(moved, clip, &ClipMove::clip); at != moved.end()) {
		at->keep_rows_with_midi_input = keep_rows_with_midi_input;
	}
	else {
		moved.push_back({.clip = clip, .keep_rows_with_midi_input = keep_rows_with_midi_input});
	}
	note_topology_change();
}

void to_arrangement_only(::Song& song, ClipId clip, int32_t index) {
	RecordOperation operation{song};
	const PlacesShield shield{song.project};
	replace(song, clip, ClipList::ArrangementOnly, index);
	note_topology_change();
}

void to_session(::Song& song, ClipId clip, int32_t index) {
	RecordOperation operation{song};
	const PlacesShield shield{song.project};
	replace(song, clip, ClipList::Session, index);
	note_topology_change();
}

std::optional<ClipLaunch> launch_of(::Song& song, project::ClipId id) {
	::Clip* const clip = song.clipForId(std::to_underlying(id));
	if (clip == nullptr) {
		return std::nullopt;
	}
	const uint8_t macros = launch_macros_of(song, id);
	return ClipLaunch{.active_if_no_solo = clip->activeIfNoSolo,
	                  .soloing = clip->soloingInSessionMode,
	                  .arm = clip->armState,
	                  .last_processed_pos = clip->lastProcessedPos,
	                  .launch_macros = macros,
	                  .current = song.getCurrentClip() == clip,
	                  .sync_scaling = song.getSyncScalingClip() == clip};
}

bool give_launch(::Song& song, project::ClipId id, const ClipLaunch& launch) {
	::Clip* const clip = song.clipForId(std::to_underlying(id));
	if (clip == nullptr) {
		return false;
	}
	auto& slots = song.project.arrangement.session_macros;
	for (std::size_t i = 0; i < slots.size(); ++i) {
		if ((launch.launch_macros & (1U << i)) != 0) {
			slots[i].kind = project::SessionMacroKind::CLIP_LAUNCH;
			slots[i].clip_id = std::to_underlying(id);
		}
	}
	clip->activeIfNoSolo = launch.active_if_no_solo;
	clip->lastProcessedPos = launch.last_processed_pos;
	clip->setArmState(launch.arm);
	if (launch.soloing && !clip->soloingInSessionMode) {
		clip->soloingInSessionMode = true;
		song.anyClipsSoloing = true;
	}
	if (launch.current && song.runtimeView.currentClip != clip) {
		song.runtimeView.currentClip = clip;
		base::notify::raise(base::notify::Dirty::CurrentClip); // a clip view open on the clip it left follows
	}
	if (launch.sync_scaling) {
		song.live.sync_scaling_clip = clip; // the settings name it: an undo puts their version back after the clips
	}
	return true;
}

} // namespace deluge::model::clip_writes
