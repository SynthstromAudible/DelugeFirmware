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

#ifdef DELUGE_HOST

#include "definitions_cxx.hpp"
#include "model/drum/drum.h"
#include "model/drum/midi_drum.h"
#include "model/drum/non_audio_drum.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/drum_plays.h"
#include "model/topology/output_plays.h"
#include "processing/audio_output.h"
#include "util/misc.h"

import std.compat;

namespace deluge::model {

namespace {

/// @brief Each value of @p a and @p b by name, for a mismatch to name the first that differs.
template <typename F>
void each_output_value(const OutputPlays& a, const OutputPlays& b, F&& differs) {
	differs("monitored", a.monitored == b.monitored);
	differs("channel", a.channel == b.channel);
	differs("collapse_aftertouch", a.collapse_aftertouch == b.collapse_aftertouch);
	differs("collapse_mpe", a.collapse_mpe == b.collapse_mpe);
	differs("output_mpe_y", a.output_mpe_y == b.output_mpe_y);
	differs("cv", a.cv == b.cv);
	differs("input_channel", a.input_channel == b.input_channel);
	differs("audio_mode", a.audio_mode == b.audio_mode);
	differs("recording_from", a.recording_from == b.recording_from);
}

template <typename F>
void each_drum_value(const DrumPlays& a, const DrumPlays& b, F&& differs) {
	differs("channel", a.channel == b.channel);
	differs("note", a.note == b.note);
	differs("arp.preset", a.arp.preset == b.arp.preset);
	differs("arp.mode", a.arp.mode == b.arp.mode);
	differs("arp.kit_arp", a.arp.includeInKitArp == b.arp.includeInKitArp);
	differs("arp.octave_mode", a.arp.octaveMode == b.arp.octaveMode);
	differs("arp.note_mode", a.arp.noteMode == b.arp.noteMode);
	differs("arp.num_octaves", a.arp.numOctaves == b.arp.numOctaves);
	differs("arp.step_repeat", a.arp.numStepRepeats == b.arp.numStepRepeats);
	differs("arp.chord_type", a.arp.chordTypeIndex == b.arp.chordTypeIndex);
	differs("arp.sync_level", a.arp.syncLevel == b.arp.syncLevel);
	differs("arp.sync_type", a.arp.syncType == b.arp.syncType);
	differs("arp.randomizer_lock", a.arp.randomizerLock == b.arp.randomizerLock);
	differs("arp.mpe_velocity", a.arp.mpeVelocity == b.arp.mpeVelocity);
	differs("arp.host_values", a.arp.host_values == b.arp.host_values);
}

} // namespace

OutputPlays plays_from_engine(::Output& output) {
	OutputPlays plays;
	plays.monitored = !output.shouldRenderInSong();
	switch (output.type) {
	case OutputType::MIDI_OUT: {
		auto& midi = static_cast<MIDIInstrument&>(output);
		plays.channel = midi.getChannel();
		plays.collapse_aftertouch = midi.collapsesAftertouch();
		plays.collapse_mpe = midi.collapsesMpe();
		plays.output_mpe_y = static_cast<uint8_t>(midi.mpeYCc());
		break;
	}
	case OutputType::CV: {
		auto& cv = static_cast<CVInstrument&>(output);
		plays.channel = cv.getChannel();
		plays.cv = cv.playModes();
		break;
	}
	case OutputType::AUDIO: {
		auto& audio = static_cast<AudioOutput&>(output);
		plays.input_channel = audio.playedInputChannel();
		plays.audio_mode = static_cast<uint8_t>(util::to_underlying(audio.playedMode()));
		plays.recording_from = audio.getOutputRecordingFrom();
		break;
	}
	default:
		break;
	}
	return plays;
}

DrumPlays plays_from_engine(::Drum& drum) {
	DrumPlays plays;
	if (drum.type == DrumType::MIDI || drum.type == DrumType::GATE) {
		plays.channel = static_cast<NonAudioDrum&>(drum).channel();
	}
	if (drum.type == DrumType::MIDI) {
		plays.note = static_cast<MIDIDrum&>(drum).note();
	}
	plays.arp = drum.arpSettings;
	return plays;
}

std::vector<PlaysMismatch> audit_plays(::Song& song) {
	std::vector<PlaysMismatch> mismatches;
	for (::Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		const std::string owner = std::format("output {}", output->id().value_or(0));
		if (output->doc() == nullptr) {
			mismatches.push_back({owner, "record"}); // the render would play the defaults
		}
		else {
			each_output_value(plays_from_records(song, *output), plays_from_engine(*output),
			                  [&](std::string_view field, bool same) {
				                  if (!same) {
					                  mismatches.push_back({owner, std::string{field}});
				                  }
			                  });
		}
		if (output->type != OutputType::KIT) {
			continue;
		}
		for (::Drum* drum : static_cast<::Kit*>(output)->drums()) {
			const std::string row = std::format("drum {}", drum->id().value_or(0));
			if (drum->doc() == nullptr) {
				mismatches.push_back({row, "record"});
				continue;
			}
			each_drum_value(plays_from_records(*drum), plays_from_engine(*drum),
			                [&](std::string_view field, bool same) {
				                if (!same) {
					                mismatches.push_back({row, std::string{field}});
				                }
			                });
		}
	}
	return mismatches;
}

} // namespace deluge::model

extern "C" uint32_t deluge_plays_record_audit(const char* scene) {
	if (currentSong == nullptr) {
		std::printf("PLAYS-RECORD-AUDIT %s mismatch=0 first=none\n", scene);
		return 0;
	}
	const std::vector<deluge::model::PlaysMismatch> found = deluge::model::audit_plays(*currentSong);
	const std::string first = found.empty() ? std::string{"none"} : found.front().owner + ":" + found.front().field;
	std::printf("PLAYS-RECORD-AUDIT %s mismatch=%u first=%s\n", scene, static_cast<unsigned>(found.size()),
	            first.c_str());
	for (const deluge::model::PlaysMismatch& m : found) {
		std::printf("PLAYS-RECORD-MISMATCH %s %s:%s\n", scene, m.owner.c_str(), m.field.c_str());
	}
	return static_cast<uint32_t>(found.size());
}

#endif
