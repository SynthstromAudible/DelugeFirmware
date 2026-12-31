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

/// @file
/// @brief The plays cases: what the render's take of a track table costs (model::apply_plays over 20 tracks, four of
/// them kits of 16 rows), and what a MIDI and a CV track's post-arp note-on and note-off cost on the render tier,
/// where they read the track's settings. The cases' own code runs from SDRAM (PLACE_SDRAM_TEXT), so the bench image
/// keeps its SRAM heap; what they time is the render's, in SRAM.

#include "bench/cases.h"
#include "board_config.h" // PLACE_SDRAM_TEXT
#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/drum/midi_drum.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/topology/drum_plays.h"
#include "model/topology/output_plays.h"
#include "model/topology/track_plays.h"
#include "model/topology/track_table.h"
#include "modulation/arpeggiator.h"
#include "processing/engines/cv_engine.h"
#include "storage/storage_manager.h"

import std.compat;

namespace deluge::bench {
namespace {

/// The tracks the take's table holds.
constexpr std::size_t kPlaysTracks = 20;
/// How many of them are kits.
constexpr std::size_t kPlaysKits = 4;
/// The rows each kit holds.
constexpr std::size_t kPlaysKitRows = 16;
/// The note the note case plays.
constexpr int32_t kPlaysNote = 60;

/// @brief The take case's two tables over the same outputs and rows: the second differs from the first in one track's
///        channel and one row's note, as a pass that wrote one setting of each stages it, and carries the first's
///        stamps for the rest, as a build does. Every row holds generated values, as a loaded song's rows whose file
///        locked them. The take alternates the tables.
struct PlaysRig {
	std::array<model::TrackTable, 2> tables;
};

/// @return The take case's rig, made once and kept between cases; null for no memory. The outputs are MIDI tracks of
///         no song: a take copies plays into whatever output and row its table names, whatever their type.
PLACE_SDRAM_TEXT PlaysRig* plays_rig() {
	static PlaysRig* rig = []() -> PlaysRig* {
		void* memory = deluge::memory::alloc_fast(sizeof(PlaysRig), alignof(PlaysRig));
		if (memory == nullptr) {
			return nullptr;
		}
		auto* made = new (memory) PlaysRig{};
		uint32_t stamp = 0;
		for (std::size_t t = 0; t < kPlaysTracks; ++t) {
			Instrument* output = StorageManager::createNewNonAudioInstrument(OutputType::MIDI_OUT, 0, 0);
			if (output == nullptr) {
				return nullptr;
			}
			model::TrackEntry entry;
			entry.runtime = output;
			entry.plays.channel = static_cast<int32_t>(t % 16);
			entry.plays_stamp = ++stamp;
			if (t < kPlaysKits) {
				for (std::size_t r = 0; r < kPlaysKitRows; ++r) {
					void* drum_memory = deluge::memory::alloc_fast(sizeof(MIDIDrum), alignof(MIDIDrum));
					if (drum_memory == nullptr) {
						return nullptr;
					}
					entry.rows.push_back(new (drum_memory) MIDIDrum());
					model::DrumPlays row;
					row.channel = static_cast<uint8_t>(t);
					row.note = static_cast<uint8_t>(36 + r);
					ArpGeneratedState generated;
					generated.lockedNoteProbabilityValues.fill(static_cast<int8_t>(r));
					row.generated = generated;
					entry.row_plays.push_back(row);
					entry.row_stamps.push_back(++stamp);
				}
			}
			made->tables[0].tracks.push_back(entry);
		}
		made->tables[1] = made->tables[0];
		made->tables[1].tracks.back().plays.channel += 1;
		made->tables[1].tracks.back().plays_stamp = ++stamp;
		made->tables[1].tracks.front().row_plays.back().note += 1;
		made->tables[1].tracks.front().row_stamps.back() = ++stamp;
		return made;
	}();
	return rig;
}

/// @brief The note case's two tracks: a MIDI and a CV track of no song, made once. The CV's gate is held special, so
///        its notes are played but sent nowhere (the bench runs before the timed outputs start).
struct NoteTracks {
	MIDIInstrument* midi{nullptr};
	CVInstrument* cv{nullptr};
};

PLACE_SDRAM_TEXT NoteTracks& note_tracks() {
	static NoteTracks tracks = []() -> NoteTracks {
		NoteTracks made;
		made.midi =
		    static_cast<MIDIInstrument*>(StorageManager::createNewNonAudioInstrument(OutputType::MIDI_OUT, 0, 0));
		made.cv = static_cast<CVInstrument*>(StorageManager::createNewNonAudioInstrument(OutputType::CV, 0, 0));
		if (made.cv != nullptr) {
			cvEngine.gateChannels[made.cv->getPitchChannel()].mode = GateType::SPECIAL;
		}
		return made;
	}();
	return tracks;
}

/// @brief The note case's block: a MIDI track's post-arp note-on and note-off, then a CV track's, on the render tier.
[[gnu::noinline]] PLACE_SDRAM_TEXT void play_note_pairs(NoteTracks& tracks) {
	ArpNote note;
	note.velocity = 100;
	NonAudioInstrument& midi = *tracks.midi; // the arp's call, through the base that makes it
	deluge::memory::noteRenderBlock(true);
	midi.noteOnPostArp(kPlaysNote, &note, 0);
	midi.noteOffPostArp(kPlaysNote, note.outputMemberChannel[0], 64, 0);
	tracks.cv->noteOnPostArp(kPlaysNote, &note, 0);
	tracks.cv->noteOffPostArp(kPlaysNote, note.outputMemberChannel[0], 64, 0);
	deluge::memory::noteRenderBlock(false);
}

} // namespace

PLACE_SDRAM_TEXT void PlaysTakeCase::setup(std::size_t /*n*/) {
	(void)plays_rig();
}

PLACE_SDRAM_TEXT void PlaysTakeCase::block(std::size_t /*n*/) {
	PlaysRig* rig = plays_rig();
	if (rig == nullptr) {
		return;
	}
	deluge::memory::noteRenderBlock(true);
	model::apply_plays(rig->tables[taken_ & 1]);
	deluge::memory::noteRenderBlock(false);
	++taken_;
}

PLACE_SDRAM_TEXT void MidiNotePlaysCase::setup(std::size_t /*n*/) {
	(void)note_tracks();
}

PLACE_SDRAM_TEXT void MidiNotePlaysCase::block(std::size_t /*n*/) {
	NoteTracks& tracks = note_tracks();
	if (tracks.midi == nullptr || tracks.cv == nullptr) {
		return;
	}
	play_note_pairs(tracks);
	++played_;
}

} // namespace deluge::bench
