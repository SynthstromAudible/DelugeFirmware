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
#include "model/topology/track_plays.h"

#include "definitions_cxx.hpp"
#include "model/drum/drum.h"
#include "model/output.h"
#include "model/project_bridge/arp_bridge.h"
#include "model/song/song.h"
#include "processing/audio_output.h"
#include "project/cv_mode.h"
#include "project/doc_drum.h"
#include "project/doc_output.h"

import std.compat;

namespace deluge::model {

namespace {

/// @brief Whether an audio track @p audio's record monitors @p output: it plays in a sampler or looper mode and
///        records from @p output.
bool monitors(const ::Output& audio, const ::Output& output) {
	const project::DocOutput* record = audio.doc();
	if (audio.type != OutputType::AUDIO || &audio == &output || record == nullptr) {
		return false;
	}
	const project::AudioSettings& settings = *record->audio;
	return static_cast<AudioOutputMode>(settings.audio_mode) != AudioOutputMode::player
	       && settings.recording_from_output_id.has_value() && settings.recording_from_output_id == output.id();
}

} // namespace

ArpeggiatorSettings new_row_arp(DrumType type) {
	ArpeggiatorSettings arp;
	if (type == DrumType::GATE) {
		arp.numOctaves = 1; // GateDrum's
	}
	return arp;
}

OutputPlays plays_from_records(::Song& song, const ::Output& output) {
	OutputPlays plays;
	const project::DocOutput* record = output.doc();
	if (record == nullptr) {
		return plays;
	}
	for (const ::Output* other = song.live.media.first_output; other != nullptr; other = other->next) {
		if (monitors(*other, output)) {
			plays.monitored = true;
			break;
		}
	}
	const project::OutputDevice& device = *record->device;
	switch (output.type) {
	case OutputType::MIDI_OUT:
		plays.channel = device.channel;
		plays.collapse_aftertouch = device.collapse_aftertouch;
		plays.collapse_mpe = device.collapse_mpe;
		plays.output_mpe_y = device.output_mpe_y;
		break;
	case OutputType::CV:
		plays.channel = device.channel;
		plays.cv = project::cv_play_modes(device.channel, device.cv2_source);
		break;
	case OutputType::AUDIO: {
		const project::AudioSettings& audio = *record->audio;
		plays.input_channel = static_cast<AudioInputChannel>(audio.input_channel);
		plays.audio_mode = audio.audio_mode;
		plays.recording_from =
		    audio.recording_from_output_id ? song.outputForId(*audio.recording_from_output_id) : nullptr;
		break;
	}
	default:
		break;
	}
	return plays;
}

DrumPlays plays_from_records(const ::Drum& drum) {
	DrumPlays plays;
	const project::DocDrum* record = drum.doc();
	ArpeggiatorSettings arp = new_row_arp(drum.type);
	if (record != nullptr) {
		plays.channel = record->identity->channel;
		plays.note = record->identity->note;
		if (record->arp) {
			bridge::applyArpRecord(arp, *record->arp, drum.type != DrumType::SOUND);
		}
	}
	plays.arp = arp;
	return plays;
}

} // namespace deluge::model
