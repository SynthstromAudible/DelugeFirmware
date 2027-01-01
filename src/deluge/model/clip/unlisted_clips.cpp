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

#include "model/clip/unlisted_clips.h"
#include "model/clip/clip_writes.h"

#include "definitions_cxx.hpp"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"

import std.compat;

namespace deluge::model {

void UnlistedClips::follow_retains(::Song& song) {
	released_.song = &song;
	song.live.retains.clips.on_released(released_);
}

void UnlistedClips::keep(project::ClipId id, ::Clip* clip, std::optional<ClipLaunch> launch_at_removal) {
	clips_.push_back({.id = id, .kept = {.clip = clip, .detached = true}, .launch_at_removal = launch_at_removal});
}

void UnlistedClips::keep_made(project::ClipId id, ::Clip* clip) {
	clips_.push_back({.id = id, .kept = {.clip = clip, .detached = false}, .launch_at_removal = std::nullopt});
}

UnlistedClip UnlistedClips::take(project::ClipId id) {
	const auto at = std::ranges::find(clips_, id, &Entry::id);
	if (at == clips_.end()) {
		return {};
	}
	const UnlistedClip kept = at->kept;
	clips_.erase(at);
	return kept;
}

bool UnlistedClips::holds(project::ClipId id) const {
	return std::ranges::contains(clips_, id, &Entry::id);
}

const UnlistedClip* UnlistedClips::find(project::ClipId id) const {
	const auto at = std::ranges::find(clips_, id, &Entry::id);
	return at != clips_.end() ? &at->kept : nullptr;
}

std::optional<ClipLaunch> UnlistedClips::launch_at_removal(project::ClipId id) const {
	const auto at = std::ranges::find(clips_, id, &Entry::id);
	return at != clips_.end() ? at->launch_at_removal : std::nullopt;
}

void UnlistedClips::let_go(::Song& song, project::ClipId id) {
	// The records follow a clip no step can add any more: no step holds them, whichever is open
	const project::LaneWriteScope lifetime{project::LaneWrite::Load};
	const auto [clip, detached] = take(id);
	if (clip == nullptr) {
		return;
	}
	if (!detached) {
		song.deleteClipObject(clip, false, InstrumentRemoval::NONE); // still on its output: the whole teardown
		return;
	}
	// An arrangement take's spare goes with it, as Song::deleteClipObject frees it
	if (clip->type == ClipType::AUDIO) {
		if (AudioClip* spare = static_cast<AudioClip*>(clip)->spare.exchange(nullptr)) {
			song.deleteClipObject(spare, false, InstrumentRemoval::NONE);
		}
	}
	if (Clip* next = clip->overdubSpare.exchange(nullptr)) {
		song.deleteClipObject(next, false, InstrumentRemoval::NONE);
	}
	// Detached already, with its output kept for a re-add: only what Clip::prepareForDestruction would still find
	// to do is left (its parked params), then its mappings, then the retire.
	song.deleteBackedUpParamManagersForClip(clip);
	bridge::forgetClipMappings(song, clip->id());
	AudioEngine::retire(clip);
}

void UnlistedClips::let_go_unheld(::Song& song) {
	std::vector<project::ClipId> unheld;
	for (const Entry& entry : clips_) {
		if (entry.kept.detached && !song.live.retains.clips.retained(entry.id)) {
			unheld.push_back(entry.id);
		}
	}
	for (const project::ClipId id : unheld) {
		let_go(song, id);
	}
}

void UnlistedClips::let_go_all(::Song& song) {
	const project::LaneWriteScope lifetime{project::LaneWrite::Load}; // the records follow the clips the song lets go
	while (!clips_.empty()) {
		::Clip* clip = clips_.back().kept.clip;
		clips_.pop_back();
		song.deleteClipObject(clip, true, InstrumentRemoval::NONE);
	}
	song.live.retains.clips.clear(); // no step outlives the song to release them
}

std::size_t UnlistedClips::memory_bytes(project::ClipId id) const noexcept {
	const auto at = std::ranges::find(clips_, id, &Entry::id);
	if (at == clips_.end()) {
		return 0;
	}
	if (at->kept.clip->type == ClipType::AUDIO) {
		return sizeof(AudioClip);
	}
	// Its rows and their notes, the bulk of a sequenced clip; its params are counted with its output's
	const auto& clip = static_cast<const InstrumentClip&>(*at->kept.clip);
	std::size_t bytes = sizeof(InstrumentClip);
	for (const NoteRow& row : clip.noteRows) {
		bytes += sizeof(NoteRow) + row.notes().memory_bytes();
	}
	return bytes;
}

} // namespace deluge::model
