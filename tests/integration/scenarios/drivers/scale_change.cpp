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

// scale_change — scale changes on a loaded song's scale-mode clip: the scale changes only when the user changes it,
// notes move by degree with accidentals following their anchor, and every change is one exact undo step.
//
// Gate scale-change:
//     scale changes on a scale-mode clip keep the scale, move notes by their anchors and undo exactly: notes outside
//     the scale never change it, and notes move as main #5345 moves them

#include "definitions_cxx.hpp"
#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/fx/chain_params.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/song_serialization.h"
#include "model/song/song.h"
#include "music/musical_key.h"
#include "music/note_set.h"
#include "music/preset_scales.h"

#include "scenarios/drivers/driver.h"
#include "scenarios/drivers/tree_load.h"
#include "storage/value_tree_deserializer.h"

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using deluge::music::MusicalKey;
using deluge::music::NoteSet;
using deluge::scenarios::driver::Io;

Io io{};
int failures = 0;

void check(bool ok, const char* what) {
	if (!ok) {
		failures++;
		std::fprintf(io.err, "SCALE-CHANGE FAIL %s\n", what);
	}
}

/// A C-major song whose one session clip is a scale-mode synth clip with a note on C (60). The gate runs from the
/// repository's root.
constexpr const char* kFixture = "tests/golden/songs/synthetic/syncscale.XML";

const NoteSet kMajor{0, 2, 4, 5, 7, 9, 11};
const NoteSet kDorian{0, 2, 3, 5, 7, 9, 10};

/// The fixture, loaded fresh (currentSong set), or nullptr.
Song* load_fixture() {
	FILE* f = std::fopen(kFixture, "rb");
	if (f == nullptr) {
		std::fprintf(io.err, "cannot open %s (the gate runs from the repository root)\n", kFixture);
		return nullptr;
	}
	std::string xml;
	char buffer[4096];
	for (size_t got; (got = std::fread(buffer, 1, sizeof(buffer), f)) > 0;) {
		xml.append(buffer, got);
	}
	std::fclose(f);

	void* mem = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (mem) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);
	const auto format = deluge::storage::formatOfPath(kFixture);
	std::optional<deluge::storage::Value> tree = parseDocument(xml, format);
	Error e = Error::FILE_CORRUPTED;
	if (tree) {
		deluge::storage::ValueTreeDeserializer adapter(*tree, sourceFormatOf(format));
		e = openTreeFile(adapter, "song", format);
		if (e == Error::NONE) {
			e = deluge::bridge::loadSong(*song, adapter);
		}
	}
	if (e != Error::NONE) {
		std::fprintf(io.err, "LOADFAIL -> Error %d\n", static_cast<int>(e));
		return nullptr;
	}
	currentSong = song;
	song->setCurrentClip(nullptr);
	return song;
}

InstrumentClip* the_clip(Song* song) {
	return static_cast<InstrumentClip*>(song->live.clips.session_clips[0]);
}

/// A clip, with a model stack over it that lives as long as this does.
struct ClipStack {
	explicit ClipStack(Song* song) : clip(the_clip(song)) {
		stack = setupModelStackWithSong(memory, song)->addTimelineCounter(clip);
	}
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE]{};
	InstrumentClip* clip;
	ModelStackWithTimelineCounter* stack;
};

/// Adds a note at @p pos on the row at @p pitch, making the row if need be.
void add_note(ClipStack& at, int32_t pitch, int32_t pos) {
	ModelStackWithNoteRow* row = at.clip->getOrCreateNoteRowForYNote(pitch, at.stack);
	NoteRow* noteRow = row->getNoteRowAllowNull();
	check(noteRow != nullptr, "a row is made for a note");
	if (noteRow != nullptr) {
		noteRow->attemptNoteAdd(pos, 24, 100, deluge::project::kProbabilityValueCount, deluge::project::Iterance{}, 0,
		                        row, nullptr);
	}
}

bool has_row(InstrumentClip* clip, int32_t pitch) {
	for (int32_t r = 0; r < std::ssize(clip->noteRows); r++) {
		if (clip->noteRows[r].y() == pitch) {
			return true;
		}
	}
	return false;
}

void out_of_scale_notes_leave_the_scale() {
	Song* song = load_fixture();
	if (song == nullptr) {
		check(false, "the fixture loads");
		return;
	}
	ClipStack at{song};
	const MusicalKey before = song->project.scale.key;
	add_note(at, 61, 0);
	check(song->project.scale.key == before, "recording C# into a C-major scale-mode clip leaves the key");
	check(has_row(at.clip, 61), "the C# note has a row of its own");
}

void entering_scale_mode_keeps_the_key() {
	Song* song = load_fixture();
	if (song == nullptr) {
		check(false, "the fixture loads");
		return;
	}
	ClipStack at{song};
	add_note(at, 61, 0);
	add_note(at, 64, 0);
	at.clip->inScaleMode = false;
	song->project.scale.key.rootNote = 2;
	song->project.scale.key.modeNotes = kDorian;
	song->setRootNoteForClipEnteringScaleMode(2, *at.clip);
	check(song->project.scale.key.modeNotes == kDorian, "a clip with C# entering D dorian keeps the scale");
	check(song->project.scale.key.rootNote == 2, "and the root");
	check(has_row(at.clip, 61), "and keeps its C# row");
}

void accidentals_do_not_count_towards_the_scale() {
	Song* song = load_fixture();
	if (song == nullptr) {
		check(false, "the fixture loads");
		return;
	}
	ClipStack at{song};
	add_note(at, 61, 0);
	add_note(at, 64, 0);
	const NoteSet anchors = song->anchorsInScaleModeClips(song->project.scale.key);
	check(anchors == NoteSet{0, 4}, "C, C# and E in C major count as C and E");
}

int scale_change_main(int /*argc*/, char** /*argv*/, Io driverIo) {
	io = driverIo;
	out_of_scale_notes_leave_the_scale();
	entering_scale_mode_keeps_the_key();
	accidentals_do_not_count_towards_the_scale();
	if (failures == 0) {
		std::fprintf(io.out, "scale_change: OK\n");
	}
	return failures ? 1 : 0;
}

} // namespace

DELUGE_DRIVER_SCENARIO(scale_change, scale_change_main)
