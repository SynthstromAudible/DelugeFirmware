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
// Gate app-asan-scale-change:
//     the scale-change gate's checks, on a host app built with AddressSanitizer and UBSan and the allocator's heap
//     poisoning: rows a merge takes out live in the undo, and a restore puts them back, so a row freed under either
//     would read freed memory
//
// Gate scale-change:
//     scale changes on a scale-mode clip keep the scale, move notes by their anchors and undo exactly: notes outside
//     the scale never change it, and notes move as main #5345 moves them

#include "definitions_cxx.hpp"
#include "io/midi/midi_transpose.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/note_regrouper.h"
#include "model/edits/change_scale.h"
#include "model/edits/record_pairs.h"
#include "model/edits/scale_change_request.h"
#include "model/fx/chain_params.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/song_serialization.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/playback_handler.h"
#include "playback/render_requests.h"
#include "project/clip_address.h"
#include "project/iterance.h"
#include "project/lane_write_scope.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"
#include "scenarios/drivers/driver.h"
#include "scenarios/drivers/tree_load.h"
#include "storage/document_format.h"
#include "storage/value_tree_deserializer.h"
#include "support/current_song.h"

#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

import deluge.music.key_change;

namespace {

using deluge::music::Key;
using deluge::music::PitchClassSet;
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

const PitchClassSet kMajor{0, 2, 4, 5, 7, 9, 11};
const PitchClassSet kDorian{0, 2, 3, 5, 7, 9, 10};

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
	std::optional<deluge::serialization::Value> tree = parseDocument(xml, format);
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
	deluge::test::make_current(song);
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
	ClipStack(const ClipStack&) = delete; // the stack points into this object's own memory
	ClipStack& operator=(const ClipStack&) = delete;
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
		                        row);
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
	const Key before = song->project.scale.key;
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
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		at.clip->set_in_scale_mode(false);
	}
	song->project.scale.key.root = 2;
	song->project.scale.key.mode = kDorian;
	song->setRootNoteForClipEnteringScaleMode(2, *at.clip);
	check(song->project.scale.key.mode == kDorian, "a clip with C# entering D dorian keeps the scale");
	check(song->project.scale.key.root == 2, "and the root");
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
	const PitchClassSet anchors = song->anchorsInScaleModeClips(song->project.scale.key);
	check(anchors == PitchClassSet{0, 4}, "C, C# and E in C major count as C and E");
}

/// A row as compared: its pitch, and each note's pos and stored marker byte.
struct RowShape {
	int32_t y;
	std::vector<std::pair<int32_t, int8_t>> notes;
	bool operator==(const RowShape&) const = default;
};

std::vector<RowShape> shape_of(InstrumentClip* clip) {
	std::vector<RowShape> rows;
	for (int32_t r = 0; r < std::ssize(clip->noteRows); r++) {
		RowShape row{.y = clip->noteRows[r].y(), .notes = {}};
		for (const Note& note : clip->noteRows[r].notes()) {
			row.notes.emplace_back(note.pos, note.anchor.byte());
		}
		rows.push_back(std::move(row));
	}
	return rows;
}

void print_shape(const char* label, const std::vector<RowShape>& rows) {
	std::fprintf(io.err, "  %s:", label);
	for (const RowShape& row : rows) {
		std::fprintf(io.err, " [%d", static_cast<int>(row.y));
		for (const auto& [pos, marker] : row.notes) {
			std::fprintf(io.err, " %d/%d", static_cast<int>(pos), static_cast<int>(marker));
		}
		std::fprintf(io.err, "]");
	}
	std::fprintf(io.err, "\n");
}

void check_shape(const std::vector<RowShape>& expected, InstrumentClip* clip, const char* what) {
	const std::vector<RowShape> actual = shape_of(clip);
	check(actual == expected, what);
	if (actual != expected) {
		print_shape("expected", expected);
		print_shape("got", actual);
	}
}

/// The fixture with its C note removed and one note at pos 0 on each of @p pitches (currentSong), or null.
Song* clip_with(std::initializer_list<int32_t> pitches) {
	Song* song = load_fixture();
	if (song == nullptr) {
		check(false, "the fixture loads");
		return nullptr;
	}
	ClipStack at{song};
	while (std::ssize(at.clip->noteRows) > 0) {
		(void)at.clip->detachNoteRowAtIndex(0);
	}
	for (int32_t p : pitches) {
		add_note(at, p, 0);
	}
	return song;
}

void whole_rows_move_without_allocating() {
	Song* song = clip_with({60, 64, 67});
	if (song == nullptr) {
		return;
	}
	ClipStack at{song};
	const uint32_t before = deluge::memory::maskedAllocations();
	{
		deluge::memory::NoAllocationScope scope;
		song->rotateMusicalMode(1);
	}
	check(deluge::memory::maskedAllocations() == before, "rotating a clip without accidentals allocates nothing");
	check_shape({{60, {{0, 0}}}, {63, {{0, 0}}}, {67, {{0, 0}}}}, at.clip,
	            "C major rotated to dorian moves E to Eb, whole rows");
}

void an_accidental_round_trips_an_in_key_transpose() {
	Song* song = clip_with({60, 61});
	if (song == nullptr) {
		return;
	}
	ClipStack at{song};
	const std::vector<RowShape> start = shape_of(at.clip);
	song->transposeAllScaleModeClips(2, false);
	song->transposeAllScaleModeClips(-2, false);
	check_shape(start, at.clip, "C and C# transposed up two degrees in key and back are as they were");
	check(song->project.scale.key.root == 0, "and the root is C again");
}

void major_to_pentatonic_and_back_never_refuses() {
	Song* song = clip_with({60, 61, 62, 64, 65, 67, 69, 71});
	if (song == nullptr) {
		return;
	}
	ClipStack at{song};
	const std::vector<RowShape> start = shape_of(at.clip);
	check(song->setScaleNotes(PitchClassSet{0, 3, 5, 7, 10}), "major to pentatonic minor is not refused");
	check(song->setScaleNotes(kMajor), "and back");
	check_shape(start, at.clip, "every note is back where it was");
}

void sharpening_a_degree_keeps_accidentals_pitch() {
	Song* song = clip_with({65, 66});
	if (song == nullptr) {
		return;
	}
	ClipStack at{song};
	const std::vector<RowShape> start = shape_of(at.clip);
	// Both notes at pos 0 would collide on one row: move the F# note along
	NoteRow& f_sharp = at.clip->noteRows[1];
	f_sharp.write_notes()[0].pos = 48;
	const std::vector<RowShape> spread = shape_of(at.clip);
	song->changeMusicalMode(3, 1);
	check_shape({{66, {{0, 0}, {48, static_cast<int8_t>(-1)}}}}, at.clip,
	            "sharpening F merges its row into F#'s, the F# note marked as hanging off F");
	song->changeMusicalMode(3, -1);
	check_shape(spread, at.clip, "flattening it back splits the F# note out again");
	(void)start;
}

void a_merge_detaches_the_merged_away_row_whole() {
	Song* song = clip_with({65, 66});
	if (song == nullptr) {
		return;
	}
	ClipStack at{song};
	InstrumentClip* clip = at.clip;
	clip->noteRows[1].write_notes()[0].pos = 48;
	clip->noteRows[1].setMuted(true);
	clip->noteRows[1].setLoopLengthIfIndependent(96);
	const std::optional<deluge::project::NoteRowId> merged_id = clip->noteRows[1].row_id();
	std::vector<DetachedRow> detached;
	const deluge::music::ScaleChange sharpen = deluge::music::degree_change(kMajor, 3, 1);
	const auto restructured =
	    NoteRegrouper{*clip, at.stack}.regroup(sharpen, deluge::music::AccidentalHandling::KeepPitch, 0, &detached);
	check(restructured.has_value() && *restructured, "sharpening F restructures the rows");
	check(detached.size() == 1, "one row is merged away");
	if (detached.size() == 1) {
		check(detached[0].row.muted() && detached[0].row.loopLengthIfIndependent() == 96,
		      "the merged-away F# row keeps its mute and its own length");
		check(detached[0].row.docNoteRow_ == nullptr, "and is unbound from the document");
		check(merged_id.has_value() && detached[0].id == merged_id, "and keeps the id it held, for its undo");
	}
	check(std::ssize(clip->noteRows) == 1, "the F row survives, now on F#");
}

using deluge::edits::ChangeScale;
namespace scale = deluge::edits::scale;

/// Applies @p request as the UI does: one ChangeScale, in a step of its own.
Error change(Song* song, deluge::edits::ScaleChangeRequest request) {
	return deluge::edits::change_scale(*song, std::move(request));
}

int32_t undo_steps() {
	int32_t steps = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		steps++;
	}
	return steps;
}

void undo() {
	actionLogger.revert(BEFORE, false, false);
}

void redo() {
	actionLogger.revert(AFTER, false, false);
}

void undo_of_a_set_scale_is_exact() {
	Song* song = clip_with({60, 61, 62, 64, 65, 67, 69, 70, 71});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	ClipStack at{song};
	const std::vector<RowShape> start = shape_of(at.clip);
	check(change(song, scale::SetScale{PitchClassSet{0, 3, 5, 7, 10}}) == Error::NONE,
	      "setting pentatonic minor applies");
	const std::vector<RowShape> after = shape_of(at.clip);
	check(after != start, "and moves notes");
	check(undo_steps() == 1, "as one undo step");
	undo();
	check_shape(start, at.clip, "undo puts every row, note and marker back");
	check(song->project.scale.key.mode == kMajor, "and the major scale");
	redo();
	check_shape(after, at.clip, "redo moves them again");
	check(song->project.scale.key.mode == (PitchClassSet{0, 3, 5, 7, 10}), "to pentatonic minor");
	undo();
	check_shape(start, at.clip, "and a second undo is as exact as the first");
}

void undo_after_a_merge_brings_the_row_back_whole() {
	Song* song = clip_with({65, 66});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	ClipStack at{song};
	add_note(at, 65, 48);
	// The F# row: a note colliding with F's at 0 (dropped by the merge), one at 24, muted, with a length of its own
	add_note(at, 66, 24);
	NoteRow* f_sharp = nullptr;
	for (int32_t r = 0; r < std::ssize(at.clip->noteRows); r++) {
		if (at.clip->noteRows[r].y() == 66) {
			f_sharp = &at.clip->noteRows[r];
		}
	}
	check(f_sharp != nullptr, "the F# row is there");
	if (f_sharp == nullptr) {
		return;
	}
	f_sharp->setMuted(true);
	f_sharp->setLoopLengthIfIndependent(96);
	const std::vector<RowShape> start = shape_of(at.clip);
	check(change(song, scale::ChangeDegree{.y_visual_within_octave = 3, .by = 1}) == Error::NONE,
	      "sharpening F applies");
	check(std::ssize(at.clip->noteRows) == 1, "F's row merges into F#'s");
	undo();
	check_shape(start, at.clip, "undo brings back both rows and the note the merge dropped");
	bool restored = false;
	for (int32_t r = 0; r < std::ssize(at.clip->noteRows); r++) {
		const NoteRow& row = at.clip->noteRows[r];
		if (row.y() == 66) {
			restored = row.muted() && row.loopLengthIfIndependent() == 96 && row.docNoteRow_ != nullptr;
		}
	}
	check(restored, "the F# row is muted again, with its own length, bound to the document");
	redo();
	check(std::ssize(at.clip->noteRows) == 1, "redo merges them again");
	undo();
	check_shape(start, at.clip, "and undo splits them again");
}

void two_scale_changes_are_two_steps() {
	Song* song = clip_with({60, 64, 67});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	// The song is in major; the chord layout switches to major from dorian and back, as here from major to dorian
	check(change(song, scale::SetScale{kDorian}) == Error::NONE, "a switch to dorian applies");
	check(change(song, scale::SetScale{kMajor}) == Error::NONE, "and the switch back to major");
	check(undo_steps() == 2, "as two undo steps");
	undo();
	check(song->project.scale.key.mode == kDorian, "one undo leaves dorian");
	undo();
	check(song->project.scale.key.mode == kMajor, "and the second the major scale before it");
}

void a_root_change_and_entering_scale_mode_undo() {
	Song* song = clip_with({60, 61, 64});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	ClipStack at{song};
	const int16_t root = song->project.scale.key.root;
	check(change(song, scale::ChangeRoot{.root = 2, .clip_keeping_scroll = std::nullopt}) == Error::NONE,
	      "a root change applies");
	check(song->project.scale.key.root == 2, "to D");
	undo();
	check(song->project.scale.key.root == root, "undo puts the root back");

	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		at.clip->set_in_scale_mode(false);
	}
	const deluge::project::ClipAddress address{.clip_id = at.clip->id()};
	check(change(song, scale::EnterScaleMode{.clip = address, .root = 0}) == Error::NONE,
	      "entering scale mode applies");
	check(at.clip->in_scale_mode(), "the clip is in scale mode");
	undo();
	check(!at.clip->in_scale_mode(), "undo takes it out again");
}

void at_the_undo_limit_older_steps_go() {
	Song* song = clip_with({60, 61, 62, 64, 65, 67, 69, 71});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	ClipStack at{song};
	actionLogger.set_budget_for_test(1);
	check(change(song, scale::SetScale{PitchClassSet{0, 2, 3, 5, 7, 8, 10}}) == Error::NONE, "a first change applies");
	const std::vector<RowShape> before = shape_of(at.clip);
	check(change(song, scale::SetScale{PitchClassSet{0, 3, 5, 7, 10}}) == Error::NONE,
	      "a big change at the limit applies");
	actionLogger.enforce_budget();
	check(undo_steps() == 1, "the older step is dropped, the newest kept");
	undo();
	check_shape(before, at.clip, "and the newest still undoes exactly");
	actionLogger.reset_budget_for_test();
}

void with_no_room_for_its_undo_the_change_applies_and_history_goes() {
	Song* song = clip_with({60, 61, 64});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	check(change(song, scale::SetScale{kDorian}) == Error::NONE, "an earlier change applies");
	// The step's record of the change's pairs (the key's and the rows'): the noted copies are made before it
	deluge::memory::failNextAllocationOfSize(sizeof(deluge::edits::RecordPairs));
	check(change(song, scale::SetScale{PitchClassSet{0, 3, 5, 7, 10}}) == Error::NONE,
	      "a change with no room for its undo");
	check(!deluge::memory::allocationFailurePending(), "whose record found no room");
	check(song->project.scale.key.mode == (PitchClassSet{0, 3, 5, 7, 10}), "still applies");
	check(actionLogger.history_broken(), "and breaks the history");
	actionLogger.settle();
	check(undo_steps() == 0, "which the next safe point drops, so no older step replays onto moved rows");
}

void a_transpose_from_the_render_lands_off_it() {
	Song* song = clip_with({60, 61, 64});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	ClipStack at{song};
	MIDITranspose::controlMethod = MIDITransposeControlMethod::INKEY;
	const std::vector<RowShape> start = shape_of(at.clip);
	const uint32_t renderAllocations = deluge::memory::audioTierAllocations();
	{
		deluge::memory::RenderBlock block;
		MIDITranspose::doTranspose(true, 62);
	}
	check(deluge::memory::audioTierAllocations() == renderAllocations,
	      "a MIDI transpose on the render allocates nothing");
	check_shape(start, at.clip, "and moves nothing there");
	deluge::playback::applyRenderRequests();
	check(shape_of(at.clip) != start, "the interaction tier applies it at its next request run");
	check(undo_steps() == 1, "as an undo step");
	undo();
	check_shape(start, at.clip, "which undoes exactly");
}

void a_run_of_transposes_is_one_undo_step() {
	Song* song = clip_with({60, 61, 62, 64, 65, 67, 69, 70, 71});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	ClipStack at{song};
	MIDITranspose::controlMethod = MIDITransposeControlMethod::INKEY;
	const std::vector<RowShape> start = shape_of(at.clip);
	const Key startKey = song->project.scale.key;
	const int32_t startColour = at.clip->colourOffset();
	constexpr int32_t kNotes[] = {62, 59, 64, 57, 65, 60, 67, 55, 69, 60};
	for (int32_t i = 0; i < 40; i++) {
		MIDITranspose::doTranspose(true, kNotes[i % 10]);
	}
	const std::vector<RowShape> end = shape_of(at.clip);
	const Key endKey = song->project.scale.key;
	check(undo_steps() == 1, "forty MIDI transposes in a row are one undo step");
	undo();
	check_shape(start, at.clip, "one undo puts every row, note and marker back as before the first");
	check(song->project.scale.key == startKey, "and the key");
	redo();
	check_shape(end, at.clip, "redo returns to after the last");
	check(song->project.scale.key == endKey, "and its key");
	undo();
	check(at.clip->colourOffset() == startColour, "and undo puts the clip's colour back where the transposes moved it");
}

void a_user_edit_breaks_a_run_of_transposes() {
	Song* song = clip_with({60, 64, 67});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	MIDITranspose::controlMethod = MIDITransposeControlMethod::INKEY;
	MIDITranspose::doTranspose(true, 62);
	// The in-key transpose rotated C major to D dorian: a major scale is a change, where dorian would be none (a change
	// that moves nothing opens no step, and the run goes on)
	check(change(song, scale::SetScale{kMajor}) == Error::NONE, "a scale change between transposes applies");
	MIDITranspose::doTranspose(true, 64);
	check(undo_steps() == 3, "transpose, edit, transpose are three undo steps");
}

void with_no_step_to_record_into_the_change_folds_into_the_newest() {
	Song* song = clip_with({60, 61, 64});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	ClipStack at{song};
	const std::vector<RowShape> start = shape_of(at.clip);
	const PitchClassSet start_mode = song->project.scale.key.mode;
	check(change(song, scale::SetScale{kDorian}) == Error::NONE, "an earlier change applies");
	const RecordingMode was = playbackHandler.recording;
	playbackHandler.recording = RecordingMode::ARRANGEMENT; // no step opens while recording to the arrangement
	check(change(song, scale::SetScale{PitchClassSet{0, 3, 5, 7, 10}}) == Error::NONE,
	      "a change with no step to record into applies");
	playbackHandler.recording = was;
	// Its pairs fold into the newest step, as every edit's do: that step's undo takes both changes back, so no step
	// replays onto moved rows
	check(!actionLogger.history_broken(), "and keeps the history");
	check(undo_steps() == 1, "folding into the newest step");
	undo();
	check(song->project.scale.key.mode == start_mode, "whose undo takes both changes' key back");
	check_shape(start, at.clip, "and both changes' rows");
}

void a_long_run_of_transposes_keeps_the_edits_before_it() {
	Song* song = clip_with({60, 61, 62, 64, 65, 67, 69, 70, 71});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	MIDITranspose::controlMethod = MIDITransposeControlMethod::INKEY;
	check(change(song, scale::SetScale{kDorian}) == Error::NONE, "a user's scale change applies");
	constexpr int32_t kNotes[] = {62, 59, 64, 57, 65, 60, 67, 55, 69, 60};
	for (int32_t i = 0; i < 2; i++) {
		MIDITranspose::doTranspose(true, kNotes[i]);
	}
	const size_t early = actionLogger.undo_memory_bytes();
	for (int32_t i = 2; i < 400; i++) {
		MIDITranspose::doTranspose(true, kNotes[i % 10]);
	}
	check(undo_steps() == 2, "four hundred transposes are one step after the user's change, which is still there");
	check(actionLogger.undo_memory_bytes() <= early * 2, "and the run's step does not grow with its length");
	undo();
	undo();
	check(song->project.scale.key.mode == kMajor, "undoing both returns to the scale before the user's change");
}

void an_undo_whose_redo_cannot_be_recorded_still_undoes() {
	Song* song = clip_with({60, 61, 64});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	ClipStack at{song};
	const std::vector<RowShape> start = shape_of(at.clip);
	check(change(song, scale::SetScale{PitchClassSet{0, 3, 5, 7, 10}}) == Error::NONE, "a change applies");
	deluge::memory::failNextAllocationOfSize(sizeof(deluge::edits::RecordPairs)); // the redo's record of the rows
	undo();
	check(!deluge::memory::allocationFailurePending(), "the undo's redo record found no room");
	check_shape(start, at.clip, "an undo with no room for its redo still puts everything back");
	check(actionLogger.history_broken(), "and breaks the history instead of stopping half way");
	actionLogger.settle();
}

void a_clip_out_of_scale_mode_is_not_copied() {
	Song* song = clip_with({});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	constexpr int32_t kNotes = 37;
	{
		ClipStack at{song};
		for (int32_t n = 0; n < kNotes; n++) {
			add_note(at, 60, n * 48);
		}
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			at.clip->set_in_scale_mode(false);
		}
	}
	deluge::memory::failNextAllocationOfSize(kNotes * sizeof(Note)); // what copying that clip's row would take
	check(change(song, scale::SetScale{kDorian}) == Error::NONE, "a scale change applies");
	check(!actionLogger.history_broken(), "and records its step: a clip out of scale mode is not copied");
	(void)deluge::memory::injectedAllocationFailure(kNotes * sizeof(Note)); // consume it if unused
}

void a_transpose_posted_before_a_song_change_is_dropped() {
	Song* first = clip_with({60, 64});
	if (first == nullptr) {
		return;
	}
	MIDITranspose::controlMethod = MIDITransposeControlMethod::INKEY;
	{
		deluge::memory::RenderBlock block;
		MIDITranspose::doTranspose(true, 62);
	}
	Song* second = clip_with({60, 64}); // now current
	if (second == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	ClipStack at{second};
	const std::vector<RowShape> start = shape_of(at.clip);
	deluge::playback::applyRenderRequests();
	check_shape(start, at.clip,
	            "a transpose the render posted for a song no longer current is not applied to the new one");
}

void an_octave_nudge_undoes_the_empty_rows_it_drops() {
	Song* song = clip_with({60});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	ClipStack at{song};
	(void)at.clip->getOrCreateNoteRowForYNote(122, at.stack); // an empty row an octave up carries off the top
	const std::vector<RowShape> start = shape_of(at.clip);
	check(change(song, scale::NudgeRows{.clip = {.clip_id = at.clip->id()}, .direction = 1, .by_octave = true})
	          == Error::NONE,
	      "an octave nudge applies");
	check(!has_row(at.clip, 122), "and drops the empty row it carries off the top");
	undo();
	check_shape(start, at.clip, "undo brings it back");
}

void a_merged_rows_expression_params_come_back() {
	Song* song = clip_with({65, 66});
	if (song == nullptr) {
		return;
	}
	actionLogger.deleteAllLogs();
	ClipStack at{song};
	at.clip->noteRows[1].write_notes()[0].pos = 48;
	ExpressionParamSet* expression = at.clip->noteRows[1].params().getOrCreateExpressionParamSet();
	check(expression != nullptr, "the F# row has expression params");
	if (expression == nullptr) {
		return;
	}
	{
		// Automated: its lane is what the step's pairs give back, and make its set again with
		const deluge::project::LaneWriteScope fresh{deluge::project::LaneWrite::Fresh};
		std::ignore = expression->docForParam(0)->write_nodes().insertSorted(12);
	}
	check(change(song, scale::ChangeDegree{.y_visual_within_octave = 3, .by = 1}) == Error::NONE,
	      "sharpening F applies");
	undo();
	bool back = false;
	for (int32_t r = 0; r < std::ssize(at.clip->noteRows); r++) {
		NoteRow& row = at.clip->noteRows[r];
		if (row.y() == 66) {
			ExpressionParamSet* restored = row.params().getExpressionParamSet();
			back = restored != nullptr && restored->docForParam(0)->nodes().size() == 1
			       && restored->docForParam(0)->nodes()[0].pos == 12;
		}
	}
	check(back, "undo brings back the merged-away row's expression params, its lane automated");
}

int scale_change_main(int /*argc*/, char** /*argv*/, Io driverIo) {
	io = driverIo;
	out_of_scale_notes_leave_the_scale();
	entering_scale_mode_keeps_the_key();
	accidentals_do_not_count_towards_the_scale();
	whole_rows_move_without_allocating();
	an_accidental_round_trips_an_in_key_transpose();
	major_to_pentatonic_and_back_never_refuses();
	sharpening_a_degree_keeps_accidentals_pitch();
	a_merge_detaches_the_merged_away_row_whole();
	undo_of_a_set_scale_is_exact();
	undo_after_a_merge_brings_the_row_back_whole();
	two_scale_changes_are_two_steps();
	a_root_change_and_entering_scale_mode_undo();
	at_the_undo_limit_older_steps_go();
	with_no_room_for_its_undo_the_change_applies_and_history_goes();
	a_transpose_from_the_render_lands_off_it();
	a_run_of_transposes_is_one_undo_step();
	a_user_edit_breaks_a_run_of_transposes();
	with_no_step_to_record_into_the_change_folds_into_the_newest();
	a_long_run_of_transposes_keeps_the_edits_before_it();
	an_undo_whose_redo_cannot_be_recorded_still_undoes();
	a_clip_out_of_scale_mode_is_not_copied();
	a_transpose_posted_before_a_song_change_is_dropped();
	an_octave_nudge_undoes_the_empty_rows_it_drops();
	a_merged_rows_expression_params_come_back();
	actionLogger.deleteAllLogs();
	if (failures == 0) {
		std::fprintf(io.out, "scale_change: OK\n");
	}
	return failures ? 1 : 0;
}

} // namespace

DELUGE_DRIVER_SCENARIO(scale_change, scale_change_main)
