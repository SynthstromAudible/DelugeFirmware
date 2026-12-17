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
#include "project/edit_guard.h"
#include "project/record_store.h"
#include "project/shared.h"
#include "project/topology/ids.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace deluge::project {

namespace {

/// @brief Where the track @p id sits in @p tracks, or their end.
template <typename Tracks>
auto find_track(Tracks& tracks, TrackId id) {
	return std::ranges::find_if(tracks, [id](const Record<Track>& track) { return track.get()->id == id; });
}

} // namespace

const Track* Topology::track(TrackId id) const {
	const auto found = find_track(tracks_, id);
	return found == tracks_.end() ? nullptr : found->get();
}

Shared<Track> Topology::track_version(TrackId id) const {
	const auto found = find_track(tracks_, id);
	return found == tracks_.end() ? Shared<Track>{} : found->version();
}

std::optional<RecordWriter<Track>> Topology::write_track(TrackId id) {
	const auto found = find_track(tracks_, id);
	if (found == tracks_.end()) {
		return std::nullopt;
	}
	note(id, found->version());
	return std::optional<RecordWriter<Track>>{found->write()};
}

void Topology::restore_track(TrackId id, Shared<Track> version) {
	const auto found = find_track(tracks_, id);
	note(id, found == tracks_.end() ? Shared<Track>{} : found->version());
	if (found != tracks_.end()) {
		if (version) {
			found->restore(std::move(version));
		}
		else {
			const EditGuard guard{ModelEdit::PARAM_STORE};
			tracks_.erase(found);
		}
	}
	else if (version) {
		const EditGuard guard{ModelEdit::PARAM_STORE};
		tracks_.emplace_back(std::move(version));
	}
}

void Topology::note(TrackId id, const Shared<Track>& before) const {
	if (noted_.hook.note != nullptr) {
		noted_.hook.note(id, before, noted_.hook.context);
	}
}

RecordWriter<Track> Topology::add_track(Track track) {
	Record<Track>& added = tracks_.emplace_back(Shared<Track>::make(std::move(track)));
	return added.write();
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
	for (const Track& track : other.tracks()) {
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
	// A track read equal to the one the records hold keeps its version: a re-read copies nothing, and an undo's
	// restored version stays the one it restored
	for (Record<Track>& read : other.tracks_) {
		const auto held = find_track(tracks_, read.get()->id);
		if (held != tracks_.end() && *held->get() == *read.get()) {
			read = *held;
		}
	}
	tracks_ = std::move(other.tracks_);
	session_clips = std::move(other.session_clips);
	arrangement_only_clips = std::move(other.arrangement_only_clips);
	clips = std::move(other.clips);
}

bool Topology::operator==(const Topology& other) const {
	return std::ranges::equal(tracks(), other.tracks()) && session_clips == other.session_clips
	       && arrangement_only_clips == other.arrangement_only_clips && clips == other.clips;
}

} // namespace deluge::project
