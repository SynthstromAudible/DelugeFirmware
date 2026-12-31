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
/// @brief The long-row note cases: what the render's walk of a 2,000-note row and one insert and erase in its middle
/// cost, written over the engine's NoteVector, whichever container it names, so one source times both; what an
/// undo of a one-note insert in the row's record costs, put back note by note; and what playing the row once round in
/// a CV clip costs, as the render plays it.

#include "bench/cases.h"
#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/gate_drum.h"
#include "model/fx/chain_params.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/note/note_vector.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "playback/mode/session.h"
#include "processing/engines/cv_engine.h"
#include "project/doc_note_row.h"
#include "project/lane_write_scope.h"
#include "project/parts.h"
#include "project/shared.h"
#include "storage/storage_manager.h"

import std.compat;
import deluge.note_devices.arp.params;

namespace deluge::bench {
namespace {

/// How many notes the long row holds.
constexpr int32_t kLongRowNotes = 2000;
/// The ticks from one note's start to the next's.
constexpr int32_t kLongRowSpacing = 12;
/// The row's loop: one spacing per note.
constexpr int32_t kLongRowLoop = kLongRowNotes * kLongRowSpacing;
/// Where the insert case's note goes: between two notes in the middle of the row.
constexpr int32_t kMiddleKey = kLongRowLoop / 2 + kLongRowSpacing / 2;
/// The play case's row: its pitch.
constexpr int32_t kLongRowPitch = 60;

/// The index of the first note at or after @p key.
template <typename V>
int32_t first_at_or_after(const V& notes, int32_t key) {
	if constexpr (requires { notes.first_at_or_after(key); }) {
		return notes.first_at_or_after(key);
	}
	else {
		return notes.firstAtOrAfter(key);
	}
}

/// A note inserted at @p key: its index, or none for no memory.
template <typename V>
std::optional<int32_t> insert_sorted(V& notes, int32_t key) {
	if constexpr (requires { notes.insert_sorted(key); }) {
		const auto i = notes.insert_sorted(key);
		return i ? std::optional{*i} : std::nullopt;
	}
	else {
		const auto i = notes.insertSorted(key);
		return i ? std::optional{*i} : std::nullopt;
	}
}

/// The note at @p key erased.
template <typename V>
void delete_at_key(V& notes, int32_t key) {
	if constexpr (requires { notes.delete_at_key(key); }) {
		notes.delete_at_key(key);
	}
	else {
		notes.deleteAtKey(key);
	}
}

/// The long row, made once and kept between cases.
NoteVector& long_row() {
	static auto* row = new (deluge::memory::alloc_fast(sizeof(NoteVector), alignof(NoteVector))) NoteVector{};
	return *row;
}

/// A version of @p row as a step holds it: a share of its notes where the record has versions, else a whole copy.
template <typename R>
R version_of(const R& row) {
	if constexpr (requires { row.version(); }) {
		return row.version();
	}
	else {
		return row;
	}
}

/// What an undo of the pair @p before, @p after puts back on @p live: note by note where the record has parts, else
/// the whole row before (a copy, as a step holding a row's notes whole puts it back).
template <typename R>
std::size_t undone(const project::Shared<R>& before, const project::Shared<R>& after, const R& live) {
	if constexpr (requires(R& row) { row.parts(); }) {
		const std::expected<R, project::RestoreClash> back = project::restore3(*before, *after, live);
		return back ? back->notes.size() : 0;
	}
	else {
		const R back = *before;
		return back.notes.size();
	}
}

/// The long row's record, made once and kept between cases.
project::DocNoteRow& long_record() {
	static auto* record = new (deluge::memory::alloc_fast(sizeof(project::DocNoteRow), alignof(project::DocNoteRow)))
	    project::DocNoteRow{};
	return *record;
}

/// Fills @p notes with the long row's notes, if it holds none.
template <typename V>
void fill_long(V& notes) {
	if (!notes.empty()) {
		return;
	}
	for (int32_t n = 0; n < kLongRowNotes; ++n) {
		if (const std::optional<int32_t> i = insert_sorted(notes, n * kLongRowSpacing)) {
			notes[static_cast<std::size_t>(*i)].length = kLongRowSpacing / 2;
			notes[static_cast<std::size_t>(*i)].velocity = 64;
		}
	}
}

/// @brief The undo case's block: the pair a step holds for a note inserted in the long record's middle, and its undo
///        after a write no step holds at the row's start. Out of line, so the walk's block compiles alone.
/// @param velocity The later write's velocity.
/// @return How many notes the undo leaves.
[[gnu::noinline]] std::size_t undo_long_insert(uint8_t velocity) {
	const project::DocNoteRow& base = long_record();
	const auto before = project::Shared<project::DocNoteRow>::make(version_of(base));
	project::DocNoteRow edited = version_of(base);
	if (const std::optional<int32_t> i = insert_sorted(edited.notes, kMiddleKey)) {
		edited.notes[static_cast<std::size_t>(*i)].length = 1;
	}
	const auto after = project::Shared<project::DocNoteRow>::make(version_of(edited));
	// A write no step holds since, at the row's start: the undo puts back the insert alone, note by note
	project::DocNoteRow live = std::move(edited);
	live.notes[0].velocity = velocity;
	return undone(before, after, live);
}

/// @brief A blank song, as the boot sets one up, made current, with one empty clip of kLongRowLoop listed in it. The
///        DSP bench runs before the app, so the song is its own: the clip's play reads it.
/// @return The clip, or null for no memory.
InstrumentClip* blank_song_clip() {
	void* song_memory = deluge::memory::alloc_fast(sizeof(Song), alignof(Song));
	void* clip_memory = deluge::memory::alloc_fast(sizeof(InstrumentClip), alignof(InstrumentClip));
	if (song_memory == nullptr || clip_memory == nullptr) {
		return nullptr;
	}
	auto* song = new (song_memory) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);
	song->setupDefault();
	currentSong = song;
	currentPlaybackMode = &session; // as the boot sets it: a clip's play asks it whether the clip goes on
	auto* made = new (clip_memory) InstrumentClip(*song);
	made->setLoopLength(kLongRowLoop);
	(void)song->live.clips.session_clips.insertClipAt(made, 0); // as a song's reader lists its clips
	return made;
}

/// @brief The play case's clip: the one CV clip of a blank song, its one row the long row's notes, published and
///        taken.
/// @return The clip, or null for no memory.
InstrumentClip* long_play_clip() {
	static InstrumentClip* clip = []() -> InstrumentClip* {
		InstrumentClip* made = blank_song_clip();
		if (made == nullptr) {
			return nullptr;
		}
		Song* song = currentSong;
		ParamManagerForTimeline params;
		params.setupArpOnly(deluge::note_devices::arp::params::Owner::Clip); // a CV clip holds its arp's set alone
		Instrument* cv = StorageManager::createNewNonAudioInstrument(OutputType::CV, 0, 0);
		if (cv == nullptr) {
			return nullptr;
		}
		made->setNonAudioInstrument(cv, song, &params);
		// The bench runs before the timed outputs start, which a gate or voltage write needs: the CV's gate is held
		// special, so its notes are sequenced but sent nowhere.
		cvEngine.gateChannels[static_cast<CVInstrument*>(cv)->getPitchChannel()].mode = GateType::SPECIAL;
		song->addOutput(cv);
		song->setCurrentClip(made);
		deluge::model::clip_writes::adopt_all(*song); // the records hold the lists and tracks, as a load leaves them
		deluge::bridge::refresh_topology(*song);
		NoteRow* row = made->make_row_at(kLongRowPitch);
		if (row == nullptr) {
			return nullptr;
		}
		{
			const project::LaneWriteScope scope{project::LaneWrite::Load};
			fill_long(row->write_notes());
		}
		song->live.rows.settle(*song); // its rows published and taken, as the render plays them
		return made;
	}();
	return clip;
}

/// @brief The play case's block: @p clip played once round from its start, as the render does on each tick that
///        reaches an event, each note's start and each note's end (incrementPos(), then processCurrentPos()):
///        4,000 row steps, inside a render block. Out of line, so the walk's block compiles alone.
[[gnu::noinline]] void play_long_row(InstrumentClip& clip) {
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, &clip);
	deluge::memory::noteRenderBlock(true);
	clip.setPos(stack, 0, true);
	clip.processCurrentPos(stack, 0);
	constexpr int32_t kStep = kLongRowSpacing / 2; // a note lasts half its spacing: an end, then the next start
	for (int32_t pos = kStep; pos < kLongRowLoop; pos += kStep) {
		clip.incrementPos(stack, kStep);
		clip.processCurrentPos(stack, kStep);
	}
	deluge::memory::noteRenderBlock(false);
}

/// The kit play case's rows: gate drums, a note each kLongRowSpacing across them, so the clip as a whole steps as the
/// long row does.
constexpr int32_t kKitPlayRows = 8;

/// @brief The kit play case's clip: the one kit clip of a blank song, eight gate drum rows of
///        kLongRowNotes / kKitPlayRows notes each, row r's at r * kLongRowSpacing then each kKitPlayRows spacings,
///        published and taken. The gate channels are held special, as the CV case's, so the notes are sequenced but
///        sent nowhere.
/// @return The clip, or null for no memory.
InstrumentClip* kit_play_clip() {
	static InstrumentClip* clip = []() -> InstrumentClip* {
		InstrumentClip* made = blank_song_clip();
		if (made == nullptr) {
			return nullptr;
		}
		Song* song = currentSong;
		ParamManagerForTimeline params;
		params.setupUnpatched();
		deluge::model::initGlobalParams(&params);
		auto* kit = static_cast<Kit*>(StorageManager::createNewInstrument(OutputType::KIT, &params));
		if (kit == nullptr) {
			return nullptr;
		}
		for (int32_t r = 0; r < kKitPlayRows; ++r) {
			void* drum_memory = deluge::memory::alloc_fast(sizeof(GateDrum), alignof(GateDrum));
			if (drum_memory == nullptr) {
				return nullptr;
			}
			kit->addDrum(new (drum_memory) GateDrum());
		}
		made->setAudioInstrument(kit, song, true, &params);
		song->addOutput(kit);
		song->setCurrentClip(made);
		for (auto& gate : cvEngine.gateChannels) {
			gate.mode = GateType::SPECIAL;
		}
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		made->setupAsNewKitClipIfNecessary(setupModelStackWithTimelineCounter(memory, song, made)); // a row per drum
		if (std::ssize(made->noteRows) != kKitPlayRows) {
			return nullptr;
		}
		deluge::model::clip_writes::adopt_all(*song); // the records hold the lists and tracks, as a load leaves them
		deluge::bridge::refresh_topology(*song);
		for (int32_t r = 0; r < kKitPlayRows; ++r) {
			const project::LaneWriteScope scope{project::LaneWrite::Load};
			NoteVector& notes = made->noteRows[r].write_notes();
			for (int32_t n = r; n < kLongRowNotes; n += kKitPlayRows) {
				if (const std::optional<int32_t> i = insert_sorted(notes, n * kLongRowSpacing)) {
					notes[static_cast<std::size_t>(*i)].length = kLongRowSpacing / 2;
				}
			}
		}
		song->live.rows.settle(*song); // its rows published and taken, as the render plays them
		return made;
	}();
	return clip;
}

} // namespace

void LongRowCase::setup(std::size_t /*n*/) {
	if (kind_ == LongRow::Undo) {
		fill_long(long_record().notes);
		return;
	}
	if (kind_ == LongRow::Play) {
		(void)long_play_clip();
		return;
	}
	if (kind_ == LongRow::KitPlay) {
		(void)kit_play_clip();
		return;
	}
	fill_long(long_row());
}

void LongRowCase::block(std::size_t /*n*/) {
	switch (kind_) {
	case LongRow::Walk: {
		// What the render does at each note it reaches: find the next note from the play position, read it, through
		// the const view the render reads
		const NoteVector& played = long_row();
		int32_t sum = 0;
		for (int32_t pos = 0; pos < kLongRowLoop; pos += kLongRowSpacing) {
			const int32_t i = first_at_or_after(played, pos);
			const Note& note = played[static_cast<std::size_t>(i)];
			sum += note.length + note.velocity;
		}
		sink_ += sum;
		break;
	}
	case LongRow::InsertErase: {
		NoteVector& row = long_row();
		if (const std::optional<int32_t> i = insert_sorted(row, kMiddleKey)) {
			row[static_cast<std::size_t>(*i)].length = 1;
			delete_at_key(row, kMiddleKey);
		}
		break;
	}
	case LongRow::Undo:
		sink_ += static_cast<int64_t>(undo_long_insert(static_cast<uint8_t>(1 + (sink_ & 63))));
		break;
	case LongRow::Play:
		if (InstrumentClip* clip = long_play_clip()) {
			play_long_row(*clip);
			sink_ += clip->lastProcessedPos;
		}
		break;
	case LongRow::KitPlay:
		if (InstrumentClip* clip = kit_play_clip()) {
			play_long_row(*clip);
			sink_ += clip->lastProcessedPos;
		}
		break;
	}
}

} // namespace deluge::bench
