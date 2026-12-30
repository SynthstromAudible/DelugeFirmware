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
#include "libdeluge/system.h"
#include "model/drum/drum.h"
#include "model/output.h"
#include "model/project_bridge/arp_bridge.h"
#include "model/song/song.h"
#include "model/topology/drum_plays.h"
#include "model/topology/output_plays.h"
#include "model/topology/track_table.h"
#include "modulation/arpeggiator.h"
#include "processing/audio_output.h"
#include "project/cv_mode.h"
#include "project/doc_drum.h"
#include "project/doc_output.h"
#include "project/drum_type.h"

import std.compat;

namespace deluge::model {

namespace {

/// @brief The track @p output's record names as its source: an audio track's, resolved in @p song; null for any other.
::Output* named_source(::Song& song, const ::Output& output) {
	const project::DocOutput* record = output.doc();
	if (output.type != OutputType::AUDIO || record == nullptr || !record->audio->recording_from_output_id) {
		return nullptr;
	}
	return song.outputForId(*record->audio->recording_from_output_id);
}

/// @brief The source @p audio's record names, where the engine may record from it (AudioOutput::canRecordFrom, by the
///        records' chain): not a MIDI or CV track, and no cycle back to @p audio nor a chain past kMaxRecordFromChain.
::Output* recorded_source(::Song& song, const ::Output& audio) {
	::Output* const source = named_source(song, audio);
	if (source == nullptr || source->type == OutputType::MIDI_OUT || source->type == OutputType::CV) {
		return nullptr;
	}
	const ::Output* link = source;
	for (int32_t depth = 0; link != nullptr; ++depth) {
		if (link == &audio || depth >= AudioOutput::kMaxRecordFromChain) {
			return nullptr;
		}
		link = named_source(song, *link);
	}
	return source;
}

/// @brief Whether an audio track @p audio's record monitors @p output: it plays in a sampler or looper mode and
///        records from @p output.
bool monitors(::Song& song, const ::Output& audio, const ::Output& output) {
	const project::DocOutput* record = audio.doc();
	if (audio.type != OutputType::AUDIO || record == nullptr) {
		return false;
	}
	return static_cast<AudioOutputMode>(record->audio->audio_mode) != AudioOutputMode::player
	       && recorded_source(song, audio) == &output;
}

} // namespace

ArpeggiatorSettings new_row_arp(DrumType type) {
	ArpeggiatorSettings arp{ArpeggiatorSettings::UndrawnPattern{}};
	if (type == DrumType::GATE) {
		arp.numOctaves = deluge::project::kGateRowArpOctaves;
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
		if (monitors(song, *other, output)) {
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
		plays.recording_from = recorded_source(song, output);
		break;
	}
	default:
		break;
	}
	return plays;
}

ArpeggiatorSettings recorded_arp(const ::Drum& drum) {
	ArpeggiatorSettings arp = new_row_arp(drum.type);
	const project::DocDrum* record = drum.doc();
	if (record != nullptr && record->arp) {
		bridge::applyArpRecord(arp, *record->arp, drum.type != DrumType::SOUND);
	}
	return arp;
}

DrumPlays plays_from_records(const ::Drum& drum) {
	DrumPlays plays;
	const project::DocDrum* record = drum.doc();
	const ArpeggiatorSettings arp = recorded_arp(drum);
	if (record != nullptr) {
		plays.channel = record->identity->channel;
		plays.note = record->identity->note;
		if (record->arp && record->arp->generated) {
			plays.generated = static_cast<const ArpGeneratedState&>(arp);
		}
	}
	plays.arp = arp;
	return plays;
}

namespace {
/// Whether an output's or a drum's record was written since the last table was built.
std::atomic<bool> g_plays_written{false};
} // namespace

void note_plays_written() noexcept {
	g_plays_written.store(true, std::memory_order_relaxed);
}

void note_plays_built(const ::Song& song) noexcept {
	if (&song == currentSong) {
		g_plays_written.store(false, std::memory_order_relaxed);
	}
}

bool records_changed(const ::Song& song) noexcept {
	return g_plays_written.load(std::memory_order_relaxed) && newest_tracks(song) != nullptr;
}

} // namespace deluge::model

void Output::seedPlayed(::Song& song) {
	const deluge::model::OutputPlays plays = deluge::model::plays_from_records(song, *this);
	const AudioExcludedSection section; // the render may already reach the output
	playFrom(plays);
}

void Drum::seedPlayed() {
	const deluge::model::DrumPlays plays = deluge::model::plays_from_records(*this);
	const AudioExcludedSection section; // the render may already reach the drum
	playFrom(plays);
}
