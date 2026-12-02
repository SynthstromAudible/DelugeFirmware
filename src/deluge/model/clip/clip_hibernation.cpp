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

#include "model/clip/clip_hibernation.h"

#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"

#include <algorithm>

namespace deluge::model {

namespace {

using Entry = std::pair<project::ClipId, ::Clip*>;

} // namespace

void ClipHibernation::keep(project::ClipId id, ::Clip* clip) {
	clips_.emplace_back(id, clip);
}

::Clip* ClipHibernation::take(project::ClipId id) {
	const auto at = std::ranges::find(clips_, id, &Entry::first);
	if (at == clips_.end()) {
		return nullptr;
	}
	::Clip* clip = at->second;
	clips_.erase(at);
	return clip;
}

bool ClipHibernation::holds(project::ClipId id) const {
	return std::ranges::contains(clips_, id, &Entry::first);
}

void ClipHibernation::let_go(::Song& song, project::ClipId id) {
	::Clip* clip = take(id);
	if (clip == nullptr) {
		return;
	}
	// An arrangement take's spare goes with it, as Song::deleteClipObject frees it
	if (clip->type == ClipType::AUDIO) {
		if (AudioClip* spare = static_cast<AudioClip*>(clip)->spare.exchange(nullptr)) {
			song.deleteClipObject(spare, false, InstrumentRemoval::NONE);
		}
	}
	// Detached already, with its output kept for a re-add: only what Clip::prepareForDestruction would still find
	// to do is left (its parked params), then its mappings, then the retire.
	song.deleteBackedUpParamManagersForClip(clip);
	bridge::forgetClipMappings(song, clip->id());
	AudioEngine::retire(clip);
}

void ClipHibernation::let_go_all(::Song& song) {
	while (!clips_.empty()) {
		::Clip* clip = clips_.back().second;
		clips_.pop_back();
		song.deleteClipObject(clip, true, InstrumentRemoval::NONE);
	}
}

std::size_t ClipHibernation::memory_bytes(project::ClipId id) const noexcept {
	const auto at = std::ranges::find(clips_, id, &Entry::first);
	if (at == clips_.end()) {
		return 0;
	}
	if (at->second->type == ClipType::AUDIO) {
		return sizeof(AudioClip);
	}
	// Its rows and their notes, the bulk of a sequenced clip; its params are counted with its output's
	const auto& clip = static_cast<const InstrumentClip&>(*at->second);
	std::size_t bytes = sizeof(InstrumentClip);
	for (const NoteRow& row : clip.noteRows) {
		bytes += sizeof(NoteRow) + row.notes.size() * sizeof(Note);
	}
	return bytes;
}

} // namespace deluge::model
