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
#include "definitions_cxx.hpp"
#include "model/clip/clip_array.h"
#include "model/clip/clip_reconciler.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_tree.h"

#include "model/clip/clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/topology_generation.h"
#include "model/topology/track_table.h"
#include "project/arrangement.h"
#include "project/containers.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;

namespace deluge::model::clip_writes {
namespace {

using project::ClipId;
using project::model_vector;
using project::Topology;
using project::TopologyClip;
using project::TrackId;

[[nodiscard]] TrackId track_of(const ::Clip& clip) {
	const std::optional<uint32_t> output = clip.output != nullptr ? clip.output->id() : std::nullopt;
	return TrackId{output.value_or(0)};
}

/// Puts @p id in @p list at @p index (clamped), on @p track.
void place(Topology& topology, model_vector<ClipId>& list, ClipId id, TrackId track, int32_t index) {
	index = std::clamp<int32_t>(index, 0, static_cast<int32_t>(std::ssize(list)));
	list.insert(list.begin() + index, id);
	topology.clips.insert_or_assign(id, TopologyClip{.id = id, .track = track});
}

/// Takes @p id out of both lists, keeping its entry: the caller places it again or erases it.
void unlist(Topology& topology, ClipId id) {
	std::erase(topology.session_clips, id);
	std::erase(topology.arrangement_only_clips, id);
}

/// Notes a list change, and marks it an Edit's for the clips stage when @p edit.
void written(::Song& song, bool edit) {
	note_topology_change();
	if (edit) {
		song.live.clip_stage.lists_written = true;
	}
}

/// Appends @p clips' ids to @p list, each with its track.
void read_list(Topology& topology, const ClipArray& clips, model_vector<ClipId>& list) {
	for (const ::Clip* clip : clips) {
		const ClipId id{clip->id()};
		list.push_back(id);
		topology.clips.insert_or_assign(id, TopologyClip{.id = id, .track = track_of(*clip)});
	}
}

} // namespace

void adopt(::Song& song, ::Clip& clip) {
	RecordOperation operation{song};
	Topology& topology = song.project.topology;
	const ClipId id{clip.id()};
	unlist(topology, id);
	if (const int32_t at = song.live.clips.session_clips.getIndexForClip(&clip); at >= 0) {
		place(topology, topology.session_clips, id, track_of(clip), at);
	}
	else if (const int32_t at = song.live.clips.arrangement_only_clips.getIndexForClip(&clip); at >= 0) {
		place(topology, topology.arrangement_only_clips, id, track_of(clip), at);
	}
	else {
		topology.clips.erase(id);
	}
	// A clip the records take reads its lanes from the model, as offsets from its owner's baselines: bound once it is
	// listed, since an audio, MIDI or CV clip's owner is the track the listing names
	bridge::bind_clip_to_tree(song.project, clip);
	written(song, false);
}

void forget(::Song& song, ClipId clip) {
	RecordOperation operation{song};
	Topology& topology = song.project.topology;
	unlist(topology, clip);
	topology.clips.erase(clip);
	written(song, false);
}

void adopt_all(::Song& song) {
	for (ClipArray* list : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (::Clip* clip : *list) {
			bridge::bind_clip_to_tree(song.project, *clip); // as adopt binds one
		}
	}
	bridge::bind_all_clipless(song); // and every owner's clipless set, now every id is final
	RecordOperation operation{song};
	Topology& topology = song.project.topology;
	topology.session_clips.clear();
	topology.arrangement_only_clips.clear();
	topology.clips.clear();
	read_list(topology, song.live.clips.session_clips, topology.session_clips);
	read_list(topology, song.live.clips.arrangement_only_clips, topology.arrangement_only_clips);
	for (const auto& [id, entry] : topology.clips) {
		topology.note_clip_id(id);
	}
	written(song, false);
}

namespace {

/// An Edit's insert of @p clip, on @p track, into @p list at @p index.
void insert(::Song& song, model_vector<ClipId> Topology::* list, ClipId clip, TrackId track, int32_t index) {
	RecordOperation operation{song};
	Topology& topology = song.project.topology;
	unlist(topology, clip);
	std::erase(song.live.clip_stage.removed, clip); // re-added before the stage ran: it stays
	place(topology, topology.*list, clip, track, index);
	written(song, true);
}

} // namespace

void insert_session(::Song& song, ClipId clip, TrackId track, int32_t index) {
	insert(song, &Topology::session_clips, clip, track, index);
}

void insert_arrangement(::Song& song, ClipId clip, TrackId track, int32_t index) {
	insert(song, &Topology::arrangement_only_clips, clip, track, index);
}

void remove(::Song& song, ClipId clip) {
	RecordOperation operation{song};
	Topology& topology = song.project.topology;
	unlist(topology, clip);
	topology.clips.erase(clip);
	song.live.clip_stage.removed.push_back(clip);
	// kept unlisted where it stands: a move not yet made is dropped
	std::erase_if(song.live.clip_stage.moved, [&](const ClipMove& move) { return move.clip == clip; });
	written(song, true);
}

void move_session(::Song& song, ClipId clip, int32_t index) {
	RecordOperation operation{song};
	Topology& topology = song.project.topology;
	const std::optional<TrackId> track = topology.track_of(clip);
	std::erase(topology.session_clips, clip);
	place(topology, topology.session_clips, clip, track.value_or(TrackId{0}), index);
	written(song, true);
}

void set_track(::Song& song, ClipId clip, TrackId track, bool keep_rows_with_midi_input) {
	RecordOperation operation{song};
	Topology& topology = song.project.topology;
	const auto entry = topology.clips.find(clip);
	if (entry == topology.clips.end()) {
		return;
	}
	entry->second.track = track;
	std::vector<ClipMove>& moved = song.live.clip_stage.moved;
	if (const auto at = std::ranges::find(moved, clip, &ClipMove::clip); at != moved.end()) {
		at->keep_rows_with_midi_input = keep_rows_with_midi_input;
	}
	else {
		moved.push_back({.clip = clip, .keep_rows_with_midi_input = keep_rows_with_midi_input});
	}
	written(song, false); // notes the topology change; not a list write, so the stage's list work stays idle
}

void to_arrangement_only(::Song& song, ClipId clip, int32_t index) {
	RecordOperation operation{song};
	Topology& topology = song.project.topology;
	const std::optional<TrackId> track = topology.track_of(clip);
	unlist(topology, clip);
	place(topology, topology.arrangement_only_clips, clip, track.value_or(TrackId{0}), index);
	written(song, true);
}

void to_session(::Song& song, ClipId clip, int32_t index) {
	RecordOperation operation{song};
	Topology& topology = song.project.topology;
	const std::optional<TrackId> track = topology.track_of(clip);
	unlist(topology, clip);
	place(topology, topology.session_clips, clip, track.value_or(TrackId{0}), index);
	written(song, true);
}

std::optional<ClipLaunch> launch_of(::Song& song, project::ClipId id) {
	::Clip* const clip = song.clipForId(std::to_underlying(id));
	if (clip == nullptr) {
		return std::nullopt;
	}
	uint8_t macros = 0;
	const auto& slots = song.project.arrangement.session_macros;
	for (std::size_t i = 0; i < slots.size(); ++i) {
		if (slots[i].kind == project::SessionMacroKind::CLIP_LAUNCH && slots[i].clip_id == clip->id()) {
			macros |= static_cast<uint8_t>(1U << i);
		}
	}
	return ClipLaunch{.active_if_no_solo = clip->activeIfNoSolo,
	                  .soloing = clip->soloingInSessionMode,
	                  .armed = clip->armState != ArmState::OFF,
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
	clip->setArmState(launch.armed ? ArmState::ON_NORMAL : ArmState::OFF);
	if (launch.soloing && !clip->soloingInSessionMode) {
		clip->soloingInSessionMode = true;
		song.anyClipsSoloing = true;
	}
	if (launch.current && song.runtimeView.currentClip != clip) {
		song.runtimeView.currentClip = clip;
		base::notify::raise(base::notify::Dirty::CurrentClip); // a clip view open on the clip it left follows
	}
	if (launch.sync_scaling) {
		song.setSyncScalingClipRaw(clip);
	}
	return true;
}

} // namespace deluge::model::clip_writes
