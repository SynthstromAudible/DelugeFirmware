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

#include "model/project_bridge/song_settings_projection.h"

#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "project/song_settings.h"

import std.compat;

namespace deluge::bridge {

void project_reverb(const project::ReverbSettings& before, const project::ReverbSettings& after) {
	bool changed = false;
	if (before.room_size != after.room_size || before.damping != after.damping || before.width != after.width
	    || before.hpf != after.hpf || before.lpf != after.lpf) {
		AudioEngine::publishReverbSettings(after);
		changed = true;
	}
	if (before.model != after.model) {
		AudioEngine::setReverbModel(static_cast<effects::ReverbModel>(after.model));
		changed = true;
	}
	if (before.pan != after.pan) {
		AudioEngine::reverbPan = after.pan;
		changed = true;
	}
	if (before.sidechain_attack != after.sidechain_attack) {
		AudioEngine::reverbSidechainSettings.attack = after.sidechain_attack;
		changed = true;
	}
	if (before.sidechain_release != after.sidechain_release) {
		AudioEngine::reverbSidechainSettings.release = after.sidechain_release;
		changed = true;
	}
	if (before.sidechain_volume != after.sidechain_volume) {
		AudioEngine::reverbSidechainVolume = after.sidechain_volume;
		changed = true;
	}
	if (before.sidechain_shape != after.sidechain_shape) {
		AudioEngine::reverbSidechainShape = after.sidechain_shape;
		changed = true;
	}
	if (before.sidechain_sync != after.sidechain_sync) {
		AudioEngine::reverbSidechainSettings.sync_level = after.sidechain_sync;
		changed = true;
	}
	if (changed) {
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	}
}

void project_song_settings(::Song& song, const project::SongSettings& before) {
	const project::SongSettings& after = song.settings();
	// The engine's pointer follows the record's id; a writer that set the pointer itself (a clip a load is still
	// reading, not yet findable) leaves it as it is
	const ::Clip* live_clip = song.live.sync_scaling_clip;
	const std::optional<uint32_t> live_id = live_clip != nullptr ? std::optional{live_clip->id()} : std::nullopt;
	if (live_id != after.sync_scaling.clip_id) {
		song.live.sync_scaling_clip =
		    after.sync_scaling.clip_id ? song.clipForId(*after.sync_scaling.clip_id) : nullptr;
	}
	if (&song != currentSong) {
		return; // made current, the clock adopts its settings
	}
	playbackHandler.follow_settings(song);
	if (before.sync_scaling.clip_id != after.sync_scaling.clip_id) {
		playbackHandler.resyncInternalTicksToInputTicks(&song); // the input clock's scale follows the clip's length
	}
	project_reverb(before.reverb, after.reverb);
}

} // namespace deluge::bridge
