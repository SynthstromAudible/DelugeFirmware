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

#include "model/edits/set_song_settings.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"

namespace deluge::edits {

Error set_tempo_bpm(::Song& song, float tempoBPM, StepOpening opening) {
	Context ctx{song, song.project};
	SetSongSettings tempo{[tempoBPM](::Song& each) { each.setBPMInner(tempoBPM); }};
	const Error error = apply(ctx, tempo, opening);
	if (error == Error::NONE) {
		song.setTempoLane(tempoBPM);
	}
	return error;
}

Error set_sync_scaling_clip(::Song& song, std::optional<uint32_t> clip_id, StepOpening opening) {
	Context ctx{song, song.project};
	SetSongSettings edit{[clip_id](::Song& each) {
		::Clip* clip = clip_id ? each.clipForId(*clip_id) : nullptr;
		if (clip_id && clip == nullptr) {
			return Error::UNSPECIFIED; // the clip has gone: nothing changed
		}
		each.setInputTickScaleClip(clip);
		playbackHandler.resyncInternalTicksToInputTicks(&each);
		return Error::NONE;
	}};
	return apply(ctx, edit, opening);
}

} // namespace deluge::edits
