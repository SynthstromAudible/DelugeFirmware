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

#include "project/topology/topology.h"

#include <algorithm>
#include <utility>

namespace deluge::project {

const Track* Topology::track(TrackId id) const {
	const auto found = std::ranges::find(tracks, id, &Track::id);
	return found == tracks.end() ? nullptr : &*found;
}

std::optional<TrackId> Topology::track_of(ClipId clip) const {
	const auto found = clips.find(clip);
	if (found == clips.end()) {
		return std::nullopt;
	}
	return found->second.track;
}

InstanceId Topology::mint_instance() {
	return InstanceId{next_instance_++};
}

NoteRowId Topology::mint_note_row() {
	return NoteRowId{next_note_row_++};
}

ClipId Topology::mint_clip() {
	return ClipId{next_clip_++};
}

void Topology::note_clip_id(ClipId id) {
	next_clip_ = std::max(next_clip_, std::to_underlying(id) + 1);
}

void Topology::assign_lists(Topology&& other) {
	for (const Track& track : other.tracks) {
		for (const Instance& instance : track.instances) {
			next_instance_ = std::max(next_instance_, std::to_underlying(instance.id) + 1);
		}
	}
	next_instance_ = std::max(next_instance_, other.next_instance_);
	next_note_row_ = std::max(next_note_row_, other.next_note_row_);
	for (const auto& [id, clip] : other.clips) {
		note_clip_id(id);
	}
	next_clip_ = std::max(next_clip_, other.next_clip_);
	tracks = std::move(other.tracks);
	session_clips = std::move(other.session_clips);
	arrangement_only_clips = std::move(other.arrangement_only_clips);
	clips = std::move(other.clips);
}

bool Topology::operator==(const Topology& other) const {
	return tracks == other.tracks && session_clips == other.session_clips
	       && arrangement_only_clips == other.arrangement_only_clips && clips == other.clips;
}

} // namespace deluge::project
