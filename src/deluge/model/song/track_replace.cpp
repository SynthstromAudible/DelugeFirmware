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

#include "model/song/track_replace.h"

#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_writes.h"
#include "model/instrument/instrument.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "processing/audio_output.h"
#include "project/topology/ids.h"

import std.compat;

namespace deluge::model {

void replace_track_records(::Song& song, ::Instrument& old, ::Instrument& now, bool keep_rows_with_midi_input) {
	std::vector<project::ClipId> clips;
	for (const ClipArray* list : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (const ::Clip* clip : *list) {
			if (clip->output == &old) {
				clips.push_back(project::ClipId{clip->id()});
			}
		}
	}
	(void)song.live.parked.unpark(song, now); // listed in old's place below
	song.replaceInstrument(&old, &now, keep_rows_with_midi_input, ::Song::ReplacedOutput::HandedIn);
	// The clips' records name the track they moved to: the stage finds each on its output already
	RecordOperation operation{song};
	for (const project::ClipId clip : clips) {
		clip_writes::set_track(song, clip, project::TrackId{now.id().value_or(0)}, keep_rows_with_midi_input);
	}
}

void replace_track_with_audio(::Song& song, ::Output& old, ::AudioOutput& now) {
	(void)song.live.parked.unpark(song, now); // listed in old's place below
	song.replaceOutputLowLevel(&now, &old, ::Song::ReplacedOutput::HandedIn);
}

} // namespace deluge::model
