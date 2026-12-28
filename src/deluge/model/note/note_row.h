/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#pragma once

import std.compat;

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "io/midi/learned_midi.h"
#include "memory/heaps.h"
#include "model/note/ahead_repeat.h"
#include "model/note/note.h"
#include "model/note/note_vector.h"
#include "model/topology/topology_generation.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/staged_repeat.h"
#include "processing/sound/sound_instrument.h"
#include "project/doc_note_row.h"
#include "project/iterance.h"
#include "project/topology/ids.h"
#include "project/while_recording.h"
#include "storage/deserializer.h"
#include "storage/storage_manager.h"
#include "util/render_model_writes.h"

#define SQUARE_NEW_NOTE 1
#define SQUARE_NOTE_HEAD 2
#define SQUARE_NOTE_TAIL_UNMODIFIED 3
#define SQUARE_NOTE_TAIL_MODIFIED 4
#define SQUARE_BLURRED 5
#define SQUARE_NO_NOTE 6
#define SQUARE_NOTE_TAIL 7

class InstrumentClip;
class Song;
class PlaybackHandler;
class Drum;
class ParamManagerForTimeline;
class Kit;
class DrumName;
class Action;
class NoteRow;
class NoteRowVector;
class Sound;

namespace deluge::project {
class Song;
} // namespace deluge::project

namespace deluge::serialization {
class Value;
}

class ModelStackWithTimelineCounter;
class ModelStackWithNoteRow;
class ParamManagerForTimeline;

struct SquareInfo {
	const Note* firstNote{};
	int32_t squareStartPos{};
	int32_t squareEndPos{};
	int32_t numNotes{};
	uint8_t squareType{};
	int32_t averageVelocity{};
	int32_t probability{};
	deluge::project::Iterance iterance;
	int32_t fill{};
	bool isValid{false};
};

struct PendingNoteOn {
	NoteRow* noteRow{};
	int32_t noteRowId{};
	uint32_t sampleSyncLength{};
	int32_t ticksLate{};
	uint8_t probability{};
	uint8_t velocity{};
	deluge::project::Iterance iterance;
	uint8_t fill{};
};

struct PendingNoteOnList {
	PendingNoteOn pendingNoteOns[kMaxNumNoteOnsPending];
	uint8_t count{};
};

constexpr int32_t kQuantizationPrecision = 10;

/// An ordered list of notes which all share the same nominal y value.
///
/// In kits, the y value represents the row within the kit directly. In other types of clips, the y value maps to a MIDI
/// pitch value.
///
/// Notes within the row must not overlap -- the end location of each note (described by note.pos + note.length) must be
/// strictly less than the start location of the next note. The length of the last note in the row can exceed the loop
/// length of this NoteRow (either loopLengthIfIndependent if that value is nonzero, or the loop length of the clip
/// containing this NoteRow).
/// Owning head of a NoteRow's legacy DrumName list. Moving transfers ownership, so a moved-from NoteRow's
/// destructor won't free the list out from under the new owner.
class OldDrumNameHead {
public:
	OldDrumNameHead() = default;
	OldDrumNameHead(OldDrumNameHead&& other) noexcept : first_(std::exchange(other.first_, nullptr)) {}
	OldDrumNameHead& operator=(OldDrumNameHead&& other) noexcept {
		std::swap(first_, other.first_);
		return *this;
	}
	OldDrumNameHead(OldDrumNameHead const&) = delete;
	OldDrumNameHead& operator=(OldDrumNameHead const&) = delete;
	OldDrumNameHead& operator=(DrumName* newFirst) {
		first_ = newFirst;
		return *this;
	}
	operator DrumName*() const { return first_; }
	DrumName** ptr() { return &first_; }

private:
	DrumName* first_ = nullptr;
};

/// @brief Where a live note-off ends the note it ends.
struct RecordedNoteEnd {
	int32_t index;   ///< The note's index in its row.
	int32_t new_pos; ///< Its position after (a reversed take's end moves it).
	int32_t length;  ///< Its length after.
	bool moves;      ///< Whether it moves from the row's start to its end (a reversed take's wrap).
};

/// @brief A row's link to its record in its clip's DocClip, and to the model holding it (whose capture frames note the
///        record before a write): a move hands both over, leaving the moved-from row unbound, so no two rows ever name
///        one record. A copy of a row starts unbound.
class NoteRowRecordLink {
public:
	NoteRowRecordLink() = default;
	NoteRowRecordLink(deluge::project::DocNoteRow* record) : record_(record) {} // NOLINT(google-explicit-constructor)
	NoteRowRecordLink(const NoteRowRecordLink&) = delete;
	NoteRowRecordLink& operator=(const NoteRowRecordLink&) = delete;
	NoteRowRecordLink(NoteRowRecordLink&& other) noexcept
	    : record_(std::exchange(other.record_, nullptr)), model_(std::exchange(other.model_, nullptr)) {}
	NoteRowRecordLink& operator=(NoteRowRecordLink&& other) noexcept {
		record_ = std::exchange(other.record_, nullptr);
		model_ = std::exchange(other.model_, nullptr);
		return *this;
	}
	/// @brief Links @p record, held by @p model (none for a record no song holds).
	void set(deluge::project::DocNoteRow* record, const deluge::project::Song* model) noexcept {
		record_ = record;
		model_ = record != nullptr ? model : nullptr;
	}
	~NoteRowRecordLink() = default;

	/// A read through the link: a fault on the render, which reads a row only as published (note_row_record_read()).
	operator deluge::project::DocNoteRow*() const noexcept { return read(); } // NOLINT(google-explicit-constructor)
	deluge::project::DocNoteRow* operator->() const noexcept { return read(); }
	[[nodiscard]] deluge::project::DocNoteRow* get() const noexcept { return read(); }
	/// Whether the row is bound: no read.
	[[nodiscard]] bool operator==(std::nullptr_t) const noexcept { return record_ == nullptr; }
	/// @return The record, to write: no read (a write the render makes is counted where it is made).
	[[nodiscard]] deluge::project::DocNoteRow* to_write() const noexcept { return record_; }
	/// @return The record's address, to compare with: never read through on the render.
	[[nodiscard]] const deluge::project::DocNoteRow* address() const noexcept { return record_; }
	/// @return The model holding the record, or null.
	[[nodiscard]] const deluge::project::Song* model() const noexcept { return model_; }

private:
	[[nodiscard]] deluge::project::DocNoteRow* read() const noexcept {
		if (record_ != nullptr) {
			static_cast<void>(deluge::note_row_record_read());
		}
		return record_;
	}

	deluge::project::DocNoteRow* record_{nullptr};
	const deluge::project::Song* model_{nullptr};
};

class NoteRow {
	// The container sorts by (and raw-writes at insert) the private y_ key.
	friend class NoteRowVector;

public:
	NoteRow(int16_t newY = -32768);
	~NoteRow();

	// Movable (so NoteRowVector can shuffle rows) and copyable via an explicit deep-copy ctor: the param
	// manager and notes are deep-copied, the old-drum-name list is NOT shared (reset to empty on the copy),
	// and transient playback state is reset. firstOldDrumName being move-only forces the ctor to be explicit
	// (no defaulted copy).
	NoteRow(NoteRow&& other) noexcept = default;
	NoteRow& operator=(NoteRow&& other) noexcept = default;
	NoteRow(NoteRow const& other);
	// Copy-and-move assignment (copy-construct a temporary, then move it in): reuses the audited copy ctor and
	// the defaulted move-assign, which correctly frees the old param manager / notes / drum-name list. Needed
	// because OrderedPosVector::insertAt inserts via vector::insert(pos, n, value), requiring CopyAssignable. A copy
	// starts unbound: it copies the notes only when the source holds its own (a bound source's record copy carries
	// them).
	NoteRow& operator=(NoteRow const& other);

	/// @return A number no other row of this session has had: it moves with the row, and a copy gets its own. What a
	///         scale change's undo knows a row by, across the row leaving its clip and coming back.
	[[nodiscard]] uint32_t serial() const { return serial_; }
	void deleteNoteByPos(ModelStackWithNoteRow* modelStack, int32_t pos);
	void stopCurrentlyPlayingNote(ModelStackWithNoteRow* modelStack, bool actuallySoundChange = true,
	                              const Note* note = nullptr);
	/// @param repeatLanes Whether the row's lanes repeat too (false where the caller repeats them, recording).
	bool generateRepeats(ModelStackWithNoteRow* modelStack, uint32_t oldLength, uint32_t newLength,
	                     int32_t numRepeatsRounded, bool repeatLanes = true);
	void toggleMute(ModelStackWithNoteRow* modelStack, bool clipIsActiveAndPlaybackIsOn);
	void maybeStartLateNote(ModelStackWithNoteRow* modelStack, int32_t effectiveActualCurrentPos);
	bool hasNoNotes() const;
	void resumePlayback(ModelStackWithNoteRow* modelStack, bool clipMayMakeSound);
	/// @brief Writes the row; a kit row names its drum by @p drum_id (none for a row with no drum).
	void writeToFile(Serializer& writer, std::optional<uint32_t> drum_id, InstrumentClip* clip);
	/// @brief [load] The drum id the file names this kit row's drum by, handed over once: the clip's load resolves it.
	[[nodiscard]] std::optional<uint32_t> take_loaded_drum_id() { return std::exchange(loaded_drum_id_, std::nullopt); }
	/// @brief [load] The gate channel a pre-V2 file names this row's gate drum by, handed over once.
	[[nodiscard]] std::optional<int32_t> take_loaded_gate_channel() {
		return std::exchange(loaded_gate_channel_, std::nullopt);
	}
	/// @brief Write the notes' anchor markers as the `noteAnchors` attribute, one byte per note in order, when any note
	///        is marked; nothing when none is.
	void writeNoteAnchors(Serializer& writer);
	/// @brief Write main's keys kept on this row's record (project/main_keys.h) as attributes, first forgetting those
	///        that point at its notes when the notes changed since the row was read.
	void writeMainKeys(Serializer& writer);
	/// @brief Forget the main keys kept on this row's record that point at its notes (its note locks) when its notes
	///        changed since the row was read. A save does this first.
	void forgetStaleMainKeys();
	/// @return @p note as the row's record holds a note.
	Error readFromTree(Deserializer& reader, const deluge::serialization::Value& node, int32_t* minY,
	                   InstrumentClip* parentClip, Song* song, int32_t readAutomationUpToPos);
	inline int32_t getNoteCode() const { return heard_y(); }
	void writeToFlash();
	void readFromFlash(InstrumentClip* parentClip);
	uint32_t getNumNotes();
	void setDrum(Drum* newDrum, Kit* kit, ModelStackWithNoteRow* modelStack,
	             InstrumentClip* favourClipForCloningParamManager = nullptr, ParamManager* paramManager = nullptr,
	             bool backupOldParamManager = true);

	/// @brief Writes this row's record link (DocNoteRow::kit_row) from the current `drum` member: its drum's id, or
	///        nullopt for none (or a drum with no id yet). No-op until bound.
	void sync_kit_row();
	/// @return The kit row this row's record links it to, or nullopt (none, or not bound).
	[[nodiscard]] std::optional<deluge::project::KitRowId> doc_kit_row() const {
		const deluge::project::DocNoteRow* record = read_record();
		return record != nullptr ? record->kit_row : std::nullopt;
	}
	/// @return This row's durable id, or nullopt while it is not bound to a record.
	[[nodiscard]] std::optional<deluge::project::NoteRowId> row_id() const {
		const deluge::project::DocNoteRow* record = read_record();
		return record != nullptr ? record->row_id : std::nullopt;
	}

	int32_t getDistanceToNextNote(int32_t pos, ModelStackWithNoteRow const* modelStack, bool reversed = false);

private:
	int16_t y_{0}; // This has to be at the top (first data member; the NoteRowVector sort key)

public:
	// The row's fields (y, muted, loopLengthIfIndependent, sequenceDirection, colourOffset, note defaults): a bound
	// row's are its record's alone (every read and write goes through these accessors, and an undo's restore writes the
	// record); an unbound row's are its own (own_), taken from the record as it unbinds. y_ is the rows' sort key,
	// written with the record.
	int16_t y() const {
		const deluge::project::DocNoteRow* record = read_record();
		return record != nullptr ? record->y : y_;
	}
	void setY(int16_t v) {
		if (v != y_) {
			deluge::model::note_owner_move(); // a melodic row's key is its pitch
		}
		y_ = v;
		if (docNoteRow_ != nullptr && docNoteRow_->y != v) {
			note_write();
			docNoteRow_->y = v; // plain write-through; NO sort assertion (transpose loops mutate y in place)
		}
	}

	bool muted() const {
		const deluge::project::DocNoteRow* record = read_record();
		return record != nullptr ? record->muted : own_.muted;
	}
	void setMuted(bool v) {
		if (docNoteRow_ == nullptr) {
			own_.muted = v;
		}
		else if (docNoteRow_->muted != v) {
			note_write();
			docNoteRow_->muted = v;
		}
	}
	bool mutedBeforeStemExport{}; // Used by stem export to restore previous state
	bool exportStem;              // Used by stem export to flag if this note row should be exported

	// 0 means obeying parent.
	int32_t loopLengthIfIndependent() const {
		const deluge::project::DocNoteRow* record = read_record();
		return record != nullptr ? record->loop_length_if_independent : own_.loop_length_if_independent;
	}
	/// An edit's length overrides a take's growth the drain has not landed: the render plays the growth until it takes
	/// the record holding @p v, then the record's length.
	void setLoopLengthIfIndependent(int32_t v) {
		write_loop_length(v);
		if (playback_length() == 0) {
			return;
		}
		if (docNoteRow_ == nullptr) {
			play_record_length(); // an unbound row plays its own fields at once
			return;
		}
		std::atomic_ref{edited_length_}.store(v, std::memory_order_relaxed);
	}
	/// @brief [render] A take row reached its loop end and plays on to @p length: the render reads it until a batch it
	///        takes carries the row's record at that length (land_take_length()), or the record's length is written.
	void extend_playback(int32_t length) noexcept {
		std::atomic_ref{playback_length_}.store(length, std::memory_order_relaxed);
	}
	/// @return The length a take row plays to past its record's (extend_playback()); 0 where it plays the record's.
	[[nodiscard]] int32_t playback_length() const noexcept {
		return std::atomic_ref{playback_length_}.load(std::memory_order_relaxed);
	}
	/// @brief [interaction] The render plays the record's length again.
	void play_record_length() noexcept {
		std::atomic_ref{playback_length_}.store(0, std::memory_order_relaxed);
		std::atomic_ref{edited_length_}.store(kNoEditedLength, std::memory_order_relaxed);
	}
	/// @brief [interaction] Writes the length a take row grew to on the render into its record; the render plays on to
	///        it until it takes the batch carrying the record.
	void land_take_length();
	int32_t lastProcessedPosIfIndependent{};
	int32_t repeatCountIfIndependent{};

	// Valid only if not obeying parent, or if obeyed parent is pingponging and we have independent length
	bool currentlyPlayingReversedIfIndependent{};

	// The public setSequenceDirectionMode(ModelStack*, ...) below routes its field write through
	// setSequenceDirectionModeRaw.
	SequenceDirection sequenceDirectionMode() const {
		const deluge::project::DocNoteRow* record = read_record();
		return record != nullptr ? record->sequence_direction : own_.sequence_direction;
	}
	void setSequenceDirectionModeRaw(SequenceDirection v) {
		if (docNoteRow_ == nullptr) {
			own_.sequence_direction = v;
		}
		else if (docNoteRow_->sequence_direction != v) {
			note_write();
			docNoteRow_->sequence_direction = v;
		}
	}
	uint32_t getLivePos(ModelStackWithNoteRow const* modelStack);
	/// @brief Starts @p note late, the play position already inside it (CatchNotes; a runtime follow-up of a place).
	void attemptLateStartOfNextNoteToPlay(ModelStackWithNoteRow* modelStack, const Note* note);
	bool hasIndependentPlayPos();

	ParamManagerForTimeline paramManager;
	/// A take's row with its own length repeats at its own end (deluge::modulation::catchUpArrangementTakes()).
	deluge::modulation::TakeRepeats repeats;
	/// The repeat of its source a take's row holds past its length while the arrangement records it.
	deluge::model::AheadRepeat ahead;
	Drum* drum;
	OldDrumNameHead firstOldDrumName;

	/// @return The record this row is bound to, as an address only (row publishing matches it with its entry).
	[[nodiscard]] const deluge::project::DocNoteRow* record_address() const noexcept { return docNoteRow_.address(); }
	/// @return The published record the render plays this row from, or nullptr (none taken yet).
	[[nodiscard]] const deluge::project::DocNoteRow* played_record() const noexcept { return played(); }
	/// @brief [render], or [interaction] with the render held off: the row plays @p record from now on, and the
	///        record's length from it once the record holds the length a take grew to.
	void bind_played(const deluge::project::DocNoteRow* record) noexcept {
		std::atomic_ref{played_}.store(record, std::memory_order_relaxed);
		if (record == nullptr || playback_length() == 0) {
			return;
		}
		const int32_t edited = std::atomic_ref{edited_length_}.load(std::memory_order_relaxed);
		if (edited != kNoEditedLength && record->loop_length_if_independent == edited) {
			play_record_length(); // the edit's length, taken: the record's length plays
		}
		else if (record->loop_length_if_independent >= playback_length()) {
			play_record_length();
		}
	}

	/// @return The row's notes, to read: its record's when it is bound, else its own.
	[[nodiscard]] const NoteVector& notes() const noexcept {
		const deluge::project::DocNoteRow* record = read_record();
		return record != nullptr ? record->notes : own_.notes;
	}
	/// @return The row's notes, to write, its record noted first (note_write()).
	[[nodiscard]] NoteVector& write_notes() {
		note_write();
		deluge::project::DocNoteRow* record = docNoteRow_.to_write();
		return record != nullptr ? record->notes : own_.notes;
	}
	/// @brief Runs the model's row hook with this row's record as it stands, before a write to it (Song::note_row): an
	///        open capture frame keeps it. Notes nothing for an unbound row, or on the render tier (whose writes are a
	///        take's, recorded by the take).
	void note_write() const;
	// What the render plays: the row as its clip last published it (deluge::model::RowPublishing), nothing for a
	// bound row with none yet, the row's own fields while it is unbound. Render-path code reads these, a move section
	// on the interaction tier too, so it plays what the render would.
	/// A bound row's own notes are none: binding hands them to the record.
	[[nodiscard]] const NoteVector& played_notes() const noexcept {
		const deluge::project::DocNoteRow* record = played();
		return record != nullptr ? record->notes : own_.notes;
	}
	[[nodiscard]] int16_t played_y() const noexcept {
		const deluge::project::DocNoteRow* record = played();
		return record != nullptr ? record->y : y_;
	}
	[[nodiscard]] bool played_muted() const noexcept {
		const deluge::project::DocNoteRow* record = played();
		return record != nullptr ? record->muted : own_.muted;
	}
	[[nodiscard]] int32_t played_loop_length() const noexcept {
		const deluge::project::DocNoteRow* record = played();
		return std::max(record != nullptr ? record->loop_length_if_independent : own_.loop_length_if_independent,
		                playback_length());
	}
	[[nodiscard]] SequenceDirection played_direction() const noexcept {
		const deluge::project::DocNoteRow* record = played();
		return record != nullptr ? record->sequence_direction : own_.sequence_direction;
	}
	[[nodiscard]] int8_t played_colour_offset() const noexcept {
		const deluge::project::DocNoteRow* record = played();
		return record != nullptr ? record->colour_offset : own_.colour_offset;
	}
	[[nodiscard]] const deluge::project::NoteDefaults& played_note_defaults() const noexcept {
		const deluge::project::DocNoteRow* record = played();
		return record != nullptr ? record->note_defaults : own_.note_defaults;
	}
	[[nodiscard]] std::optional<deluge::project::KitRowId> played_kit_row() const noexcept {
		const deluge::project::DocNoteRow* record = played();
		return record != nullptr ? record->kit_row : std::nullopt;
	}

	// The row as the tier reading it hears it: as published on the render, as the model holds it on the interaction
	// tier (a move section's too). For code both tiers run; the plain accessors are a fault on the render.
	[[nodiscard]] const NoteVector& heard_notes() const noexcept {
		const deluge::project::DocNoteRow* record = heard();
		return record != nullptr ? record->notes : own_.notes;
	}
	[[nodiscard]] int16_t heard_y() const noexcept {
		const deluge::project::DocNoteRow* record = heard();
		return record != nullptr ? record->y : y_;
	}
	[[nodiscard]] bool heard_muted() const noexcept {
		const deluge::project::DocNoteRow* record = heard();
		return record != nullptr ? record->muted : own_.muted;
	}
	/// A take row's length is the larger of its record's and the length the render grew it to (extend_playback()).
	[[nodiscard]] int32_t heard_loop_length() const noexcept {
		const deluge::project::DocNoteRow* record = heard();
		return std::max(record != nullptr ? record->loop_length_if_independent : own_.loop_length_if_independent,
		                playback_length());
	}
	[[nodiscard]] SequenceDirection heard_direction() const noexcept {
		const deluge::project::DocNoteRow* record = heard();
		return record != nullptr ? record->sequence_direction : own_.sequence_direction;
	}
	/// A bound row's id, on either tier: an id never changes while its record is bound, and a row-list edit, which
	/// makes or drops records, holds the render.
	[[nodiscard]] std::optional<deluge::project::NoteRowId> heard_row_id() const noexcept {
		const deluge::project::DocNoteRow* record = docNoteRow_.address();
		return record != nullptr ? record->row_id : std::nullopt;
	}

	/// Non-owning link to this row's authoritative record in its clip's DocClip.note_rows pool (the store for its
	/// notes and the scalars above). Bound at create/clone/load by InstrumentClip; null until bound, when the fields
	/// and notes are the row's own.
	NoteRowRecordLink docNoteRow_;
	/// The published record the render plays this row from (deluge::model::RowPublishing): written by the render as it
	/// takes a batch, read through std::atomic_ref (played()). A copy plays what its source played until its own
	/// clip's batch is taken, which the clip's publishing makes the batch that retires the source's table or an
	/// earlier one (RowPublishing::retired_while_played()).
	mutable const deluge::project::DocNoteRow* played_{nullptr};
	/// @return The published record (played_), read whole on either tier.
	[[nodiscard]] const deluge::project::DocNoteRow* played() const noexcept {
		return std::atomic_ref{played_}.load(std::memory_order_relaxed);
	}
	static constexpr int32_t kNoEditedLength = -1;
	/// The length an interaction edit wrote while the render played a take's growth (setLoopLengthIfIndependent()):
	/// the take of a record holding it ends the growth. kNoEditedLength for none.
	alignas(std::atomic_ref<int32_t>::required_alignment) mutable int32_t edited_length_{kNoEditedLength};
	/// Writes the row's own length: a bound row's into its record, noted first.
	void write_loop_length(int32_t v) {
		if (docNoteRow_ == nullptr) {
			own_.loop_length_if_independent = v;
		}
		else if (docNoteRow_.address()->loop_length_if_independent != v) {
			deluge::note_model_write(deluge::ModelWriteSite::ROW_LENGTH); // a fault on the render
			note_write();
			docNoteRow_->loop_length_if_independent = v;
		}
	}
	/// The length a take row grew to on the render, ahead of its record (extend_playback()): render-written, read
	/// through std::atomic_ref.
	alignas(std::atomic_ref<int32_t>::required_alignment) mutable int32_t playback_length_{0};
	/// @return The record the tier reading hears: the published one on the render (none for a bound row whose clip
	///         has published none yet), the model's otherwise; null for an unbound row, which plays its own fields.
	[[nodiscard]] const deluge::project::DocNoteRow* heard() const noexcept {
		const deluge::project::DocNoteRow* record = docNoteRow_.address();
		if (record == nullptr || !deluge::memory::onRenderTier()) {
			return record;
		}
		return played();
	}
	/// @return The record a plain accessor reads: on the render (a fault, counted where faults are) the published one,
	///         none where the clip has published none (an empty row), so the render plays what it would.
	[[nodiscard]] const deluge::project::DocNoteRow* read_record() const noexcept {
		const deluge::project::DocNoteRow* record = docNoteRow_.address();
		if (record != nullptr && deluge::note_row_record_read()) {
			return played();
		}
		return record;
	}
	uint32_t serial_{nextSerial()}; ///< See serial().
	static uint32_t nextSerial();
	/// @brief Bind the row to @p d, or (null) let go of its record. The notes move with the binding, in one section:
	///        letting go hands the record's notes to the row; binding hands the row's own to @p d when it holds any (a
	///        record bound with notes and a row holding none keeps the record's).
	///        @p model is the song holding @p d, whose capture frames note it before each write.
	void bindDocNoteRow(deluge::project::DocNoteRow* d, const deluge::project::Song* model = nullptr);
	/// @return What a note placed on the row takes (its probability, iterance and fill): the record's when bound.
	[[nodiscard]] const deluge::project::NoteDefaults& note_defaults() const {
		const deluge::project::DocNoteRow* record = read_record();
		return record != nullptr ? record->note_defaults : own_.note_defaults;
	}
	/// @brief Sets what a note placed on the row takes; a bound row's record notes the write first.
	void set_note_defaults(const deluge::project::NoteDefaults& defaults) {
		if (docNoteRow_ == nullptr) {
			own_.note_defaults = defaults;
		}
		else if (docNoteRow_->note_defaults != defaults) {
			note_write();
			docNoteRow_->note_defaults = defaults;
		}
	}
	// These are deprecated, and only used during loading for compatibility with old song files
	LearnedMIDI muteMIDICommand;
	LearnedMIDI midiInput;

	int8_t colourOffset() const {
		const deluge::project::DocNoteRow* record = read_record();
		return record != nullptr ? record->colour_offset : own_.colour_offset;
	}
	void setColourOffset(int8_t v) {
		if (docNoteRow_ == nullptr) {
			own_.colour_offset = v;
		}
		else if (docNoteRow_->colour_offset != v) {
			note_write();
			docNoteRow_->colour_offset = v;
		}
	}

	// External classes aren't really supposed to set this to OFF. Call something like cancelAutitioning() instead -
	// which calls Clip::expectEvent(), which is needed
	bool sequenced;

	/// Time before which all note events should be ignored during live playback. 0 means all notes should play (i.e. a
	/// note event at the time stored here should be allowed to sound). When doing quantized recording, we might have
	/// quantized the note to a later point in time so this is used to inhibit re-sounding of the quantized note.
	///
	/// This is always stored in "forward time", so even when playback is reversed this can only be meaningfully be
	/// compared with the time since this NoteRow started (i.e., time from the end during reversed playback).
	uint32_t ignoreNoteOnsBefore_;
	/// Both tiers read and write it: only through mark_lengthen_at_finish() and take_lengthen_at_finish().
	bool lengthen_at_finish_ = false;
	/// @brief [audio] [interaction] Notes whether its take finished while it was still auditioned: the finish's notes
	///        (InstrumentClip::finish_take_notes()) lengthen its last note to the take's end. Engine state the render
	///        sets.
	void mark_lengthen_at_finish(bool held) {
		std::atomic_ref{lengthen_at_finish_}.store(held, std::memory_order_relaxed);
	}
	/// @return [interaction] Whether its take's finish found it auditioned (mark_lengthen_at_finish()), forgetting it.
	bool take_lengthen_at_finish() {
		return std::atomic_ref{lengthen_at_finish_}.exchange(false, std::memory_order_relaxed);
	}

	int32_t getDefaultProbability();
	deluge::project::Iterance getDefaultIterance();
	int32_t getDefaultFill(ModelStackWithNoteRow* modelStack);
	int32_t attemptNoteAdd(int32_t pos, int32_t length, int32_t velocity, int32_t probability,
	                       deluge::project::Iterance iterance, int32_t fill, ModelStackWithNoteRow* modelStack);
	int32_t attemptNoteAddReversed(ModelStackWithNoteRow* modelStack, int32_t pos, int32_t velocity,
	                               bool allowingNoteTails);
	Error addCorrespondingNotes(int32_t pos, int32_t length, uint8_t velocity, ModelStackWithNoteRow* modelStack,
	                            bool allowNoteTails);
	int32_t processCurrentPos(ModelStackWithNoteRow* modelStack, int32_t ticksSinceLast,
	                          PendingNoteOnList* pendingNoteOnList);
	/// @brief A window's column edges: the tick at each pad column's left edge, then the last column's right edge, as
	///        the viewing scene's timeline answers them. A triplet column that represents no time has its edges equal.
	using SquareEdges = std::span<const int32_t, kDisplayWidth + 1>;
	void initRowSquareInfo(std::span<SquareInfo, kDisplayWidth> rowSquareInfo, bool anyNotes, SquareEdges edges);
	void initSquareInfo(SquareInfo& squareInfo, bool anyNotes, int32_t x, SquareEdges edges);
	/// @brief What each displayed square of this row holds in the window @p edges describes.
	/// @param effectiveLength The row's length in ticks.
	/// @param edges           The window's column edges.
	/// @param out             One entry per pad column.
	void getRowSquareInfo(int32_t effectiveLength, SquareEdges edges, std::span<SquareInfo, kDisplayWidth> out);
	/// @brief What square @p x of this row holds in the window @p edges describes.
	void getSquareInfo(int32_t x, int32_t effectiveLength, SquareEdges edges, SquareInfo& squareInfo);
	void addNotesToSquareInfo(int32_t effectiveLength, SquareInfo& squareInfo, int32_t& noteIndex, const Note** note);
	void calculateSquareAverages(SquareInfo& squareInfo);
	Error clearArea(int32_t areaStart, int32_t areaWidth, ModelStackWithNoteRow* modelStack, uint32_t wrapEditLevel,
	                bool actuallyExtendNoteAtStartOfArea = false);
	void trimToLength(uint32_t newLength, ModelStackWithNoteRow* modelStack);
	void trimNoteDataToNewClipLength(uint32_t newLength);
	/// @brief Where a live note-off at @p note_off_pos ends the note it ends, as the take's direction and the row's
	///        sequence decide: nothing for an empty row or a length the whole loop long. Writes nothing.
	[[nodiscard]] std::optional<RecordedNoteEnd> recorded_note_end(uint32_t note_off_pos,
	                                                               ModelStackWithNoteRow* modelStack);
	int8_t getColourOffset(InstrumentClip* clip);
	void rememberDrumName();
	void shiftHorizontally(int32_t amount, ModelStackWithNoteRow* modelStack, bool shiftSequenceAndMPE);
	void clear(ModelStackWithNoteRow* modelStack, bool clearAutomation, bool clearSequenceAndMPE);
	bool doesProbabilityExist(int32_t apartFromPos, int32_t probability, int32_t secondProbability = -1);
	/// @brief @p notes added from @p screenStartPos, their positions and lengths scaled by @p scaleFactor, each cut at
	///        @p screenEndPos and the clip's end; a note that would overlap the one before is skipped.
	/// @return Always true.
	bool paste(ModelStackWithNoteRow* modelStack, std::span<const Note> notes, float scaleFactor,
	           int32_t screenStartPos, int32_t screenEndPos);
	void giveMidiCommandsToDrum();
	void grabMidiCommandsFromDrum();
	void deleteParamManager(bool shouldUpdatePointer = true);
	void deleteOldDrumNames(bool shouldUpdatePointer = true);
	/// @brief Append one repeat of the row @p otherModelStack names, at @p offset: its notes. Its automation is
	///        appended on the interaction tier (deluge::modulation::catchUpArrangementTakes()).
	Error appendNoteRow(ModelStackWithNoteRow* thisModelStack, ModelStackWithNoteRow* otherModelStack, int32_t offset,
	                    int32_t whichRepeatThisIs, int32_t otherClipLength);
	/// @brief [interaction] Take back the repeat held ahead (deluge::modulation::keepNoteRepeatsAhead()): its notes,
	///        and the note before it the append changed, while the row's length @p length is still where it was
	///        appended; once the render has grown the length into it, its notes are the take's and stay. The row then
	///        holds no repeat. Holds the render off for the caller's read of @p length to be current.
	void take_back_repeat(int32_t length);
	/// @return [render] Whether the row holds the repeat to play from @p offset, its length now.
	[[nodiscard]] bool repeat_ready(int32_t offset) const { return ahead.at.load(std::memory_order_relaxed) == offset; }
	/// @brief [render] Grow a take row's own length by @p by at its loop end: the render plays the grown length
	///        (extend_playback()) until the drain lands it in the record (land_take_length()).
	void grow_take_length(int32_t by);
	/// @return [render] How many of the row's notes play within @p length: all, but on a take's row holding a repeat
	///         past its length.
	[[nodiscard]] int32_t played_until(int32_t length) const {
		return ahead.at.load(std::memory_order_relaxed) == deluge::model::AheadRepeat::kNone
		           ? static_cast<int32_t>(std::ssize(heard_notes()))
				   : heard_notes().first_at_or_after(length);
	}
	/// @brief The arguments with which a repeat of the row @p otherModelStack names, the @p whichRepeatThisIs'th, is
	///        appended at @p offset to a row's params.
	static RepeatArgs repeatArgs(ModelStackWithNoteRow* otherModelStack, int32_t offset, int32_t whichRepeatThisIs,
	                             int32_t otherClipLength);
	/// @brief Flatten a reversed sequence after a plain clone: reverse this row's notes and automation in place.
	///
	/// Call only when the row's effective direction is REVERSE and flattening was requested.
	/// @param modelStack The model stack for this row.
	/// @return Error::NONE on success, otherwise the failure.
	Error flattenReverse(ModelStackWithNoteRow* modelStack);
	void resumeOriginalNoteRowFromThisClone(ModelStackWithNoteRow* modelStackOriginal,
	                                        ModelStackWithNoteRow* modelStackClone);
	void silentlyResumePlayback(ModelStackWithNoteRow* modelStack);
	void trimParamManager(ModelStackWithNoteRow* modelStack);
	void deleteNoteByIndex(int32_t index);
	/// Nudge the note at editPos by either +1 (if nudgeOffset > 0) or -1 (if nudgeOffset < 0)
	///
	/// The caller must call Clip::expectEvent on the clip containing this `NoteRow` after this.
	Error nudgeNotesAcrossAllScreens(int32_t editPos, ModelStackWithNoteRow* modelStack, uint32_t wrapEditLevel,
	                                 int32_t nudgeOffset);
	/// Quantize the notes in this NoteRow so their positions are within `(kQuantizationPrecision - amount) *
	/// increment/kQuantizationPrecision` of the grid defined by `n * increment`. If `amount` is negative, the row is
	/// instead "humanized" by jittering the note positions to `±amount * increment / kQuantizationPrecision` sequencer
	/// ticks of the `n * increment` grid.
	///
	/// The caller must call Clip::expectEvent on the clip containing this `NoteRow` after this.
	/// @brief Moves the notes toward the grid of @p increment by @p amount tenths, or (a negative amount) away from it
	///        at random, the draws from @p seed: the same seed humanizes the same way.
	Error quantize(ModelStackWithNoteRow* modelStack, int32_t increment, int32_t amount, uint32_t seed);
	Error editNoteRepeatAcrossAllScreens(int32_t editPos, int32_t squareWidth, ModelStackWithNoteRow* modelStack,
	                                     uint32_t wrapEditLevel, int32_t newNumNotes);
	void setLength(ModelStackWithNoteRow* modelStack, int32_t newLength, int32_t oldPos,
	               bool hadIndependentPlayPosBefore);
	void getMPEValues(ModelStackWithNoteRow* modelStack, int16_t* mpeValues);
	void clearMPEUpUntilNextNote(ModelStackWithNoteRow* modelStack, int32_t pos, int32_t wrapEditLevel,
	                             bool shouldJustDeleteNodes = false);
	SequenceDirection getEffectiveSequenceDirectionMode(ModelStackWithNoteRow const* modelStack);
	/// @param whileRecording What the write does while the lane records: SHIFT held where the value came from deletes
	///                       the lane's automation instead.
	bool recordPolyphonicExpressionEvent(ModelStackWithNoteRow* modelStackWithNoteRow, int32_t newValueBig,
	                                     int32_t expressionDimension, bool forDrum,
	                                     deluge::project::WhileRecording whileRecording);
	void setSequenceDirectionMode(ModelStackWithNoteRow* modelStack, SequenceDirection newMode);
	bool isAuditioning(ModelStackWithNoteRow* modelStack);

	bool isDroning(int32_t effectiveLength);

private:
	/// The row's fields and notes while it is bound to no record (a row being made or read): empty while it is, when
	/// its record holds them. Load reads a file's notes into it (readFromTree), before the clip binds the row.
	deluge::project::DocNoteRow own_{.sequence_direction = SequenceDirection::OBEY_PARENT};
	/// [load] The drum id the file names this kit row's drum by, until the clip's load resolves it.
	std::optional<uint32_t> loaded_drum_id_;
	/// [load] The gate channel a pre-V2 file names this row's gate drum by, until the clip's load makes or finds it.
	std::optional<int32_t> loaded_gate_channel_;
	/// The fingerprint of the notes this row was read with (project::notes_fingerprint): a save whose notes differ
	/// drops the main keys kept on its record that point at them (project/main_keys.h).
	uint32_t loaded_notes_fingerprint_{0};

	// Set up this NoteRow's paramManager for a <soundParams> block (incl. the pre-2016 backup-clone hack) and read
	// the sound params. Returns any error from the clone/read.
	Error readSoundParams(Deserializer& reader, InstrumentClip* parentClip, Song* song, int32_t readAutomationUpToPos);

	void playNote(bool, ModelStackWithNoteRow* modelStack, const Note*, int32_t ticksLate = 0, uint32_t samplesLate = 0,
	              bool noteMightBeConstant = false, PendingNoteOnList* pendingNoteOnList = nullptr);
	void playNextNote(InstrumentClip*, bool, bool noteMightBeConstant = false,
	                  PendingNoteOnList* pendingNoteOnList = nullptr);
	void findNextNoteToPlay(uint32_t);
	bool check_for_note_still_sounding(ModelStackWithNoteRow* modelStack, SoundInstrument* output);
	bool noteRowMayMakeSound(bool);
	void drawTail(int32_t startTail, int32_t endTail, uint8_t squareColour[], bool overwriteExisting,
	              uint8_t image[][3], uint8_t occupancyMask[]);
	int32_t ignoreUntil{0};
	int32_t ignoredTicks{0};
};
