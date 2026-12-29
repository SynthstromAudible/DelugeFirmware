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
#include "model/note/note_row.h"
#include "board_config.h"
#include "board_layout.hpp"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "io/midi/midi_device.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/channel/take_repeats.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum_name.h"
#include "model/drum/gate_drum.h"
#include "model/edits/edit.h"
#include "model/edits/note_address_for.h"
#include "model/edits/param_address_for.h"
#include "model/edits/record_expression_value.h"
#include "model/edits/set_param_value.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/note/ahead_repeat.h"
#include "model/note/mpe_capture.h"
#include "model/note/note.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_tree.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/param_set.h"
#include "modulation/params/staged_repeat.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "playback/playhead_checks.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/clip_player.h"
#include "processing/players/player_block.h"
#include "processing/players/playing_value.h"
#include "processing/players/row_player.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/doc_note_row.h"
#include "project/edit_guard.h"
#include "project/interpolation.h"
#include "project/iterance.h"
#include "project/main_keys.h"
#include "project/note.h"
#include "project/note_address.h"
#include "project/note_codec.h"
#include "project/note_probability.h"
#include "project/param_address.h"
#include "project/sequence_direction.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/while_recording.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
#include "util/container/ordered_pos_vector.h"
#include "util/exceptions.h"
#include "util/functions.h"
#include "util/notify.h"
#include "util/render_model_writes.h"
import std.compat;
import deluge.base.text.hex;
import deluge.base.text.ascii;
import deluge.base.contract;
import deluge.serialization.value;
import deluge.note_devices.arp.params;

using namespace deluge::site::literals;
#include "model/model_log.h"
#include <string.h>

using deluge::model::model_log;

using deluge::players::RowPlayer;
using deluge::project::Iterance;

namespace {

/// @return The player of @p row in its clip @p timeline, claimed off the render and found on it; else @p scratch,
///         fresh, whose state goes with it.
RowPlayer& player_of(TimelineCounter* timeline, const NoteRow& row, RowPlayer& scratch) {
	RowPlayer* player = deluge::players::row_player_to_write(*static_cast<InstrumentClip*>(timeline), row);
	return player != nullptr ? *player : scratch;
}

} // namespace

uint32_t NoteRow::nextSerial() {
	// Rows are made on the interaction tier and by loads on the storage tasks
	static std::atomic<uint32_t> next{0};
	return next.fetch_add(1, std::memory_order_relaxed) + 1;
}

NoteRow::NoteRow(int16_t newY) {
	y_ = newY; // a new row takes its colour when it joins a clip (InstrumentClip::colour_new_row)
	drum = nullptr;
	firstOldDrumName = nullptr;
	exportStem = false;
}

// Deep-copy ctor. Every data member of NoteRow is handled here — audit against note_row.h when adding members:
//  - value/POD members: copied directly
//  - paramManager: default-constructed then deep-cloned through the clone()-dispatched path (fallible → throw)
//  - notes: the source's own, deep-copied (may throw), when it is unbound; a bound source's are its record's, which
//    the clone's record copy carries
//  - docNoteRow_: not copied — a copy starts unbound
//  - drum: pointer shared by design (the clone points at the same Drum)
//  - firstOldDrumName: NOT copied — a clone starts with no owned drum-name list
//  - play state: none here; the row's player is its clip's (processing/players/clip_player.h)
NoteRow::NoteRow(NoteRow const& other)
    : y_(other.y()), mutedBeforeStemExport(other.mutedBeforeStemExport), exportStem(other.exportStem), drum(other.drum),
      muteMIDICommand(other.muteMIDICommand), midiInput(other.midiInput),
      own_{.loop_length_if_independent = other.loopLengthIfIndependent(),
	       .colour_offset = other.colourOffset(),
	       .sequence_direction = other.sequenceDirectionMode(),
	       .muted = other.muted(),
	       .note_defaults = other.note_defaults(),
	       .notes = other.docNoteRow_ == nullptr ? other.own_.notes : NoteVector{}},
      loaded_notes_fingerprint_(other.loaded_notes_fingerprint_) {
	played_ = other.played(); // plays what its source played until its own clip's batch is taken
	// firstOldDrumName defaults to nullptr (OldDrumNameHead default ctor) — clones own no drum-name list.
	// Deep-clone the automation/param collections through the clone()-dispatched path.
	Error error = paramManager.cloneParamCollectionsFrom(&other.paramManager, true, true);
	if (error != Error::NONE) {
		throw deluge::exception::BAD_ALLOC;
	}
}

NoteRow& NoteRow::operator=(NoteRow const& other) {
	NoteRow tmp(other);     // the copy (may throw); its notes share other's chunks
	*this = std::move(tmp); // defaulted move-assign frees this row's old resources
	return *this;
}

void NoteRow::note_write() const {
	const deluge::project::Song* model = docNoteRow_.model();
	if (model == nullptr) {
		return;
	}
	if (deluge::memory::onRenderTier()) {
		deluge::note_model_write(deluge::ModelWriteSite::NOTE_ROW);
		return;
	}
	model->note_row(*docNoteRow_);
}

void NoteRow::grow_take_length(int32_t by) {
	extend_playback(heard_loop_length() + by);
}

void NoteRow::land_take_length() {
	const int32_t grown = playback_length();
	if (grown > loopLengthIfIndependent()) {
		write_loop_length(grown);
	}
}

void NoteRow::take_back_repeat(int32_t length) {
	using deluge::model::AheadRepeat;
	const int32_t at = ahead.at.load(std::memory_order_relaxed);
	if (at == AheadRepeat::kNone) {
		return;
	}
	if (at != length) {
		ahead.clear(); // the render has played into it: the take holds it now
		return;
	}
	const deluge::project::EditGuard guard{deluge::project::ModelEdit::RowRecord};
	const int32_t from = notes().first_at_or_after(at);
	if (from < std::ssize(notes())) {
		NoteVector& written = write_notes();
		written.erase(written.begin() + from, written.end());
	}
	if (ahead.edited_pos != AheadRepeat::kNone) {
		const int32_t i = notes().first_at_or_after(ahead.edited_pos);
		if (i < std::ssize(notes()) && notes()[i].pos == ahead.edited_pos) {
			write_notes()[i].length = ahead.edited_length;
		}
	}
	ahead.clear();
}

void NoteRow::bindDocNoteRow(deluge::project::DocNoteRow* d, const deluge::project::Song* model) {
	if (d == docNoteRow_) {
		return;
	}
	// One section for the whole handover: the render reads notes() and must never find them between holders
	const deluge::project::EditGuard guard{deluge::project::ModelEdit::Nodes};
	if (docNoteRow_ != nullptr) {
		own_.notes.swap(docNoteRow_->notes); // the row held none while bound
		// The record's fields, which a restore may have written alone, the row's own from here on
		y_ = docNoteRow_->y;
		own_.muted = docNoteRow_->muted;
		own_.colour_offset = docNoteRow_->colour_offset;
		own_.loop_length_if_independent = docNoteRow_->loop_length_if_independent;
		own_.sequence_direction = docNoteRow_->sequence_direction;
		own_.note_defaults = docNoteRow_->note_defaults;
	}
	docNoteRow_.set(d, model);
	if (d != nullptr) {
		if (!own_.notes.empty()) {
			d->notes.swap(own_.notes);
		}
		own_ = {.sequence_direction = SequenceDirection::OBEY_PARENT}; // the record holds the row's fields from here
	}
}

NoteRow::~NoteRow() {
	deleteOldDrumNames(false);
}

void NoteRow::deleteParamManager(bool shouldUpdatePointer) {
	paramManager.destructAndForgetParamCollections();
}

void NoteRow::deleteOldDrumNames(bool shouldUpdatePointer) {
	DrumName* oldFirstOldDrumName = firstOldDrumName; // Don't touch the original variable - for speed
	while (oldFirstOldDrumName) {
		DrumName* toDelete = oldFirstOldDrumName;
		oldFirstOldDrumName = oldFirstOldDrumName->next;
		toDelete->~DrumName();
		delugeDealloc(toDelete);
	}

	if (shouldUpdatePointer) {
		firstOldDrumName = nullptr;
	}
}

namespace {
/// Moves the last of @p notes' range [@p first, @p last) back to where its position sorts among the others: a reversed
/// repeat's wrapped note, written after the reversed notes it starts before.
void sort_last_into_place(NoteVector& notes, int32_t first, int32_t last) {
	for (int32_t i = last - 1; i > first && notes[i - 1].pos > notes[i].pos; --i) {
		std::swap(notes[i - 1], notes[i]);
	}
}
} // namespace

// Post-clone flatten of a reversed sequence. The row was already deep-copied (copy ctor) reverse-agnostically;
// here we reverse the notes + automation in place (only if this row effectively plays reversed) and collapse
// the direction mode to OBEY_PARENT. Owned-move semantics: the notes are
// moved out and rebuilt reversed (no aliasing).
Error NoteRow::flattenReverse(ModelStackWithNoteRow* modelStack) {
	int32_t effectiveLength = modelStack->getLoopLength();
	int32_t numNotes = std::ssize(notes());
	bool flatteningReversingNow = (getEffectiveSequenceDirectionMode(modelStack) == SequenceDirection::REVERSE);

	Error error = Error::NONE;

	if (flatteningReversingNow) {
		// Reverse the automation (nodes were copied reverse-agnostically by the copy ctor).
		try {
			paramManager.flattenReverseAutomation(effectiveLength);
		} catch (deluge::exception&) {
			return Error::INSUFFICIENT_RAM;
		}

		if (numNotes) {
			// Move the owned notes out, then rebuild them reversed into a fresh buffer.
			NoteVector oldNotes = std::move(notes());
			write_notes().clear();
			error = deluge::error_of(write_notes().insert_at(0, numNotes));
			if (error == Error::NONE) {

				InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

				// If yes note tails...
				if (clip->allowNoteTails(modelStack)) {
					int32_t numNotesBesidesWrapping = numNotes;

					// Look at the final note, to see if it's wrapping and deal with that.
					{
						Note* oldNote = &oldNotes[numNotes - 1];
						int32_t finalNoteOvershoot = oldNote->pos + oldNote->length - effectiveLength;
						if (finalNoteOvershoot > 0) {
							numNotesBesidesWrapping--;
							Note* newNote = &write_notes()[numNotesBesidesWrapping];
							newNote->pos = effectiveLength - finalNoteOvershoot;
							newNote->length = oldNote->length;
							newNote->probability = static_cast<uint8_t>(oldNote->probability);
							newNote->velocity = static_cast<uint8_t>(oldNote->velocity);
							newNote->lift = static_cast<uint8_t>(oldNote->lift);
							newNote->anchor = oldNote->anchor;
							newNote->iterance = oldNote->iterance;
							newNote->fill = static_cast<uint8_t>(oldNote->fill);
						}
					}

					for (int32_t iOld = 0; iOld < numNotesBesidesWrapping; iOld++) {
						int32_t iNew = numNotesBesidesWrapping - 1 - iOld;

						Note* oldNote = &oldNotes[iOld];
						Note* newNote = &write_notes()[iNew];

						int32_t newPos = effectiveLength - oldNote->pos - oldNote->length;
						newNote->pos = newPos;
						newNote->length = oldNote->length;
						newNote->probability = static_cast<uint8_t>(oldNote->probability);
						newNote->velocity = static_cast<uint8_t>(oldNote->velocity);
						newNote->lift = static_cast<uint8_t>(oldNote->lift);
						newNote->anchor = oldNote->anchor;
						newNote->iterance = oldNote->iterance;
						newNote->fill = static_cast<uint8_t>(oldNote->fill);
					}
					if (numNotesBesidesWrapping < numNotes) {
						sort_last_into_place(write_notes(), 0, numNotes);
					}
				}

				// No-tails (e.g. one-shot samples):
				else {

					Note* firstNote = &oldNotes[0];
					bool anythingAtZero = (firstNote->pos == 0);

					for (int32_t iOld = 0; iOld < numNotes; iOld++) {
						int32_t iNew = -iOld - !anythingAtZero;
						if (iNew < 0) {
							iNew += numNotes;
						}
						Note* oldNote = &oldNotes[iOld];
						Note* newNote = &write_notes()[iNew];

						int32_t newPos = -oldNote->pos;
						if (newPos < 0) {
							newPos += effectiveLength;
						}
						newNote->pos = newPos;
						newNote->length = 1;
						newNote->probability = static_cast<uint8_t>(oldNote->probability);
						newNote->velocity = static_cast<uint8_t>(oldNote->velocity);
						newNote->lift = static_cast<uint8_t>(oldNote->lift);
						newNote->anchor = oldNote->anchor;
						newNote->iterance = oldNote->iterance;
						newNote->fill = static_cast<uint8_t>(oldNote->fill);
					}
				}
			}
			// oldNotes holds the notes moved out of the row, and lets them go on destruction.
		}
	}

	if (sequenceDirectionMode() != SequenceDirection::PINGPONG) {
		setSequenceDirectionModeRaw(SequenceDirection::OBEY_PARENT);
	}
	// Pingponging won't have been flattened by a single clone. And we may be about to flatten it with a
	// generateRepeats(), so need to keep this designation for now.

	return error;
}

// initialize row square info array before we iterate through the note row to store square info
void NoteRow::initRowSquareInfo(std::span<SquareInfo, kDisplayWidth> rowSquareInfo, bool anyNotes, SquareEdges edges) {
	for (int32_t x = 0; x < kDisplayWidth; x++) {
		initSquareInfo(rowSquareInfo[x], anyNotes, x, edges);
	}
}

void NoteRow::initSquareInfo(SquareInfo& squareInfo, bool anyNotes, int32_t x, SquareEdges edges) {
	squareInfo.firstNote = nullptr;
	// if there's notes, get square boundaries (start and end pos)
	// so that we can compare where notes are relative to the square
	// e.g. are they inside the square, extending into the square (tail), etc.
	if (anyNotes) {
		squareInfo.squareStartPos = edges[x];
		squareInfo.squareEndPos = edges[x + 1];
	}
	// if there's no notes, no need to get square position info
	// because we won't be checking for note placement relative to square
	// boundaries
	else {
		squareInfo.squareStartPos = 0;
		squareInfo.squareEndPos = 0;
	}
	squareInfo.squareType = SQUARE_NO_NOTE;
	squareInfo.numNotes = 0;
	squareInfo.averageVelocity = 0;
	squareInfo.probability = 0;
	squareInfo.iterance = deluge::project::kIteranceOff;
	squareInfo.fill = 0;
	squareInfo.isValid = true;
}

/// get info about squares for display at current zoom level
void NoteRow::getRowSquareInfo(int32_t effectiveLength, SquareEdges edges,
                               std::span<SquareInfo, kDisplayWidth> rowSquareInfo) {
	bool anyNotes = std::ssize(notes());

	initRowSquareInfo(rowSquareInfo, anyNotes, edges);

	// if there are notes, we'll iterate through the note row to store info about each note found
	// in each square of the note row currently displayed on the grid
	// if there are no notes, then the row square info array is initialized to 0
	if (anyNotes) {
		// find the end position of the last square at current xZoom and xScroll resolution
		// it will be the minimum of the width of the grid (kDisplayWidth) or the note row length
		int32_t lastNoteSquareEndPos = std::min(edges[kDisplayWidth], effectiveLength);

		// find the last square that we will iterate from: the last whose left edge is at or before the tick before
		// that end (a column of no time shares its left edge with the next, which is the one found)
		const int32_t lastSquare =
		    static_cast<int32_t>(std::ranges::upper_bound(edges, lastNoteSquareEndPos - 1) - edges.begin()) - 1;

		// Start by finding the last note to begin *before the right-edge* of the note row displayed
		int32_t i = notes().first_at_or_after(lastNoteSquareEndPos) - 1;

		// Get that last note (nullptr if i == -1, i.e. all notes lie at/after the right edge)
		const Note* note = notes().try_get(i);

		// now we're going to iterate backwards from right edge
		// in order to update all squares in the note row with the note info
		for (int32_t x = lastSquare; x >= 0; x--) {
			addNotesToSquareInfo(effectiveLength, rowSquareInfo[x], i, &note);
		}

		// calculate average velocity for each square
		// for the notes found above, cumulative velocity info was saved
		// now we'll convert those cumulative velocity totals into averages
		// based on the number of notes in each square
		// this is only required if there is more than one note in a square
		for (int32_t x = 0; x <= lastSquare; x++) {
			calculateSquareAverages(rowSquareInfo[x]);
		}
	}
}

/// get info about the notes in this square at current zoom level
void NoteRow::getSquareInfo(int32_t x, int32_t effectiveLength, SquareEdges edges, SquareInfo& squareInfo) {
	bool anyNotes = std::ssize(notes());

	initSquareInfo(squareInfo, anyNotes, x, edges);

	if (anyNotes) {
		// don't process this square if the note row is shorter
		if (squareInfo.squareStartPos < effectiveLength) {
			// Start by finding the last note to begin *before the right-edge* of the square
			int32_t i = notes().first_at_or_after(squareInfo.squareEndPos) - 1;

			// Get that last note (nullptr if i == -1, i.e. all notes lie at/after the square's right edge)
			const Note* note = notes().try_get(i);

			// Update square info with note info found
			addNotesToSquareInfo(effectiveLength, squareInfo, i, &note);

			// calculate average velocity for each square
			// for the notes found above, cumulative velocity info was saved
			// now we'll convert those cumulative velocity totals into averages
			// based on the number of notes in each square
			// this is only required if there is more than one note in a square
			calculateSquareAverages(squareInfo);
		}
	}
}

/// iterate through a specific square
/// returns whether a note square on the grid is:
/// 1) empty (SQUARE_NO_NOTE)
///	2) has one note which is aligned to the very first position in the square (SQUARE_NOTE_HEAD)
/// 3) has multiple notes or one note which is not aligned to the very first position (SQUARE_BLURRED)
/// 4) the square is part of a tail of a previous note (SQUARE_NOTE_TAIL)
/// returns number of notes in a square
/// returns average velocity for a square
void NoteRow::addNotesToSquareInfo(int32_t effectiveLength, SquareInfo& squareInfo, int32_t& noteIndex,
                                   const Note** note) {
	bool gotFirstNoteParams = false;
	// does the note fall within the square we're looking at
	if (*note && ((*note)->pos >= squareInfo.squareStartPos) && ((*note)->pos < squareInfo.squareEndPos)) {
		while ((noteIndex >= 0)
		       && (*note && ((*note)->pos >= squareInfo.squareStartPos) && ((*note)->pos < squareInfo.squareEndPos))) {
			squareInfo.numNotes += 1;

			if (squareInfo.numNotes == 1 && (*note)->pos == squareInfo.squareStartPos) {
				squareInfo.squareType = SQUARE_NOTE_HEAD;
			}
			else {
				squareInfo.squareType = SQUARE_BLURRED;
			}

			// we'll convert this to an average once we're done counting the number of notes
			// and summing all note velocities in this square
			squareInfo.averageVelocity += (*note)->velocity;
			if (!gotFirstNoteParams) {
				squareInfo.firstNote = (*note);
				squareInfo.probability = (*note)->probability;
				squareInfo.iterance = (*note)->iterance;
				squareInfo.fill = (*note)->fill;
				gotFirstNoteParams = true;
			}

			// ok we've used this note, so let's move to next one (nullptr once we pass the first note,
			// noteIndex == -1, which drops us out of the loop and into the wrap-around branch below)
			noteIndex--;
			*note = notes().try_get(noteIndex);
		}
	}
	// Or if the note starts left of this square, or there's no note there which means we'll look at the final
	// one wrapping around...
	else if ((*note && (*note)->pos < squareInfo.squareStartPos) || (noteIndex == -1)) {
		bool wrapping = (noteIndex == -1);
		if (wrapping) {
			*note = notes().try_get_last();
		}
		int32_t noteEnd = (*note)->pos + (*note)->length;
		if (wrapping) {
			noteEnd -= effectiveLength;
		}

		// If that note's tail does overlap into this square...
		if (noteEnd > squareInfo.squareStartPos) {
			squareInfo.firstNote = *note;
			squareInfo.numNotes += 1;
			squareInfo.squareType = SQUARE_NOTE_TAIL;
			squareInfo.averageVelocity += (*note)->velocity;
			squareInfo.probability = (*note)->probability;
			squareInfo.iterance = (*note)->iterance;
			squareInfo.fill = (*note)->fill;
		}
	}
}

/// calculate average velocity for this square based on info on notes
/// previously obtained by calling NoteRow::getRowSquareInfo or NoteRow::getSquareInfo
/// and NoteRow::addNotesToSquareInfo
void NoteRow::calculateSquareAverages(SquareInfo& squareInfo) {
	if (squareInfo.numNotes > 1) {
		squareInfo.averageVelocity = squareInfo.averageVelocity / squareInfo.numNotes;
	}
}

Error NoteRow::addCorrespondingNotes(int32_t targetPos, int32_t newNotesLength, uint8_t velocity,
                                     ModelStackWithNoteRow* modelStack, bool allowNoteTails) {

	uint32_t wrapEditLevel = ((InstrumentClip*)modelStack->getTimelineCounter())->getWrapEditLevel();
	int32_t posWithinEachScreen = (uint32_t)targetPos % wrapEditLevel;
	int32_t effectiveLength = modelStack->getLoopLength();

	if (newNotesLength > wrapEditLevel) {
		newNotesLength = wrapEditLevel;
	}

	int32_t numScreensToAddNoteOn =
	    (uint32_t)(effectiveLength + wrapEditLevel - posWithinEachScreen - 1) / wrapEditLevel;

	// Allocate all the working memory we're going to need for this operation - that's arrays for searchPos and
	// resultingIndexes
	int32_t* __restrict__ searchTerms = (int32_t*)deluge::memory::alloc_fast(numScreensToAddNoteOn * sizeof(int32_t));
	if (!searchTerms) {
		return Error::INSUFFICIENT_RAM;
	}

	// Make new NoteVector to copy into as we go through each screen - and pre-allocate the max amount of memory we
	// might need
	NoteVector newNotes;
	int32_t newNotesInitialSize = std::ssize(notes()) + numScreensToAddNoteOn;
	Error error = deluge::error_of(newNotes.insert_at(0, newNotesInitialSize));
	if (error != Error::NONE) {
		delugeDealloc(searchTerms);
		return error;
	}

	// Populate big list of all the positions we want to insert a note (plus 1)
	int32_t searchPosThisScreen = posWithinEachScreen + 1;
	for (int32_t i = 0; i < numScreensToAddNoteOn; i++) {
		searchTerms[i] = searchPosThisScreen;
		searchPosThisScreen += wrapEditLevel;
	}

	// Search for all those positions. Will return the indexes of the next note at GREATER_OR_EQUAL to that position
	notes().search_multiple(searchTerms, numScreensToAddNoteOn);

	int32_t nextIndexToCopyFrom = 0;
	int32_t nextIndexToCopyTo = 0;

	Note* __restrict__ sourceNote = nullptr;
	Note* __restrict__ destNote = nullptr;

	// For each screen we're going to add a note on, copy all notes prior to (and including) the insertion point
	for (int32_t screenIndex = 0; screenIndex < numScreensToAddNoteOn; screenIndex++) {

		int32_t thisResultingIndex = searchTerms[screenIndex];

		// Copy all notes before this one (which is to the right of the insertion pos, so if there is already
		// one at the insertion pos, we'll be copying that too.
		while (nextIndexToCopyFrom < thisResultingIndex) {
			sourceNote = &write_notes()[nextIndexToCopyFrom];
			destNote = &newNotes[nextIndexToCopyTo];

			*destNote = *sourceNote;

			nextIndexToCopyFrom++;
			nextIndexToCopyTo++;
		}

		int32_t posThisScreen = screenIndex * wrapEditLevel + posWithinEachScreen;
		int32_t prevNoteMaxLength;

		// If haven't copied any Notes since last insertion (and remember, there won't always be an insertion because
		// there might already be a note there), then we do want to insert a new one, but not modify any old ones
		if (!sourceNote) {
			goto addNewNote;
		}

		// If we're here cos there's a sourceNote, that always means there's also a destNote, and the two refer to the
		// same note from the user's perspective (though in different arrays).

		// Or if the last thing we did was copy some Notes (including possibly the last one being already *at* the
		// insertion pos for the previous screen)...
		prevNoteMaxLength = posThisScreen - destNote->pos;
		if (prevNoteMaxLength > 0) {

			// Make sure that Note (in its copied destination) doesn't extend past the insertion pos...
			if (destNote->length > prevNoteMaxLength) {
				destNote->length = prevNoteMaxLength;
			}

addNewNote:
			sourceNote = nullptr; // Reset it - we now (briefly) will not have copied any notes since inserting this one

			// And insert a new note at the position within this screen
			destNote = &newNotes[nextIndexToCopyTo];
			destNote->pos = posThisScreen;
			destNote->velocity = static_cast<uint8_t>(velocity);
			destNote->lift = static_cast<uint8_t>(kDefaultLiftValue);
			destNote->probability = static_cast<uint8_t>(getDefaultProbability());
			destNote->iterance = getDefaultIterance();
			destNote->fill = static_cast<uint8_t>(getDefaultFill(modelStack));

			int32_t newLength;

			// If there are more notes coming up to the right, just make sure we're not gonna eat into em
			if (std::ssize(notes()) > thisResultingIndex) {
				Note* nextNote = &write_notes()[thisResultingIndex];
				newLength = std::min(newNotesLength, (nextNote->pos - posThisScreen));
			}

			// Otherwise, make sure we don't eat into the first note when we wrap back around
			else {
				Note* firstNote = &write_notes()[0];
				newLength = std::min(newNotesLength, (firstNote->pos + effectiveLength - posWithinEachScreen));
			}

			destNote->length = newLength;

			nextIndexToCopyTo++;
		}
	}

	// Deallocate working memory - no longer needed
	delugeDealloc(searchTerms);

	// Copy the final notes too - after the insertion-point on the final screen
	while (nextIndexToCopyFrom < std::ssize(notes())) {
		sourceNote = &write_notes()[nextIndexToCopyFrom];
		destNote = &newNotes[nextIndexToCopyTo];

		*destNote = *sourceNote;

		nextIndexToCopyFrom++;
		nextIndexToCopyTo++;
	}

	// For the final note (which could be either one we copied or one we inserted) make sure it doesn't wrap around and
	// eat into the first note (which also could have been either copied or inserted)
	if (destNote && nextIndexToCopyTo >= 2) {
		Note* __restrict__ firstNote = &newNotes[0];

		int32_t maxLengthThisNote = effectiveLength - destNote->pos + firstNote->pos;
		if (destNote->length > maxLengthThisNote) {
			destNote->length = maxLengthThisNote;
		}
	}

	// Delete any Notes we initially created (we create in bulk for efficiency) but then ended up not using
	int32_t numToDelete = newNotesInitialSize - nextIndexToCopyTo;
	if (numToDelete > 0) {
		newNotes.erase(newNotes.begin() + nextIndexToCopyTo, newNotes.begin() + nextIndexToCopyTo + numToDelete);
	}

	// Swap the new temporary note data into the permanent place
	write_notes().swap(newNotes);

	notes().test_sequentiality("E318");

	((InstrumentClip*)modelStack->getTimelineCounter())->expectEvent();

	return Error::NONE;
}

int32_t NoteRow::getDefaultProbability() {
	return note_defaults().probability;
}

Iterance NoteRow::getDefaultIterance() {
	return note_defaults().iterance;
}

int32_t NoteRow::getDefaultFill(ModelStackWithNoteRow* modelStack) {
	if (modelStack->song->isFillModeActive()) {
		return std::to_underlying(deluge::project::FillMode::FILL);
	}
	else {
		return note_defaults().fill;
	}
}

// This gets called after we've scrolled and attempted to drag notes. And for recording. Returns distanceToNextNote, or
// 0 on fail.
int32_t NoteRow::attemptNoteAdd(int32_t pos, int32_t length, int32_t velocity, int32_t probability, Iterance iterance,
                                int32_t fill, ModelStackWithNoteRow* modelStack) {

	int32_t loopLength = modelStack->getLoopLength();
	const int32_t played = played_until(loopLength); // a take's repeat ahead is past the loop

	int32_t i = 0;
	int32_t distanceToNextNote = loopLength;

	if (played != 0) {
		// If there's already a Note overlapping this space, we can't.
		i = notes().first_at_or_after(pos + 1);
		int32_t iLeft = i - 1;
		bool wrappingLeft = (iLeft == -1);
		if (wrappingLeft) {
			iLeft = played - 1;
		}
		const Note* noteLeft = &notes()[iLeft];
		int32_t noteLeftEnd = noteLeft->pos + noteLeft->length;
		if (wrappingLeft) {
			noteLeftEnd -= loopLength;
		}

		if (noteLeftEnd > pos) {
			return 0;
		}

		// Figure out distanceToNextNote
		int32_t iRight = i;
		bool wrappingRight = (iRight == played);
		if (wrappingRight) {
			iRight = 0;
		}
		const Note* noteRight = &notes()[iRight];
		int32_t noteRightStart = noteRight->pos;
		if (wrappingRight) {
			noteRightStart += loopLength;
		}
		distanceToNextNote = noteRightStart - pos;

		// Ok, there was no Note there, so let's make one
	}

	length = std::min(length, distanceToNextNote); // Limit length
	if (length <= 0) {
		length = 1; // Special case where note added at the end of linear record must temporarily be allowed to eat into
		            // note at position 0
	}
	Error error = deluge::error_of(write_notes().insert_keyed(i, pos));
	if (error != Error::NONE) {
		return 0;
	}
	Note* newNote = &write_notes()[i];
	newNote->length = length;
	newNote->velocity = static_cast<uint8_t>(velocity);
	newNote->lift = static_cast<uint8_t>(kDefaultLiftValue);
	newNote->probability = static_cast<uint8_t>(probability);
	newNote->iterance = iterance;
	newNote->fill = static_cast<uint8_t>(fill);

	modelStack->getTimelineCounter()->expectEvent();
	return distanceToNextNote;
}

// Returns distanceToNextNote, or 0 on fail.
int32_t NoteRow::attemptNoteAddReversed(ModelStackWithNoteRow* modelStack, int32_t pos, int32_t velocity,
                                        bool allowingNoteTails) {

	int32_t loopLength = modelStack->getLoopLength();
	// The length-1 note will be placed at pos-1.
	int32_t insertionPos = pos - (int32_t)allowingNoteTails;
	if (insertionPos < 0) {
		insertionPos += loopLength;
	}

	int32_t i = 0;
	int32_t distanceToNextNote = loopLength;

	const int32_t played = played_until(loopLength); // a take's repeat ahead is past the loop
	if (played != 0) {
		i = notes().first_at_or_after(insertionPos + 1);
		int32_t iLeft = i - 1;
		bool wrappingLeft = (iLeft == -1);
		if (wrappingLeft) {
			iLeft = played - 1;
		}
		const Note* noteLeft = &notes()[iLeft];
		int32_t noteLeftEnd = noteLeft->pos + noteLeft->length;
		if (wrappingLeft) {
			noteLeftEnd -= loopLength;
		}

		if (noteLeftEnd > insertionPos) {
			return 0;
		}

		distanceToNextNote = pos - noteLeftEnd;

		// Ok, there was no Note there, so let's make one
	}

	Error error = deluge::error_of(write_notes().insert_keyed(i, insertionPos));
	if (error != Error::NONE) {
		return 0;
	}
	Note* newNote = &write_notes()[i];
	newNote->length = 1;
	newNote->velocity = static_cast<uint8_t>(velocity);
	newNote->lift = static_cast<uint8_t>(kDefaultLiftValue);
	newNote->probability = static_cast<uint8_t>(getDefaultProbability());
	newNote->iterance = getDefaultIterance();
	newNote->fill = static_cast<uint8_t>(getDefaultFill(modelStack));

	modelStack->getTimelineCounter()->expectEvent();

	return distanceToNextNote;
}

Error NoteRow::clearArea(int32_t areaStart, int32_t areaWidth, ModelStackWithNoteRow* modelStack,
                         uint32_t wrapEditLevel, bool actuallyExtendNoteAtStartOfArea) {

	// If no Notes, nothing to do.
	if (notes().empty()) {
		return Error::NONE;
	}
	// It'd also be tempting to just abort if there were no notes within the area-to-clear, but remember, we also might
	// need to shorten note tails leading into that area

	int32_t effectiveLength = modelStack->getLoopLength();

	areaStart = (uint32_t)areaStart % wrapEditLevel;
	int32_t numScreens = (uint32_t)(effectiveLength - 1) / wrapEditLevel + 1;

	// Allocate all the working memory we're going to need for this operation - that's arrays for searchPos and
	// resultingIndexes
	int32_t* __restrict__ searchTerms = (int32_t*)deluge::memory::alloc_fast(numScreens * 2 * sizeof(int32_t));
	if (!searchTerms) {
		return Error::INSUFFICIENT_RAM;
	}

	// Make new NoteVector to copy into as we go through each screen - and pre-allocate the max amount of memory we
	// might need
	NoteVector newNotes;
	int32_t newNotesInitialSize = std::ssize(notes());
	Error error = deluge::error_of(newNotes.insert_at(0, newNotesInitialSize));
	if (error != Error::NONE) {
		delugeDealloc(searchTerms);
		return error;
	}

	// Populate big list of all the positions we want to search. There's one each for the start *and* the end of each
	// area
	int32_t areaStartThisScreen =
	    areaStart
	    + actuallyExtendNoteAtStartOfArea; // If actuallyExtendNoteAtStartOfArea, then only clear from 1 tick later
	int32_t areaEndThisScreen = areaStart + areaWidth;

	for (int32_t i = 0; i < (numScreens << 1); i++) {
		searchTerms[i] = areaStartThisScreen;
		i++;
		searchTerms[i] = areaEndThisScreen;

		areaStartThisScreen += wrapEditLevel;
		areaEndThisScreen += wrapEditLevel;
	}

	// Search for all those positions. Will return the indexes of the next note at GREATER_OR_EQUAL to that position
	notes().search_multiple(searchTerms, numScreens << 1);

	int32_t nextIndexToCopyFrom = 0;
	int32_t nextIndexToCopyTo = 0;

	// For each screen, copy all notes prior to area begin
	for (int32_t screenIndex = 0; screenIndex < numScreens; screenIndex++) {

		int32_t areaBeginIndexThisScreen = searchTerms[screenIndex << 1];

		Note* __restrict__ destNote = nullptr;

		// Copy all notes before this one (which is to the right of the area begin).
		while (nextIndexToCopyFrom < areaBeginIndexThisScreen) {
			Note* __restrict__ sourceNote = &write_notes()[nextIndexToCopyFrom];
			destNote = &newNotes[nextIndexToCopyTo];

			*destNote = *sourceNote;

			nextIndexToCopyFrom++;
			nextIndexToCopyTo++;
		}

		// If we copied some Notes just then, before the start of this area but after the previous one...
		if (destNote) {

			int32_t areaBeginPosThisScreen = screenIndex * wrapEditLevel + areaStart;

			// If we're actually looking for a Note right at the area-start, to extend to the full width...
			if (actuallyExtendNoteAtStartOfArea) {

				// If the Note does actually begin right at the area-start, make it the full area length
				if (destNote->pos == areaBeginPosThisScreen) {
					destNote->length = areaWidth;
				}

				// Or if it started earlier, then we'll flag everything to do with this area, including any clearing
				else {
					continue; // Crucially skip the final line of the loop, below, which says don't copy any more til
					          // after the area
				}
			}

			// Or, if we're just doing a plain old clear, then ensure the last Note doesn't extend into the area
			else {
				int32_t maxLengthThisNote = areaBeginPosThisScreen - destNote->pos;
				if (destNote->length > maxLengthThisNote) {
					destNote->length = maxLengthThisNote;
				}
			}
		}

		// Or if we didn't just copy any Notes, then only in the case that we're doing note-extending, don't bother
		// clearing the area
		else {
			if (actuallyExtendNoteAtStartOfArea) {
				continue;
			}
		}

		// And now, don't copy any more until the area end
		nextIndexToCopyFrom = searchTerms[(screenIndex << 1) + 1];
	}

	// Deallocate working memory - no longer needed
	delugeDealloc(searchTerms);

	Note* __restrict__ destNote = nullptr;

	// Copy the final notes too - after area end on the final screen
	while (nextIndexToCopyFrom < std::ssize(notes())) {
		Note* __restrict__ sourceNote = &write_notes()[nextIndexToCopyFrom];
		destNote = &newNotes[nextIndexToCopyTo];

		*destNote = *sourceNote;

		nextIndexToCopyFrom++;
		nextIndexToCopyTo++;
	}

	// If we copied some Notes after the final area, ensure the final Note doesn't wrap around into the first area
	if (destNote) {

		int32_t posNotAllowedToExtendPast;

		if (actuallyExtendNoteAtStartOfArea) {
			if (nextIndexToCopyTo < 2) {
				goto thatsDone;
			}
			Note* __restrict__ firstNote = &newNotes[0];
			posNotAllowedToExtendPast = firstNote->pos;
		}
		else {
			posNotAllowedToExtendPast = areaStart;
		}

		int32_t maxLengthThisNote = effectiveLength - destNote->pos + posNotAllowedToExtendPast;
		if (destNote->length > maxLengthThisNote) {
			destNote->length = maxLengthThisNote;
		}
	}
thatsDone:

	// Delete any Notes we initially created (we create in bulk for efficiency) but then ended up not using
	int32_t numToDelete = newNotesInitialSize - nextIndexToCopyTo;
	if (numToDelete > 0) {
		newNotes.erase(newNotes.begin() + nextIndexToCopyTo, newNotes.begin() + nextIndexToCopyTo + numToDelete);
	}

	// Swap the new temporary note data into the permanent place
	write_notes().swap(newNotes);

	notes().test_sequentiality("E319");

	((InstrumentClip*)modelStack->getTimelineCounter())->expectEvent();

	return Error::NONE;
}

std::optional<RecordedNoteEnd> NoteRow::recorded_note_end(uint32_t note_off_pos, ModelStackWithNoteRow* modelStack) {
	const int32_t effective_length = modelStack->getLoopLength();
	const int32_t played = played_until(effective_length); // a take's repeat ahead is past the loop
	if (played == 0) {
		return std::nullopt;
	}
	const bool reversed = modelStack->isCurrentlyPlayingReversed();
	const auto off = static_cast<int32_t>(note_off_pos);
	int32_t i = heard_notes().first_at_or_after(off + !reversed) - !reversed;
	bool wrapping = (i == -1 || i == played);
	int32_t length = 0;
	int32_t left = 0;
	if (wrapping && getEffectiveSequenceDirectionMode(modelStack) == SequenceDirection::PINGPONG) {
		// Pingponging: the end note of the direction the take plays, ended where the bounce reaches
		i = (played - 1) * reversed; // 0 playing forwards
		const Note& note = heard_notes()[i];
		left = note.pos * reversed; // 0 playing forwards
		length = reversed ? (effective_length - note.pos) : (note.pos + note.length);
		wrapping = false;
	}
	else {
		if (wrapping) {
			i = (played - 1) * !reversed;
		}
		const Note& note = heard_notes()[i];
		int32_t note_pos = note.pos;
		if (wrapping) {
			note_pos += reversed ? effective_length : -effective_length;
		}
		length = off - note_pos;
		if (reversed) {
			length = -length;
		}
		left = reversed ? off : note.pos;
	}
	// Never a note the whole loop long: a scenario can lead to that erroneously
	if (length >= effective_length) {
		return std::nullopt;
	}
	return RecordedNoteEnd{.index = i, .new_pos = left, .length = std::max(length, 1), .moves = wrapping && reversed};
}

// Caller must call expectEvent on Clip after this
Error NoteRow::editNoteRepeatAcrossAllScreens(int32_t editPos, int32_t squareWidth, ModelStackWithNoteRow* modelStack,
                                              uint32_t wrapEditLevel, int32_t newNumNotes) {

	int32_t numSourceNotes = std::ssize(notes());

	// If no Notes, nothing to do.
	if (!numSourceNotes) {
		return Error::NONE;
	}

	editPos = (uint32_t)editPos % wrapEditLevel;
	int32_t effectiveLength = modelStack->getLoopLength();

	// The "area" is the notes that'll get deleted as a result of the nudge *if* there's a note in each place
	int32_t areaStart = editPos;
	int32_t areaEnd = editPos + squareWidth;

	int32_t numScreens = (uint32_t)(effectiveLength - 1) / wrapEditLevel + 1;

	// Allocate all the working memory we're going to need for this operation - that's arrays for searchPos and
	// resultingIndexes
	int32_t* __restrict__ searchTerms = (int32_t*)deluge::memory::alloc_fast(numScreens * 2 * sizeof(int32_t));
	if (!searchTerms) {
		return Error::INSUFFICIENT_RAM;
	}

	bool wrappingLeft = false;

	// Make new NoteVector to copy into as we go through each screen - and pre-allocate the max amount of memory we
	// might need
	NoteVector newNotes;
	int32_t newNotesInitialSize = numSourceNotes + (newNumNotes - 1) * numScreens;
	Error error = deluge::error_of(newNotes.insert_at(0, newNotesInitialSize));
	if (error != Error::NONE) {
		delugeDealloc(searchTerms);
		return error;
	}

	// Populate big list of all the positions we want to search. There's one each for the start *and* the end of each
	// area
	int32_t areaStartThisScreen = areaStart;
	int32_t areaEndThisScreen = areaEnd;

	for (int32_t i = 0; i < (numScreens << 1); i++) {
		searchTerms[i] = areaStartThisScreen;
		i++;
		searchTerms[i] = areaEndThisScreen;

		areaStartThisScreen += wrapEditLevel;
		areaEndThisScreen += wrapEditLevel;
	}

	// Make sure the last area doesn't extend beyond the Clip length
	if (searchTerms[(numScreens << 1) - 1] > effectiveLength) {
		searchTerms[(numScreens << 1) - 1] = effectiveLength;
	}

	int32_t nextIndexToCopyFrom = 0;
	int32_t nextIndexToCopyTo = 0;

	// Search for all those positions. Will return the indexes of the next note at GREATER_OR_EQUAL to that position
	notes().search_multiple(searchTerms, numScreens << 1, numSourceNotes);

	// For each screen, copy all notes prior to area begin
	for (int32_t screenIndex = 0; screenIndex < numScreens; screenIndex++) {

		int32_t newNumNotesThisScreen = newNumNotes;
		int32_t squareWidthThisScreen = squareWidth;

		int32_t areaBeginPosThisScreen = wrapEditLevel * screenIndex + areaStart;

		// If on the final screen, we need to make sure our "area" doesn't overlap that
		if (screenIndex == numScreens - 1) {
			int32_t areaEndPosThisScreen = areaBeginPosThisScreen + squareWidthThisScreen;
			if (areaEndPosThisScreen > effectiveLength) {
				squareWidthThisScreen = effectiveLength - areaBeginPosThisScreen;
				model_log::debug("square width cut short:  {}"_f, newNumNotesThisScreen);

				// If that's ended up 0 or negative, there's nothing for us to do. Though there'd probably be no harm if
				// this check wasn't here, and in a perfect world maybe we'd check this before deciding how many search
				// terms?
				if (squareWidthThisScreen <= 0) {
					break; // Any further copying will still happen below, outside of loop
				}

				// And limit the number of notes, too
				if (newNumNotesThisScreen > squareWidthThisScreen) {
					newNumNotesThisScreen = squareWidthThisScreen;
				}
			}
		}

		int32_t areaBeginIndexThisScreen = searchTerms[screenIndex << 1];
		int32_t areaEndIndexThisScreen = searchTerms[(screenIndex << 1) + 1];
		int32_t oldNumNotesThisScreen = areaEndIndexThisScreen - areaBeginIndexThisScreen;

		int32_t copyNumRepeatingNotes = std::min(oldNumNotesThisScreen, newNumNotesThisScreen);
		int32_t copyUntil = areaBeginIndexThisScreen + copyNumRepeatingNotes;

		// Copy all notes before this one
		while (nextIndexToCopyFrom < copyUntil) {
			Note* __restrict__ sourceNote = &write_notes()[nextIndexToCopyFrom];
			Note* __restrict__ destNote = &newNotes[nextIndexToCopyTo];

			*destNote = *sourceNote;

			nextIndexToCopyFrom++;
			nextIndexToCopyTo++;
		}

		// If at least one note already existed...
		if (oldNumNotesThisScreen) {

			int32_t firstRepeatingNoteDestIndex = nextIndexToCopyTo - copyNumRepeatingNotes;

			// If adding more notes...
			if (oldNumNotesThisScreen < newNumNotesThisScreen) {

				// We'll need to get the attributes of that first note
				Note* __restrict__ firstNote = &newNotes[firstRepeatingNoteDestIndex];

				// Add in all the new notes we need
				int32_t stopAddingAt = firstRepeatingNoteDestIndex + newNumNotesThisScreen;
				while (nextIndexToCopyTo < stopAddingAt) {
					Note* __restrict__ destNote = &newNotes[nextIndexToCopyTo];
					*destNote = *firstNote;
					nextIndexToCopyTo++;
				}
			}

			// Now go over all those repeating notes and set their positions so they're spaced out
			for (int32_t n = 0; n < newNumNotesThisScreen; n++) {

				Note* __restrict__ newNote = &newNotes[firstRepeatingNoteDestIndex + n];

				int32_t newDistanceIn = squareWidthThisScreen * n / newNumNotesThisScreen;

				newNote->pos = areaBeginPosThisScreen + newDistanceIn;

				int32_t nextDistanceIn = squareWidthThisScreen * (n + 1) / newNumNotesThisScreen;

				newNote->length = std::min(newNote->length, (nextDistanceIn - newDistanceIn));
			}

			nextIndexToCopyFrom = areaEndIndexThisScreen;
		}
	}

	// Deallocate working memory - no longer needed
	delugeDealloc(searchTerms);

	// Copy the final notes too - after area end on the final screen
	while (nextIndexToCopyFrom < numSourceNotes) {
		Note* __restrict__ sourceNote = &write_notes()[nextIndexToCopyFrom];
		Note* __restrict__ destNote = &newNotes[nextIndexToCopyTo];

		*destNote = *sourceNote;

		nextIndexToCopyFrom++;
		nextIndexToCopyTo++;
	}

	// Delete any Notes we initially created (we create in bulk for efficiency) but then ended up not using
	int32_t numToDelete = newNotesInitialSize - nextIndexToCopyTo;
	if (numToDelete > 0) {
		newNotes.erase(newNotes.begin() + nextIndexToCopyTo, newNotes.begin() + nextIndexToCopyTo + numToDelete);
	}
	else if (numToDelete < 0) { // If we overshot somehow
		deluge::contract::fail("E329"_f);
	}

	// Swap the new temporary note data into the permanent place
	write_notes().swap(newNotes);

	notes().test_sequentiality("E328");

	return Error::NONE;
}

Error NoteRow::nudgeNotesAcrossAllScreens(int32_t editPos, ModelStackWithNoteRow* modelStack, uint32_t wrapEditLevel,
                                          int32_t nudgeOffset) {

	int32_t numSourceNotes = std::ssize(notes());

	// If no Notes, nothing to do.
	if (!numSourceNotes) {
		return Error::NONE;
	}

	editPos = (uint32_t)editPos % wrapEditLevel;
	int32_t effectiveLength = modelStack->getLoopLength();

	// The "area" is the notes that'll get deleted as a result of the nudge *if* there's a note in each place
	int32_t areaStart;
	int32_t areaEnd;
	if (nudgeOffset < 0) {
		areaStart = editPos - 1;
		areaEnd = editPos;
	}
	else {
		areaStart = editPos + 1;
		areaEnd = editPos + 2;
	}

	int32_t numScreens = (uint32_t)(effectiveLength - 1) / wrapEditLevel + 1;

	// Allocate all the working memory we're going to need for this operation - that's arrays for searchPos and
	// resultingIndexes
	int32_t* __restrict__ searchTerms = (int32_t*)deluge::memory::alloc_fast(numScreens * 2 * sizeof(int32_t));
	if (!searchTerms) {
		return Error::INSUFFICIENT_RAM;
	}

	bool wrappingLeft = false;

	// Make new NoteVector to copy into as we go through each screen - and pre-allocate the max amount of memory we
	// might need
	NoteVector newNotes;
	int32_t newNotesInitialSize = numSourceNotes;
	Error error = deluge::error_of(newNotes.insert_at(0, newNotesInitialSize));
	if (error != Error::NONE) {
		delugeDealloc(searchTerms);
		return error;
	}

	// Populate big list of all the positions we want to search. There's one each for the start *and* the end of each
	// area
	// TODO: we could really do all this with only 1 search term per screen
	int32_t areaStartThisScreen = areaStart;
	int32_t areaEndThisScreen = areaEnd;

	for (int32_t i = 0; i < (numScreens << 1); i++) {
		searchTerms[i] = areaStartThisScreen;
		i++;
		searchTerms[i] = areaEndThisScreen;

		areaStartThisScreen += wrapEditLevel;
		areaEndThisScreen += wrapEditLevel;
	}

	int32_t nextIndexToCopyFrom = 0;
	int32_t nextIndexToCopyTo = 0;
	Note* __restrict__ destNote = nullptr;

	// Deal with wrapping right
	if (nudgeOffset >= 0 && (numScreens - 1) * wrapEditLevel + editPos + 1 == effectiveLength) {
		Note* __restrict__ lastSourceNote = &write_notes()[numSourceNotes - 1];
		if (lastSourceNote->pos == effectiveLength - 1) {
			model_log::debug("wrapping right"_f);
			destNote = &newNotes[nextIndexToCopyTo];
			*destNote = *lastSourceNote;
			destNote->pos = 0;

			// Check whether that's chopped off any Note at pos 0 which wouldn't itself get nudged to the right
			Note* __restrict__ firstSourceNote = &write_notes()[0];
			if (firstSourceNote->pos == 0 && editPos != 0) {
				nextIndexToCopyFrom = 1;
			}

			// And now, that note we wrapped around, ensure its length isn't too long
			Note* __restrict__ nextSourceNote = &write_notes()[nextIndexToCopyFrom];
			int32_t maxLength = nextSourceNote->pos;
			if (destNote->length > maxLength) {
				// But only if that next note won't itself get nudged!
				if (((uint32_t)nextSourceNote->pos % wrapEditLevel) != editPos) {
					model_log::debug("constraining length in right wrap"_f);
					destNote->length = maxLength;
				}
			}

			destNote = nullptr;  // We don't want to do anything further to this Note below like we normally would after
			                     // copying a nudge one
			numSourceNotes--;    // Don't copy the last one when we get to it - we've just done it
			nextIndexToCopyTo++; // We've now copied our first destination note
		}
	}

	// Search for all those positions. Will return the indexes of the next note at GREATER_OR_EQUAL to that position
	notes().search_multiple(searchTerms, numScreens << 1, numSourceNotes);

	bool firstNoteGotNudgedLeft = false;
	bool nextNoteGetsNudgedLeft = false;

	// For each screen, copy all notes prior to area begin
	for (int32_t screenIndex = 0; screenIndex < numScreens; screenIndex++) {

		int32_t areaBeginIndexThisScreen = searchTerms[screenIndex << 1];

		// Copy all notes before this one (which is to the right of the area begin).
		while (nextIndexToCopyFrom < areaBeginIndexThisScreen) {
			Note* __restrict__ sourceNote = &write_notes()[nextIndexToCopyFrom];
			destNote = &newNotes[nextIndexToCopyTo];

			*destNote = *sourceNote;
			if (nextNoteGetsNudgedLeft) {
				nextNoteGetsNudgedLeft = false;
				destNote->pos--;
			}

			nextIndexToCopyFrom++;
			nextIndexToCopyTo++;
		}

		// If nudging left...
		if (nudgeOffset < 0) {

			// Is there an actual note for us to nudge left?
			int32_t nudgeNoteIndex = searchTerms[(screenIndex << 1) + 1];
			if (nudgeNoteIndex < numSourceNotes) {

				int32_t preNudgeNotePos = wrapEditLevel * screenIndex + editPos;
				Note* __restrict__ noteToNudge = &write_notes()[nudgeNoteIndex];

				if (noteToNudge->pos == preNudgeNotePos) {
					// Ok, we've got one we'll be nudging left.
					model_log::debug("nudging note left"_f);

					if (preNudgeNotePos == 0) {
						wrappingLeft = true;
						nextIndexToCopyFrom = nudgeNoteIndex + 1; // Skip it
					}

					else {

						// Make sure the previous one won't eat into this one
						if (destNote) {
							int32_t postNudgeNotePos = preNudgeNotePos - 1;
							int32_t maxLength = postNudgeNotePos - destNote->pos;
							if (destNote->length > maxLength) {
								model_log::debug("constraining length of prev note"_f);
								destNote->length = maxLength;
							}
						}
						else {
							firstNoteGotNudgedLeft = true;
						}

						// Now copy / nudge the note to nudge
						nextNoteGetsNudgedLeft = true;
						nextIndexToCopyFrom = nudgeNoteIndex;
					}
				}
			}
		}

		// If nudging right...
		else {
			// We've already copied the nudge note, if there was one.

			if (destNote) {
				int32_t preNudgeNotePos = wrapEditLevel * screenIndex + editPos;

				// If there was a nudge note, it will be the last one we copied. If so...
				if (destNote->pos == preNudgeNotePos) {
					model_log::debug("nudging note right"_f);

					int32_t postNudgeNotePos = preNudgeNotePos + 1;
					destNote->pos = postNudgeNotePos; // Nudge it

					nextIndexToCopyFrom =
					    searchTerms[(screenIndex << 1) + 1]; // Skip any Notes that'll get deleted (only now that we
						                                     // know we actually have nudged a Note)

					int32_t maxLength;

					// Now look to the next source Note
					if (nextIndexToCopyFrom < numSourceNotes) { // If there's more Notes
						Note* __restrict__ nextNote = &write_notes()[nextIndexToCopyFrom];
						maxLength =
						    nextNote->pos - postNudgeNotePos; // If it's too close, restrict the nudged note's length

						// But only if that next note won't itself get nudged!
						if ((nextNote->pos % wrapEditLevel) == editPos) {
							continue;
						}
					}
					else { // Or if there's no more Notes, in which case wrap length
						Note* __restrict__ firstNote = &newNotes[0];
						maxLength = firstNote->pos + effectiveLength - postNudgeNotePos;
						model_log::debug("potentially wrapping note length"_f);
					}

					if (destNote->length > maxLength) {
						model_log::debug("constraining right-nudged note length"_f);
						destNote->length = maxLength;
					}
				}
			}
		}
	}

	// Deallocate working memory - no longer needed
	delugeDealloc(searchTerms);

	// Copy the final notes too - after area end on the final screen
	while (nextIndexToCopyFrom < numSourceNotes) {
		Note* __restrict__ sourceNote = &write_notes()[nextIndexToCopyFrom];
		destNote = &newNotes[nextIndexToCopyTo];

		*destNote = *sourceNote;
		if (nextNoteGetsNudgedLeft) {
			nextNoteGetsNudgedLeft = false;
			destNote->pos--;
		}

		nextIndexToCopyFrom++;
		nextIndexToCopyTo++;
	}

	// If a nudged note wrapped around left
	if (wrappingLeft) {
		model_log::debug("placing left-wrapped nudged note at end"_f);

		int32_t nudgedPos = effectiveLength - 1;

		// Check out the right-most destination note before adding this one...
		if (nextIndexToCopyTo > 0) {
			Note* __restrict__ prevNote = &newNotes[nextIndexToCopyTo - 1];

			// Perhaps that's right where we want our Note - in which case overwrite it
			if (prevNote->pos == nudgedPos) {
				nextIndexToCopyTo--;
			}

			// Otherwise, just check it's not too long
			else {
				int32_t maxLength = nudgedPos - prevNote->pos;
				if (prevNote->length > maxLength) {
					prevNote->length = maxLength;
				}
			}
		}

		Note* __restrict__ sourceNote = &write_notes()[0];
		destNote = &newNotes[nextIndexToCopyTo];

		*destNote = *sourceNote;
		destNote->pos = nudgedPos;

		nextIndexToCopyTo++;
	}
	// Or a less extreme case where we just nudged the very first Note left and it didn't wrap - but we still need to
	// check the final Note's length
	else if (firstNoteGotNudgedLeft) {
		model_log::debug("checking cos first note got nudged left"_f);
		Note* __restrict__ firstDestNote = &newNotes[0];
		int32_t maxLength = firstDestNote->pos + effectiveLength - destNote->pos;
		if (destNote->length > maxLength) {
			model_log::debug("yup, constraining last note's length"_f);
			destNote->length = maxLength;
		}
	}

	// Delete any Notes we initially created (we create in bulk for efficiency) but then ended up not using
	int32_t numToDelete = newNotesInitialSize - nextIndexToCopyTo;
	if (numToDelete > 0) {
		newNotes.erase(newNotes.begin() + nextIndexToCopyTo, newNotes.begin() + nextIndexToCopyTo + numToDelete);
	}

	// Swap the new temporary note data into the permanent place
	write_notes().swap(newNotes);

	notes().test_sequentiality("E327");

	return Error::NONE;
}

Error NoteRow::quantize(ModelStackWithNoteRow* modelStack, int32_t increment, int32_t amount, uint32_t seed) {
	if (notes().empty()) {
		// Nothing to do, and checking this now makes some later logic simpler
		return Error::NONE;
	}

	int32_t halfIncrement = increment / 2;
	int32_t effectiveLength = modelStack->getLoopLength();

	// Apply quantization/humanization
	int32_t noteWriteIdx = 0;
	int32_t lastPos = std::numeric_limits<int32_t>::min();
	for (auto i = 0; i < std::ssize(notes()); ++i) {
		Note* note = &write_notes()[i];
		int32_t destination = ((note->pos - 1 + halfIncrement) / increment) * increment;
		if (amount < 0) { // Humanize
			int32_t hmAmout = trunc(random_from(seed, halfIncrement / 2) - (increment / float{kQuantizationPrecision}));
			destination = note->pos + hmAmout;
		}
		int32_t distance = destination - note->pos;
		distance = (distance * abs(amount)) / kQuantizationPrecision;
		int32_t newPos = note->pos + distance;
		Note* writeNote = &write_notes()[noteWriteIdx];
		if (newPos != lastPos) {
			// The previously written note will not end up zero-length if we inserted this note as a new one so we're
			// safe to write this one and increment the write position.
			//
			// XXX(sapphire): maybe we should do something clever with merging the notes?
			// Consider this situation:
			//       Note A:  ----
			//       Note B:      ---
			// Quantize pos:  ^
			//
			// The current code will create a single note with length 4, but maybe we should merge them (1 note of
			// length 7) or use the shorter length/newer note (length 3)
			//
			// All 3 choices are reasonable in different scenarios and it's not clear which one the user actually wants.
			// This is further complicated by the potential for the notes to have difference in other parameters --
			// Velocity and Probability/Iteration

			*writeNote = *note;
			writeNote->pos = newPos;
			noteWriteIdx++;
		}
		lastPos = newPos;
	}

	// Delete the scrap notes after zero-length elimination.
	if (noteWriteIdx < std::ssize(notes())) {
		write_notes().erase(write_notes().begin() + noteWriteIdx, write_notes().end());
	}

	int32_t finalNumElements = std::ssize(notes());

	// If the first note has ended up with a negative position, we need to rotate the vector left by the number of notes
	// with a negative position
	{
		int32_t rotateAmount = 0;
		while (rotateAmount < finalNumElements && notes()[rotateAmount].pos < 0) {
			rotateAmount++;
		}

		// We make a memory-speed tradeoff here and only rotate by 1 note at a time. It would be more CPU-efficient to
		// have a buffer of rotateAmount notes and cycle the notes through there, but creating such a buffer requires
		// allocation which makes it not worthwhile in the common case of only rotating by 1 or 2 notes.
		// The rotation reorders the record's notes, which the render reads only as published: it holds nothing.
		while (rotateAmount >= 0) {
			// Swap the notes to the right, so the note with a negative position ends up at the end.
			int32_t lastNoteIdx = finalNumElements - 1;
			for (auto i = 1; i < finalNumElements; ++i) {
				std::swap(write_notes()[i - 1], write_notes()[i]);
			}
			write_notes()[lastNoteIdx].pos += effectiveLength;

			rotateAmount--;
		}
	}

	// Similarly, if the last note has ended up with a position greater than the effectiveLength, we need to rotate the
	// note vector to the right.
	{
		int32_t rotateAmount = 0;
		while (rotateAmount < std::ssize(notes())
		       && notes()[finalNumElements - rotateAmount - 1].pos >= effectiveLength) {
			rotateAmount++;
		}

		// See comment in the left rotation about why we rotate one note at a time
		while (rotateAmount > 0) {
			// Swap the notes to the left, so the note with a too-large position ends up at the start
			for (auto i = finalNumElements - 1; i > 0; i--) {
				std::swap(write_notes()[i - 1], write_notes()[i]);
			}
			write_notes()[0].pos -= effectiveLength;
			rotateAmount--;
		}
	}

	// Fix up note lengths so there are no overlaps
	for (auto i = 1; i < std::ssize(notes()); ++i) {
		Note* curr = &write_notes()[i - 1];
		Note* next = &write_notes()[i];

		auto maxLength = next->pos - curr->pos;
		curr->length = std::min(curr->length, maxLength);
	}

	// Handle the wrapping of the last note to the first note
	if (std::ssize(notes()) > 1) {
		Note* curr = &write_notes()[std::ssize(write_notes()) - 1];
		Note* next = &write_notes()[0];

		auto maxLength = (effectiveLength - curr->pos) + next->pos;
		curr->length = std::min(maxLength, curr->length);
	}

	notes().test_sequentiality("E452");
	return Error::NONE;
}

void NoteRow::deleteNoteByPos(ModelStackWithNoteRow* modelStack, int32_t pos) {
	if (notes().empty()) {
		return;
	}

	int32_t i = notes().first_at_or_after(pos);
	Note* note = write_notes().try_get(i);
	if (!note) {
		return;
	}
	if (note->pos != pos) {
		return;
	}

	deleteNoteByIndex(i);

	((InstrumentClip*)modelStack->getTimelineCounter())->expectEvent();
}

void NoteRow::deleteNoteByIndex(int32_t index) {

	Note* note = write_notes().try_get(index);
	if (!note) {
		return;
	}

	write_notes().erase(write_notes().begin() + index);
}

// note is usually supplied as NULL, and that means you don't get the lift-velocity
void NoteRow::stopCurrentlyPlayingNote(ModelStackWithNoteRow* modelStack, bool actuallySoundChange, const Note* note) {
	RowPlayer scratch;
	RowPlayer& player = player_of(modelStack->getTimelineCounter(), *this, scratch);
	if (!player.sounding()) {
		return;
	}
	if (actuallySoundChange) {
		playNote(false, modelStack, note);
	}
	player.set_sounding(false);
}

SequenceDirection NoteRow::getEffectiveSequenceDirectionMode(ModelStackWithNoteRow const* modelStack) {
	if (heard_direction() == SequenceDirection::OBEY_PARENT) {
		return ((Clip*)modelStack->getTimelineCounter())->sequenceDirectionMode;
	}
	else {
		return heard_direction();
	}
}

// Returns num ticks til next event
int32_t NoteRow::processCurrentPos(ModelStackWithNoteRow* modelStack, int32_t ticksSinceLast,
                                   PendingNoteOnList* pendingNoteOnList) {

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();
	RowPlayer scratch;
	RowPlayer& player = player_of(modelStack->getTimelineCounter(), *this, scratch);

	int32_t effectiveLength = modelStack->getLoopLength();
	bool playingReversedNow = modelStack->isCurrentlyPlayingReversed();
	bool didPingpong = false;

	// If we have an independent play-pos, we need to check if we've reached the end (right of left) of this NoteRow.
	if (hasIndependentPlayPos()) {

		// Remember, the row's position has already been incremented during call to Clip::incrementPos().

		// Deal with recording from session to arrangement.
		if (heard_loop_length() // Only if independent *length* - which isn't always the case when we have
		                        // independent play pos.
		    && playbackHandler.recording == RecordingMode::ARRANGEMENT
		    && player.pos() == (playingReversedNow ? 0 : effectiveLength) // If reached end (or start) of row length.
		    && clip->isArrangementOnlyClip()) {

			alignas(ModelStackWithAutoParam) char otherModelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithNoteRow* otherModelStackWithNoteRow =
			    clip->duplicateModelStackForClipBeingRecordedFrom(modelStack, otherModelStackMemory);

			NoteRow* otherNoteRow = otherModelStackWithNoteRow->getNoteRowAllowNull();

			if (otherNoteRow) {

				// The notes are already past the length, written ahead by the drain (keepNoteRepeatsAhead()); the
				// render grows the length into them. The interaction tier appends the repeat's automation before its
				// next job
				if (!repeat_ready(effectiveLength)) {
					deluge::channel::note_take_repeat_late();
				}
				grow_take_length(otherNoteRow->heard_loop_length());
				effectiveLength = heard_loop_length(); // Re-get, since we changed it.

				deluge::modulation::appendRepeatIntoRowCopies(*this, modelStack, otherModelStackWithNoteRow);
				// The repeat plays from its staged snapshots, published here
				(void)deluge::modulation::swapStagedRowRepeat(*this, modelStack, otherModelStackWithNoteRow);
				deluge::modulation::countRowRepeat(*this);
				deluge::modulation::takeLoopEnded(*clip, this);
			}
		}

		if (playingReversedNow) {

			// If actually got left of zero, it's time to loop, and normally this wouldn't happen if pingponging
			// because direction changes right when we hit zero.
			if (player.pos() < 0) {
				player.set_pos(player.pos() + effectiveLength);
			}

			// Normally we do the pingpong when we hit pos 0, so the direction will change and we'll start going
			// right again now, in time for NoteRows and stuff to know the direction as they're processed and
			// predict what notes we're going to hit next etc.
			if (!player.pos()) { // Possibly only just became the case
				player.set_repeat_count(player.repeat_count() + 1);
				if (getEffectiveSequenceDirectionMode(modelStack) == SequenceDirection::PINGPONG) {
					player.set_pos(-player.pos()); // In case it did get left of zero.
					playingReversedNow = !playingReversedNow;
					player.set_reversed(playingReversedNow);
					didPingpong = true;
				}
			}
		}
		else {

			int32_t ticksTilEnd = effectiveLength - player.pos();
			if (ticksTilEnd <= 0) { // Yes, note it might not always arrive directly at the end. When (Audio)
			                        // Clip length is shortened,
				// the lastProcessedPos is altered, but it could be that many swung ticks have actually passed
				// since we last processed, so there might be a big jump forward and we end up past the loop
				// point.

				player.set_pos(player.pos() - effectiveLength);
				player.set_repeat_count(player.repeat_count() + 1);

				if (getEffectiveSequenceDirectionMode(modelStack) == SequenceDirection::PINGPONG) {
					// Normally we'll have hit the exact loop point, meaning lastProcessedPos will have wrapped
					// to 0, above. But just in case we went further, and need to wrap back to somewhere nearish
					// the right-hand edge of the Clip...
					if (player.pos() > 0) {
						player.set_pos(effectiveLength - player.pos());
					}
					playingReversedNow = !playingReversedNow;
					player.set_reversed(playingReversedNow);
					didPingpong = true;
				}
			}
		}
	}

	int32_t ticksTilNextParamManagerEvent = 2147483647;

	// The players the row's sets play from. A sound drum's player no switch has bound yet is bound now, where it stands
	Instrument& instrument = *static_cast<Instrument*>(clip->output);
	deluge::players::OwnerPlayers players = instrument.playersFor(*clip, *this);
	if (drum != nullptr && drum->type == DrumType::SOUND && players.instance == nullptr
	    && clip->output->type == OutputType::KIT && clip->output->getActiveClip() == clip) {
#if ALPHA_OR_BETA_VERSION
		deluge::players::playerDemandBinds++;
#endif
		static_cast<Kit*>(clip->output)->bindDrum(*static_cast<SoundDrum*>(drum));
		players = instrument.playersFor(*clip, *this);
	}
	// Stepped where a player has automation to step
	if (players.has_automation()) {
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow();

		if (didPingpong) {
			players.pingponged();
		}

		bool mayInterpolate = drum ? drum->type == DrumType::SOUND : (clip->output->type == OutputType::SYNTH);
		// We'll not interpolate for CV, just for efficiency. Since our CV output steps are limited anyway, this
		// is probably reasonably reasonable.

		if (const std::optional<int32_t> next = players.advance(deluge::players::advanceAt(
		        *modelStackWithThreeMainThings, ticksSinceLast, playingReversedNow, didPingpong, mayInterpolate))) {
			ticksTilNextParamManagerEvent = *next;
		}
	}

	int32_t ticksTilNextNoteEvent = 2147483647;
	// A take's row may hold its next repeat past its length: the notes that play are those within it
	const int32_t played = played_until(effectiveLength);
	int32_t effectiveCurrentPos = modelStack->getLastProcessedPos(); // May have got incremented above
	int32_t effectiveForwardPos =
	    playingReversedNow ? (effectiveLength - effectiveCurrentPos - 1) : effectiveCurrentPos;

	// If we've "arrived" at a note we actually just recorded, reset the ignore state
	if (effectiveForwardPos >= player.ignore_note_ons_before()
	    || (effectiveForwardPos < ticksSinceLast
	        && (effectiveForwardPos + effectiveLength - ticksSinceLast) >= player.ignore_note_ons_before())) {
		player.set_ignore_note_ons_before(0);
	}

	if (heard_muted()) {
noFurtherNotes:
		// If this NoteRow has independent length set, make sure we come back at its end. Otherwise, the Clip
		// handles this.
		if (heard_loop_length()) {
			ticksTilNextNoteEvent = effectiveCurrentPos;
			if (!playingReversedNow) {
				ticksTilNextNoteEvent = heard_loop_length() - ticksTilNextNoteEvent;
			}
			else if (!ticksTilNextNoteEvent) {
				ticksTilNextNoteEvent =
				    heard_loop_length(); // Wrap from 0 up to length. Need to do this when playing reversed.
			}
		}
	}

	else {
		bool justStoppedConstantNote = false;
		bool alreadySearchedBackwards = false;
		const Note* thisNote = nullptr;

		// If user is auditioning note...
		if (isAuditioning(modelStack)) {

			// If they've also just recorded a note and it was quantized later, we do need to keep an eye out
			// for it, despite the fact that we're auditioning.
			if (effectiveForwardPos < player.ignore_note_ons_before()) {
				goto currentlyOff;
			}

			// There's nothing else we can do.
			goto noFurtherNotes;
		}

		// If a note is currently playing, all we can do is see if it's stopped yet.
		if (player.sounding()) {

			if (played == 0) {
stopNote:
				// Ideally (but optionally) supply the note, so lift-velocity can be used
				stopCurrentlyPlayingNote(modelStack, true, thisNote);
			}
			else {

				// First search for the (should-be-existent) note which begins "earlier" than our current pos.
				int32_t searchLessThan = effectiveCurrentPos;

				// If we're playing backwards, we want to include notes whose pos is *equal* to the current pos,
				// which would mean ending right now (cos we're playing backwards).
				searchLessThan += (bool)playingReversedNow;
				// Buuut, a special condition for pingponging to allow notes touching the right-end of this Clip
				// / NoteRow to just keep sounding as the direction changes. Nah actually don't do that.
				//&& (effectiveCurrentPos || getEffectiveSequenceDirectionMode(modelStack) !=
				// SequenceDirection::PINGPONG));

				int32_t i = heard_notes().first_at_or_after(searchLessThan) - 1;
				bool wrapping = (i == -1);
				if (wrapping) {
					i = played - 1;
				}
				thisNote = &heard_notes()[i];

				// If playing reversed, we have to check that we've even reached this note yet. Maybe we
				// haven't, and there's actually no note that should be currently playing (e.g. after an undo).
				if (playingReversedNow) {
					int32_t posRelativeToNoteLeftEdge = effectiveCurrentPos - thisNote->pos;
					if (posRelativeToNoteLeftEdge < 0) {
						posRelativeToNoteLeftEdge += effectiveLength;
					}
					if (posRelativeToNoteLeftEdge >= thisNote->length) {
						goto stopNote; // This is probably fine as either ">" or ">="
					}
				}

				int32_t noteLateEdgePos = thisNote->pos; // Depending on play direction, this will be either the
				                                         // left or right edge of the Note.
				if (!playingReversedNow) {
					noteLateEdgePos += thisNote->length;
				}

				if (wrapping) {
					noteLateEdgePos -= effectiveLength;
				}

				ticksTilNextNoteEvent = noteLateEdgePos - effectiveCurrentPos;
				if (playingReversedNow) {
					ticksTilNextNoteEvent = -ticksTilNextNoteEvent;
				}

				// If note ends right now (or even earlier, which shouldn't normally happen but let's be
				// safe)...
				if (ticksTilNextNoteEvent <= 0) {

					// If it's a droning, full-length note...
					if (deluge::project::is_drone(*thisNote, effectiveLength)) {

						// If it's a cut-mode sample, though, we want it to stop, so it can get retriggered
						// again from the start. Same for time-stretching - although those can loop themselves,
						// caching comes along and stuffs that up, so let's just stop em.
						if (clip->output->type == OutputType::SYNTH
						    && clip->arpSettings.mode == ArpMode::OFF) { // For Sounds

							if (((SoundInstrument*)clip->output)->hasCutModeSamples(&clip->paramManager)) {
								goto stopNote;
							}

							if (((SoundInstrument*)clip->output)->hasAnyTimeStretchSyncing(&clip->paramManager)) {
								goto stopNote;
							}
						}
						else if (clip->output->type == OutputType::KIT && drum && drum->type == DrumType::SOUND
						         && clip->arpSettings.mode == ArpMode::OFF) { // For Kits
							if (((SoundDrum*)drum)->hasCutModeSamples(&paramManager)) {
								goto stopNote;
							}

							if (((SoundDrum*)drum)->hasAnyTimeStretchSyncing(&paramManager)) {
								goto stopNote;
							}
						}

						justStoppedConstantNote = true;
						player.set_sounding(false);
					}

					// Or normal case - just stop sounding the Note.
					else {
						goto stopNote;
					}
				}
			}
		}

		// Now, if no note is playing (even if that only became the case just now as one ended, above)...
		if (!player.sounding()) {
currentlyOff:
			ticksTilNextNoteEvent = 2147483647; // Do it again

			// If no Notes at all...
			if (played == 0) {
				goto noFurtherNotes;
			}

			// Or, more normally, when some Notes do exist...
			else {

				// We want to search for the next note which will sound (which depends on our play direction)...
				int32_t searchPos = effectiveCurrentPos;
				int32_t nextNoteI;

				bool allowingNoteTailsNow; // We'll only bother populating this if playingReversedNow

				// If playing reversed, a bunch of extra logic needs applying
				if (playingReversedNow) {
					allowingNoteTailsNow = clip->allowNoteTails(modelStack);

					// Special case for currentPos 0...
					if (searchPos == 0) {
						if (!allowingNoteTailsNow) {
							if (!alreadySearchedBackwards && played != 0 && !heard_notes()[0].pos) {
								nextNoteI = 0;
								goto gotValidNoteIndex;
							}
						}
						effectiveCurrentPos = effectiveLength;
						searchPos = effectiveLength;
					}

					// Or normal case, for all other currentPos's...
					else {
						// Basic case for say synth sounds, when playing reversed, is we want to stop sounding
						// each Note at its "pos". So it's appropriate to just search further-left than that.
						// But for one-shot sounds, we do still sound the Note at the "pos", so we need to
						// include that in the search so we'll see that Note now. But, not if we've actually
						// already sounded it just before (on previous loop of this code) and are now wanting to
						// search past it.
						searchPos += (!allowingNoteTailsNow && !alreadySearchedBackwards);
					}
				}

				// When playing reversed this wants one left of the lower bound (the old LESS), else the bound itself
				nextNoteI = heard_notes().first_at_or_after(searchPos) - (int32_t)playingReversedNow;

				// Or if no further Notes until end of this NoteRow...
				if (nextNoteI < 0 || nextNoteI >= played) {
					// If playing reversed, we might still want to try again, taking notice of a "wrapping" note
					// at the right-hand end of this NoteRow.
					if (playingReversedNow && allowingNoteTailsNow) {
						nextNoteI = played - 1;
					}

					// Otherwise, yeah, there are no further notes, so change course.
					else {
						goto noFurtherNotes;
					}
				}

				// Or if still here, we've decided on a valid note index
gotValidNoteIndex:
				const Note* nextNote = &heard_notes()[nextNoteI];
				int32_t newTicksTil = nextNote->pos - effectiveCurrentPos; // Assumes we're playing forwards - it'll get
				                                                           // modified just below otherwise

				// If playing reversed...
				if (playingReversedNow) {
					newTicksTil = -newTicksTil;

					// So long as notes have tails (e.g. they're synth sounds, not one-shot), we of course want
					// to start sounding the note at its right-most edge, which we'll hit a while sooner.
					if (allowingNoteTailsNow) {
						newTicksTil -= nextNote->length;
					}

					// If it's past the wrap-point, we don't care where the Note is anymore. But we might care
					// where the wrap-point is.
					if (newTicksTil < 0) {
						goto noFurtherNotes;
					}
				}

				// If we've arrived at a Note right now...
				if (newTicksTil <= 0) {
					if (effectiveForwardPos >= player.ignore_note_ons_before()) {
						playNote(true, modelStack, nextNote, 0, 0, justStoppedConstantNote, pendingNoteOnList);
					}

					// If playing reversed and not allowing note tails (i.e. doing one-shot drums), we're
					// already at the left-most edge of the note, so immediately stop it again
					// - and we'll then come back near here and look at the *next* Note further to the left, too
					if (playingReversedNow && !allowingNoteTailsNow) {
						alreadySearchedBackwards = true;
						thisNote = nextNote;
						goto stopNote;
					}

					newTicksTil =
					    nextNote->length; // Want this even if we're "skipping" playing the note (why exactly?)
				}

				ticksTilNextNoteEvent = newTicksTil;
			}
		}
	}

	return std::min(ticksTilNextNoteEvent, ticksTilNextParamManagerEvent);
}

bool NoteRow::isAuditioning(ModelStackWithNoteRow* modelStack) {
	Clip* clip = (Clip*)modelStack->getTimelineCounter();
	Output* output = clip->output;

	if (output->type == OutputType::KIT) {
		return drum && drum->auditioned;
	}
	else {
		return ((MelodicInstrument*)output)->notesAuditioned.contains(heard_y());
	}
}

// Only call if we already know the "next note" should have already started
void NoteRow::attemptLateStartOfNextNoteToPlay(ModelStackWithNoteRow* modelStack, const Note* note) {

	bool currentlyPlayingReversed = modelStack->isCurrentlyPlayingReversed();

	if (currentlyPlayingReversed && !((InstrumentClip*)modelStack->getTimelineCounter())->allowNoteTails(modelStack)) {
		// Not supported yet - would be tricky cos by the time it's "late", we'd be left of note->pos
		return;
	}

	int32_t numSwungTicksInSinceLastActionedOne = playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick();

	int32_t noteBeginsSoundingAtPos = note->pos;
	if (currentlyPlayingReversed) {
		noteBeginsSoundingAtPos += note->length; // We already know that allowNoteTails() is true, from check above
	}

	int32_t swungTicksAgo = modelStack->getLastProcessedPos() - noteBeginsSoundingAtPos;
	if (currentlyPlayingReversed) {
		swungTicksAgo = -swungTicksAgo;
	}
	swungTicksAgo += numSwungTicksInSinceLastActionedOne;

	int32_t effectiveLoopLength = modelStack->getLoopLength();

	if (swungTicksAgo < 0) {
		swungTicksAgo += effectiveLoopLength;

		// We also have to check and wrap if swungTicksAgo is >= length, which can happen when doing an
		// instant-(late)-start because the last actioned swung tick might have been a while ago, and so
		// clip->currentPos is sitting at some fairly high number (leading to a big swungTicksAgo), because the
		// expectation is it's about to wrap around when it gets a big increment when we do action a tick very
		// shortly. Seems to happen when instant-launching long Clips with short quantization, e.g. the one-bar
		// when no other Clips active. This obviously isn't really ideal - could we do something like
		// "actioning" the tick before we get here, to keep the numbers making more sense? Fix only applied 1
		// Mar 2021, for V3.1.6
	}
	else if (swungTicksAgo >= effectiveLoopLength) {
		swungTicksAgo -= effectiveLoopLength;
	}

	int32_t swungTicksBeforeLastActionedOne =
	    swungTicksAgo - numSwungTicksInSinceLastActionedOne; // This may end up negative, meaning after; that's ok

	int32_t noteOnTime = playbackHandler.getInternalTickTime(playbackHandler.lastSwungTickActioned
	                                                         - swungTicksBeforeLastActionedOne); // Might be negative!

	int32_t timeAgo = AudioEngine::audioSampleTimer - noteOnTime;

	model_log::debug("timeAgo:  {}"_f, timeAgo);

	if (timeAgo < 0) { // Gregory J got this. And Vinz
#if ALPHA_OR_BETA_VERSION
		deluge::base::notify::notice("E336"); // Popup only
#endif
		timeAgo = 0; // Just don't crash
	}

	/*
	if (playbackHandler.isInternalClockActive())
	    timeAgo += (((uint64_t)ticksAgo * currentSong->timePerTimerTickFraction + 4294967296 -
	playbackHandler.lastTimerTickDoneFraction) >> 32); // This sometimes ends up 1 sample off, I think - not
	quite sure why

	// TODO: that logic won't deliver a perfect result if the tempo has changed though, or there's an imperfect
	external clock source, or swing stuff...

	if (playbackHandler.lastInternalTickDone > 0) {
	    timeAgo += AudioEngine::audioSampleTimer - playbackHandler.timeLastInternalTick;
	}
	*/

	Sound* sound = nullptr;
	ParamManagerForTimeline* thisParamManager;
	if (drum && drum->type == DrumType::SOUND) {
		sound = (SoundDrum*)drum;
		thisParamManager = &paramManager;
	}
	else if (((Clip*)modelStack->getTimelineCounter())->output->type == OutputType::SYNTH) {
		sound = (SoundInstrument*)((Clip*)modelStack->getTimelineCounter())->output;
		thisParamManager = &modelStack->getTimelineCounter()->paramManager;
	}

	bool allows = false;

	if ((sound
	     && (allows =
	             sound->allowsVeryLateNoteStart(((InstrumentClip*)modelStack->getTimelineCounter()), thisParamManager)))
	    || timeAgo < kAmountNoteOnLatenessAllowed) {

		model_log::debug("doing late"_f);

		if (!allows) {
			swungTicksBeforeLastActionedOne = 0;
			timeAgo = 0; // For one-shot samples, we don't want the sample to start part-way through.
		}
		playNote(true, modelStack, note, swungTicksBeforeLastActionedOne, timeAgo);
	}
}
/// If a note is on in a SoundInstrument and it's allowed to have tails it might be a drone
bool NoteRow::check_for_note_still_sounding(ModelStackWithNoteRow* modelStack, SoundInstrument* output) {
	return (output)->noteIsOn(getNoteCode(), true)
	       && (output)->allowNoteTails(
	           modelStack
	               ->addOtherTwoThings(deluge::model::owner_of(*((Clip*)modelStack->getTimelineCounter())->output),
				                       &modelStack->getTimelineCounter()->paramManager)
	               ->addSoundFlags());
}
// Note may be NULL if it's a note-off, in which case you don't get lift-velocity
void NoteRow::playNote(bool on, ModelStackWithNoteRow* modelStack, const Note* thisNote, int32_t ticksLate,
                       uint32_t samplesLate, bool noteMightBeConstant, PendingNoteOnList* pendingNoteOnList) {
	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();
	Output* output = clip->output;

	if (output->type != OutputType::KIT) {
		// If it's a note-on, we'll send it "soon", after all note-offs

		if (on) {
			if (noteMightBeConstant) {

				// Special case for Sounds
				if (output->type == OutputType::SYNTH) {
					if (check_for_note_still_sounding(modelStack, static_cast<SoundInstrument*>(output))) {
						// Alright yup the note's still sounding from before - no need to do anything
					}

					// Or if those conditions failed, then yes we need to send the note again
					else {
						goto doSentNoteForMelodicInstrument;
					}
				}

				// Or for all other MelodicInstruments, we just don't send
			}
			else {

doSentNoteForMelodicInstrument:
				// If there's room in the buffer, store the note-on to send soon
				if (pendingNoteOnList && pendingNoteOnList->count < kMaxNumNoteOnsPending) {
storePendingNoteOn:
					pendingNoteOnList->pendingNoteOns[pendingNoteOnList->count].noteRow = this;
					pendingNoteOnList->pendingNoteOns[pendingNoteOnList->count].noteRowId = modelStack->noteRowId;
					pendingNoteOnList->pendingNoteOns[pendingNoteOnList->count].velocity = thisNote->velocity;
					pendingNoteOnList->pendingNoteOns[pendingNoteOnList->count].probability = thisNote->probability;
					pendingNoteOnList->pendingNoteOns[pendingNoteOnList->count].iterance = thisNote->iterance;
					pendingNoteOnList->pendingNoteOns[pendingNoteOnList->count].fill = thisNote->fill;
					pendingNoteOnList->pendingNoteOns[pendingNoteOnList->count].sampleSyncLength = thisNote->length;
					pendingNoteOnList->pendingNoteOns[pendingNoteOnList->count].ticksLate = ticksLate;
					pendingNoteOnList->count++;
				}
				// FIXME: this is almost certainly a bad idea, we can't handle more than 8-10 note ons per
				// render without culling Otherwise, just send it now.
				else {
					int16_t mpeValues[kNumExpressionDimensions];
					getMPEValues(modelStack, mpeValues);

					ModelStackWithThreeMainThings* modelStackWithThreeMainThings = modelStack->addOtherTwoThings(
					    deluge::model::owner_of(*((Clip*)modelStack->getTimelineCounter())->output),
					    &modelStack->getTimelineCounter()->paramManager);
					((MelodicInstrument*)output)
					    ->sendNote(modelStackWithThreeMainThings, true, getNoteCode(), mpeValues, MIDI_CHANNEL_NONE,
						           thisNote->velocity, thisNote->length, ticksLate, samplesLate);
				}
			}
		}

		// Or if a note-off, we can just send it now
		else {
			int32_t lift = kDefaultLiftValue;
			if (thisNote) {
				lift = thisNote->lift;
			}

			ModelStackWithThreeMainThings* modelStackWithThreeMainThings = modelStack->addOtherTwoThings(
			    deluge::model::owner_of(*((Clip*)modelStack->getTimelineCounter())->output),
			    &modelStack->getTimelineCounter()->paramManager);
			((MelodicInstrument*)output)
			    ->sendNote(modelStackWithThreeMainThings, false, getNoteCode(), nullptr, MIDI_CHANNEL_NONE, lift);
		}
	}
	else if (drum) {
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack->addOtherTwoThings(deluge::model::owner_of(*drum), &paramManager);

		if (on) {
			if (noteMightBeConstant && drum->hasActiveVoices()
			    && drum->allowNoteTails(modelStackWithThreeMainThings->addSoundFlags())) {
				// Alright yup the note's still sounding from before - no need to do anything
				if (drum->type == DrumType::SOUND) {
					((SoundDrum*)drum)->resetTimeEnteredState();
				}
			}
			else {

				// If there's room in the buffer, store the note-on to send soon
				if (pendingNoteOnList && pendingNoteOnList->count < kMaxNumNoteOnsPending) {
					goto storePendingNoteOn;
				}
				// FIXME: this is almost certainly a bad idea, we can't handle more than 8-10 note ons per
				// render without culling Otherwise, just send it now.
				else {
					int16_t mpeValues[kNumExpressionDimensions];
					getMPEValues(modelStack, mpeValues);

					ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
					    modelStack->addOtherTwoThings(deluge::model::owner_of(*drum), &paramManager);
					drum->kit->noteOnPreKitArp(modelStackWithThreeMainThings, drum, thisNote->velocity, mpeValues,
					                           MIDI_CHANNEL_NONE, thisNote->length, ticksLate, samplesLate);
				}
			}
		}
		else {
			int32_t lift = kDefaultLiftValue;
			if (thisNote) {
				lift = thisNote->lift;
			}

			drum->kit->noteOffPreKitArp(modelStackWithThreeMainThings, drum, lift);
		}
	}

	// And for all cases of a note-on, remember that that's what's happening, for later.
	if (on) {
		if (clip->allowNoteTails(modelStack)) {
			RowPlayer scratch;
			player_of(modelStack->getTimelineCounter(), *this, scratch).set_sounding(true);
		}
	}
}

bool shouldResumePlaybackOnNoteRowLengthSet = true; // Ugly hack global prevention thing.

void NoteRow::setLength(ModelStackWithNoteRow* modelStack, int32_t newLength,
                        int32_t oldPos, // Sometimes needs to be overridden
                        bool hadIndependentPlayPosBefore) {
	Clip* clip = (Clip*)modelStack->getTimelineCounter();

	bool playingReversedBefore = modelStack->isCurrentlyPlayingReversed();

	if (newLength < modelStack->getLoopLength()) {
		trimToLength(newLength, modelStack);
		oldPos = (uint32_t)oldPos % (uint32_t)newLength;
	}

	setLoopLengthIfIndependent((newLength == clip->loopLength()) ? 0 : newLength);

	if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(clip)) {
		deluge::playback::MoveSection section{"NoteRow::setLength"};
		deluge::playback::notePositionWrite();
		RowPlayer scratch;
		RowPlayer& player = player_of(modelStack->getTimelineCounter(), *this, scratch);
		player.set_pos(oldPos);
		player.set_reversed(playingReversedBefore); // Will have no effect if is/was in fact obeying parent Clip

		if (!hadIndependentPlayPosBefore) {
			player.set_repeat_count(clip->repeatCount);
		}

		if (shouldResumePlaybackOnNoteRowLengthSet) {
			resumePlayback(modelStack, true);
		}
	}
}

// Action may be NULL
void NoteRow::trimToLength(uint32_t newLength, ModelStackWithNoteRow* modelStack) {

	if (paramManager.containsAnyParamCollectionsIncludingExpression()) {
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow();
		paramManager.trimToLength(newLength, modelStackWithThreeMainThings);
	}

	trimNoteDataToNewClipLength(newLength);

	((Clip*)modelStack->getTimelineCounter())->expectEvent();
}

void NoteRow::trimNoteDataToNewClipLength(uint32_t newLength) {

	// If no notes at all, nothing to do
	if (notes().empty()) {
		return;
	}

	// If final note's tail doesn't reach past new length, also nothing to do
	Note* lastNote = write_notes().try_get_last();
	if (lastNote) { // Should always be one...
		int32_t maxLengthLastNote = newLength - lastNote->pos;
		if (lastNote->length <= maxLengthLastNote) {
			return;
		}
	}

	const int32_t newNumNotes = notes().first_at_or_after(newLength);
	write_notes().erase(write_notes().begin() + newNumNotes, write_notes().end());
	if (Note* last = write_notes().try_get_last();
	    last != nullptr && last->length > static_cast<int32_t>(newLength) - last->pos) {
		last->length = newLength - last->pos;
	}
}

// Set numRepeatsRounded to 0 to completely flatten iteration dependence
bool NoteRow::generateRepeats(ModelStackWithNoteRow* modelStack, uint32_t oldLoopLength, uint32_t newLoopLength,
                              int32_t numRepeatsRounded, bool repeatLanes) {

	bool pingponging = (getEffectiveSequenceDirectionMode(modelStack) == SequenceDirection::PINGPONG);

	if (repeatLanes) {
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow();
		paramManager.generateRepeats(modelStackWithThreeMainThings, oldLoopLength, newLoopLength, pingponging);
	}

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	if (sequenceDirectionMode() == SequenceDirection::PINGPONG) {
		// Pingponging is being flattened out, and although there are arguments either way, I think removing
		// that setting now is best.
		setSequenceDirectionModeRaw((clip->sequenceDirectionMode == SequenceDirection::REVERSE)
		                                ? SequenceDirection::FORWARD
										: SequenceDirection::OBEY_PARENT);
	}

	int32_t numNotesBefore = std::ssize(notes());

	if (!numNotesBefore) {
		return true;
	}

	// Deal with single droning note case - but don't do this for samples in CUT or STRETCH mode
	if (numNotesBefore == 1 && notes()[0].length == oldLoopLength) {
		Sound* sound = nullptr;
		ParamManagerForTimeline* paramManagerNow = nullptr;

		if (drum && drum->type == DrumType::SOUND) {
			sound = (SoundDrum*)drum;
			paramManagerNow = &paramManager;
		}

		else if (clip->output->type == OutputType::SYNTH) {
			sound = (SoundInstrument*)clip->output;
			paramManagerNow = &clip->paramManager;
		}

		if (!sound
		    || (!sound->hasCutModeSamples(paramManagerNow) && !sound->hasAnyTimeStretchSyncing(paramManagerNow))) {

			write_notes()[0].length = newLoopLength;
			return true;
		}
	}

	bool noteTailsAllowed;   // Will only get set if pingponging.
	int32_t lengthAfterWrap; // Will only get set if pingponging and noteTailsAllowed.

	if (pingponging) {

		int32_t numRepeatsRoundedUp = (uint32_t)(newLoopLength - 1) / (uint32_t)oldLoopLength + 1;

		// This is crude and lazy, but the amount of elements I'll create is rounded way up, and we'll delete
		// any extras, below.
		int32_t maxNewNumNotes = numNotesBefore * numRepeatsRoundedUp;
		Error error = deluge::error_of(write_notes().insert_at(numNotesBefore, maxNewNumNotes - numNotesBefore));
		if (error != Error::NONE) {
			return false;
		}

		int32_t highestNoteIndex = numNotesBefore - 1; // We'll keep counting this up.

		noteTailsAllowed = clip->allowNoteTails(modelStack);

		// If yes note tails...
		if (noteTailsAllowed) {

			// Investigate whether there's a wrapped note
			Note* lastNote = &write_notes()[numNotesBefore - 1];

			int32_t lengthBeforeWrap = oldLoopLength - lastNote->pos;
			lengthAfterWrap = lastNote->length - lengthBeforeWrap;
			bool anyWrapping = (lengthAfterWrap > 0);

			// If there is, we need to edit its length now, to reflect how it would have played in a pingpong
			// scenario.
			if (anyWrapping) {
				lastNote->length = lengthBeforeWrap << 1; // TODO: make sure this doesn't eat past the end-point...
			}

			for (int32_t r = 1; r < numRepeatsRoundedUp; r++) { // For each repeat

				for (int32_t iNewWithinRepeat = 0; iNewWithinRepeat < numNotesBefore; iNewWithinRepeat++) {
					int32_t iOld = iNewWithinRepeat;

					// If this pingpong repeat is reversing...
					if (r & 1) {
						iOld = numNotesBefore - 1 - iOld - anyWrapping;
						if (iOld < 0) {
							iOld = numNotesBefore - 1; // In case of wrapping
						}
					}

					const Note* oldNote = &notes()[iOld];
					int32_t newPos = oldNote->pos;
					int32_t newLength = oldNote->length;

					if (r & 1) {
						newPos = oldLoopLength - newPos - newLength;

						if (newPos < 0) { // This means we've got the wrapped note, while reversing
							newPos = oldLoopLength - lengthAfterWrap;
							newLength = lengthAfterWrap << 1;
						}
					}

					newPos += oldLoopLength * r;

					int32_t iNew = iNewWithinRepeat + numNotesBefore * r;
					Note* newNote = &write_notes()[iNew];
					newNote->pos = newPos;
					newNote->length = newLength;
					newNote->probability = static_cast<uint8_t>(oldNote->probability);
					newNote->velocity = static_cast<uint8_t>(oldNote->velocity);
					newNote->lift = static_cast<uint8_t>(oldNote->lift);
					newNote->anchor = oldNote->anchor;
					newNote->iterance = oldNote->iterance;
					newNote->fill = static_cast<uint8_t>(oldNote->fill);
				}
				const int32_t repeatStart = numNotesBefore * r;
				if ((r & 1) && anyWrapping) {
					sort_last_into_place(write_notes(), repeatStart, repeatStart + numNotesBefore);
				}
				// A partial final repeat keeps the notes that start before the new end, now they are in order
				int32_t kept = 0;
				while (kept < numNotesBefore && write_notes()[repeatStart + kept].pos < newLoopLength) {
					++kept;
				}
				if (kept != 0) {
					highestNoteIndex = repeatStart + kept - 1;
				}
				if (kept < numNotesBefore) {
					break;
				}
			}
		}

		// No-tails (e.g. one-shot samples):
		else {

			const Note* firstNote = &notes()[0];
			bool anythingAtZero = (firstNote->pos == 0);

			for (int32_t r = 1; r < numRepeatsRoundedUp; r++) { // For each repeat

				for (int32_t iNewWithinRepeat = 0; iNewWithinRepeat < numNotesBefore; iNewWithinRepeat++) {
					int32_t iOld = iNewWithinRepeat;

					// If this pingpong repeat is reversing...
					if (r & 1) {
						iOld = -iOld - !anythingAtZero;
						if (iOld < 0) {
							iOld += numNotesBefore;
						}
					}

					const Note* oldNote = &notes()[iOld];
					int32_t newPos = oldNote->pos;

					if (r & 1) {
						newPos = -newPos;
						if (newPos < 0) {
							newPos += oldLoopLength;
						}
					}

					newPos += oldLoopLength * r;
					if (newPos >= newLoopLength) {
						break; // Crude way of stopping part-way through the final repeat if it was only a
						       // partial one.
					}

					int32_t iNew = iNewWithinRepeat + numNotesBefore * r;
					Note* newNote = &write_notes()[iNew];
					newNote->pos = newPos;
					newNote->length = 1;
					newNote->probability = static_cast<uint8_t>(oldNote->probability);
					newNote->velocity = static_cast<uint8_t>(oldNote->velocity);
					newNote->lift = static_cast<uint8_t>(oldNote->lift);
					newNote->anchor = oldNote->anchor;
					newNote->iterance = oldNote->iterance;
					newNote->fill = static_cast<uint8_t>(oldNote->fill);

					highestNoteIndex = iNew;
				}
			}
		}

		// Delete any extra elements we didn't end up using.
		int32_t newNumNotes = highestNoteIndex + 1;
		int32_t numToDelete = maxNewNumNotes - newNumNotes;
		if (numToDelete) {
			write_notes().erase(write_notes().begin() + newNumNotes, write_notes().begin() + newNumNotes + numToDelete);
		}
	}

	else {
		write_notes().generate_repeats(oldLoopLength, newLoopLength);
	}

	// Ensure final note doesn't go on too long.
	if ((newLoopLength % oldLoopLength) != 0) {
		Note* lastNote = write_notes().try_get_last();
		int32_t maxNoteLength = newLoopLength - lastNote->pos;
		lastNote->length = std::min(lastNote->length, maxNoteLength);
	}

	// *** Take care of iteration dependence. ***
	// Largely because this function generates multiple repeats in one go, unlike clone() and appendNoteRow()
	// which only do one, we aim for efficiency by looking at each of the "source" notes in turn, and for each
	// of those, look at all its copies. The result may be that iteration dependence gets flattened entirely
	// (and you can force this by supplying numRepeatsRounded as 0), or if the Clip/NoteRow is still not going
	// to be as long as all of a note's iterations, then its iteration dependence will be modified to keep it
	// sounding the same, to the extent possible.

	// Go through each Note within the original length
	for (int32_t i = 0; i < numNotesBefore; i++) {
		Note* note = &write_notes()[i];
		// Copy what we need: the loop below can erase this note from the array (when its first repeat fails its
		// iterance), after which `note` points at a different note or at storage the array no longer uses
		Iterance iterance = note->iterance;
		int32_t pos = note->pos;
		int32_t noteLength = note->length;

		// If it's iteration dependent
		if (iterance != deluge::project::kIteranceOff) {
			int32_t divisor = iterance.divisor;
			bool first = iterance == deluge::project::kIteranceFirst;
			bool last = iterance == deluge::project::kIteranceLast;
			divisor = std::max<int32_t>(divisor, 1);

			int32_t newNumFullLoops = numRepeatsRounded ? newLoopLength / (uint32_t)(oldLoopLength * divisor) : 1;

			int32_t whichFullLoop = 0; // If newNumFullLoops is 0, this will never get above 0
			int32_t whichRepeatWithinLoop = 0;

			// Go through each copy of that original note (i.e. each repeat of oldLength)
			while (true) {
				int32_t whichRepeatTotal = whichFullLoop * divisor + whichRepeatWithinLoop;

				int32_t thisRepeatedNotePos = pos;

				if (pingponging && (whichRepeatTotal & 1)) {
					thisRepeatedNotePos = -thisRepeatedNotePos;
					if (noteTailsAllowed) {
						thisRepeatedNotePos += (oldLoopLength - noteLength);
						if (thisRepeatedNotePos < 0) {
							thisRepeatedNotePos =
							    oldLoopLength
							    - lengthAfterWrap; // This means we've got the wrapped note, while reversing.
						}
					}
					else {
						if (thisRepeatedNotePos < 0) {
							thisRepeatedNotePos += oldLoopLength;
						}
					}
				}

				thisRepeatedNotePos += oldLoopLength * whichRepeatTotal;

				if (thisRepeatedNotePos >= newLoopLength) {
					break;
				}

				int32_t thisRepeatedNoteI = notes().first_at_or_after(thisRepeatedNotePos);
				Note* thisRepeatedNote = write_notes().try_get(thisRepeatedNoteI);
				if (!thisRepeatedNote) {
					break; // Shouldn't happen...
				}

				int32_t iterationWithinDivisor = -1;
				// if we're first or last then check that first
				if ((first and whichFullLoop == 0) or (last and whichFullLoop == newNumFullLoops - 1)) {
					// condition is matched so keep this one
					iterationWithinDivisor = 0;
				}
				else if (first or last) {
					// in this case the first/last condition is not matched so delete it
					iterationWithinDivisor = -1;
				}
				else {
					// otherwise check through the divisor for a match
					for (int32_t iteration = 0; iteration < 8; iteration++) {
						if (iterance.steps[iteration]) {
							int32_t iterationWithinDivisorWithinRepeat =
							    numRepeatsRounded ? ((uint32_t)iteration % (uint32_t)numRepeatsRounded) : iteration;
							if (whichRepeatWithinLoop == iterationWithinDivisorWithinRepeat) {
								iterationWithinDivisor = iteration;
								break;
							}
						}
					}
				}

				if (iterationWithinDivisor == -1) {
					// All failed

					// If deleting the original one, those are what our for loop is currently iterating through,
					// so alter that process
					if (whichRepeatTotal == 0) {
						numNotesBefore--;
						i--;
					}

					write_notes().erase(write_notes().begin() + thisRepeatedNoteI);
				}
				else {

					Iterance newIterance;
					// in this case just keep the iterance as is - first stays first, last still last no matter what
					if (first or last) {
						newIterance = iterance;
					}
					else if (newNumFullLoops == 0) {
						// I think this bit is for, like, if we had a note doing 1of6, and we're doing two
						// repeats total on this Clip, well then to keep it sounding the same, we'd now need the
						// note to be a 1of3.
						int32_t newDivisor = (uint32_t)divisor / (uint32_t)numRepeatsRounded;
						if (newDivisor <= 1) {
							goto switchOff;
						}
						int32_t newIterationWithinDivisor =
						    (uint32_t)iterationWithinDivisor / (uint32_t)numRepeatsRounded;

						newIterance = Iterance{(uint8_t)newDivisor, 1 << newIterationWithinDivisor};
					}
					else {
switchOff:
						newIterance = deluge::project::kIteranceOff; // Switch off iteration dependence
					}

					thisRepeatedNote->iterance = newIterance;
				}
next:
				whichRepeatWithinLoop++;
				if (whichRepeatWithinLoop >= divisor) {
					whichRepeatWithinLoop = 0;
					whichFullLoop++;
				}
			}
		}
	}

	clip->expectEvent();
	return true;
}

void NoteRow::toggleMute(ModelStackWithNoteRow* modelStack, bool clipIsActiveAndPlaybackIsOn) {
	setMuted(!muted());

	if (clipIsActiveAndPlaybackIsOn) {
		// If we just muted it, make sure we're not playing a note
		if (muted()) {
			stopCurrentlyPlayingNote(modelStack);
		}

		// If we've just un-muted
		else {
			deluge::playback::MoveSection section{"NoteRow::toggleMute"};
			resumePlayback(modelStack, clipIsActiveAndPlaybackIsOn);
			((InstrumentClip*)modelStack->getTimelineCounter())->expectEvent();
		}
	}
}

void NoteRow::maybeStartLateNote(ModelStackWithNoteRow* modelStack, int32_t effectiveActualCurrentPos) {
	// See if our play-pos is inside of a note, which we might want to try playing...
	const int32_t played = played_until(modelStack->getLoopLength()); // a take's repeat ahead is past the loop
	if (played == 0) {
		return;
	}
	int32_t i = heard_notes().first_at_or_after(effectiveActualCurrentPos) - 1;
	bool wrapping = (i == -1);
	if (wrapping) {
		i = played - 1;
	}
	const Note* note = &heard_notes()[i];
	int32_t noteEnd = note->pos + note->length;
	if (wrapping) {
		noteEnd -= modelStack->getLoopLength();
	}

	if (noteEnd > effectiveActualCurrentPos) {
		// if we're not allowed we'll just come back here later (next tick)
		attemptLateStartOfNextNoteToPlay(modelStack, note);
	}
}
// Attempts (possibly late) start of any note at or overlapping the currentPos
void NoteRow::resumePlayback(ModelStackWithNoteRow* modelStack, bool clipMayMakeSound) {
	RowPlayer scratch;
	RowPlayer& player = player_of(modelStack->getTimelineCounter(), *this, scratch);
	if (noteRowMayMakeSound(clipMayMakeSound) && !player.sounding() && !isAuditioning(modelStack)) {

		if (heard_notes().empty()) {
			return;
		}

		int32_t effectiveActualCurrentPos = getLivePos(modelStack);

		if ((runtimeFeatureSettings.get(RuntimeFeatureSettingType::CatchNotes) == RuntimeFeatureStateToggle::On)) {
			maybeStartLateNote(modelStack, effectiveActualCurrentPos);
		}
	}

	player.set_ignore_note_ons_before(0);
}

// TODO: make this compatible with reverse playback
void NoteRow::silentlyResumePlayback(ModelStackWithNoteRow* modelStack) {

	const int32_t played = played_until(modelStack->getLoopLength()); // a take's repeat ahead is past the loop
	if (played == 0) {
		return; // No notes, so the play-pos can't be inside one (and the lookup below would have no element)
	}

	int32_t effectiveCurrentPos = modelStack->getLastProcessedPos(); // Why did we not opt for the "actual" one?

	// See if our play-pos is inside of a note
	int32_t i = heard_notes().first_at_or_after(effectiveCurrentPos) - 1;
	bool wrapping = (i == -1);
	if (wrapping) {
		i = played - 1;
	}
	const Note* note = &heard_notes()[i];
	int32_t noteEnd = note->pos + note->length;
	if (wrapping) {
		noteEnd -= modelStack->getLoopLength();
	}

	if (noteEnd > effectiveCurrentPos) {
		RowPlayer scratch;
		player_of(modelStack->getTimelineCounter(), *this, scratch).set_sounding(true);
	}
}

bool NoteRow::hasNoNotes() const {
	return notes().empty();
}

bool NoteRow::noteRowMayMakeSound(bool clipMayMakeSound) {
	return clipMayMakeSound && !heard_muted();
}

uint32_t NoteRow::getNumNotes() {
	return std::ssize(notes());
}

Error NoteRow::readSoundParams(Deserializer& reader, InstrumentClip* parentClip, Song* song,
                               int32_t readAutomationUpToPos) {

	paramManager.setupWithPatching();
	Sound::initParams(&paramManager);
	Sound::readParamsFromFile(reader, &paramManager, readAutomationUpToPos);
	return Error::NONE;
}

// The model reads a note's missing lift as the engine defaults it.
static_assert(kDefaultLiftValue == deluge::project::kDefaultLift);

Error NoteRow::readFromTree(Deserializer& reader, const deluge::serialization::Value& node, int32_t* minY,
                            InstrumentClip* parentClip, Song* song, int32_t readAutomationUpToPos) {
	using deluge::serialization::Value;
	auto& treeReader = deluge::storage::treeReaderOf(reader);
	drum = nullptr; // a kit row's drum is resolved by the clip's load, from the id read below
	int32_t newBendRange = -1;
	Error error = Error::NONE;

	// A kit row naming its drum by position is a form only released firmware wrote: tools/deluge-upgrade converts it
	// to drumId. Loaded as it stands, every row would come out drumless and each drum would lose the params its row
	// holds.
	if (node.find("drumIndex") != nullptr) {
		return Error::FILE_UNSUPPORTED;
	}

	// length first: a row of its own length bounds the param and note reads below; one of length 0 or less plays the
	// clip's, and keeps its bound
	if (const Value* n = node.find("length")) {
		setLoopLengthIfIndependent(stringToInt(n->str().c_str()));
		if (loopLengthIfIndependent() > 0) {
			readAutomationUpToPos = loopLengthIfIndependent();
		}
	}
	if (const Value* n = node.find("muted")) {
		setMuted(stringToInt(n->str().c_str()));
	}
	if (const Value* n = node.find("y")) {
		y_ = stringToInt(n->str().c_str());
	}
	if (const Value* n = node.find("colourOffset")) {
		setColourOffset(stringToInt(n->str().c_str()));
	}
	if (const Value* n = node.find("drumId")) {
		loaded_drum_id_ = static_cast<uint32_t>(stringToInt(n->str().c_str()));
	}
	if (const Value* n = node.find("gateOutput")) {
		loaded_gate_channel_ = std::clamp<int32_t>(stringToInt(n->str().c_str()), 0, NUM_GATE_CHANNELS - 1);
	}
	if (const Value* n = node.find("sequenceDirection")) {
		setSequenceDirectionModeRaw(
		    deluge::project::parse_sequence_direction(n->str()).value_or(SequenceDirection::FORWARD));
	}
	if (const Value* n = node.find("bendRange")) {
		newBendRange = stringToInt(n->str().c_str());
	}
	if (const Value* n = node.find("muteMidiCommand")) {
		muteMIDICommand.readNoteFromTree(*n, reader);
	}
	if (const Value* n = node.find("soundMidiCommand")) {
		midiInput.readNoteFromTree(*n, reader);
	}
	if (const Value* n = node.find("soundParams")) {
		treeReader.readChildObject(*n,
		                           [&] { error = readSoundParams(reader, parentClip, song, readAutomationUpToPos); });
		if (error != Error::NONE) {
			return error;
		}
	}
	if (const Value* n = node.find("expressionData")) {
		treeReader.readChildObject(*n, [&] {
			paramManager.ensureExpressionParamSetExists();
			ParamCollectionSummary* summary = paramManager.getExpressionParamSetSummary();
			ExpressionParamSet* expressionParams = (ExpressionParamSet*)summary->paramCollection;
			if (expressionParams) {
				expressionParams->readFromFile(reader, summary, readAutomationUpToPos);
			}
		});
	}
	// The notes, as the model reads them from the row's element (every form the firmware reads). Its list comes from
	// the heap, which throws when it is full.
	std::vector<deluge::project::Note> read;
	try {
		read = deluge::project::decode_notes(node, song_firmware_version);
	} catch (deluge::exception&) {
		return Error::INSUFFICIENT_RAM;
	}
	if (notes().empty()) {
		// The notes as read, in order, chunked with no room past them
		if (!write_notes().assign(read)) {
			return Error::INSUFFICIENT_RAM;
		}
	}
	else {
		for (const deluge::project::Note& from : read) {
			const int32_t i = write_notes().insert_sorted(from.pos, true).value_or(-1);
			if (i == -1) {
				return Error::INSUFFICIENT_RAM;
			}
			write_notes()[i] = from;
		}
	}
	if (docNoteRow_ != nullptr) {
		deluge::project::keep_main_keys(node, deluge::project::MainKeyHome::NoteRow, docNoteRow_->extras);
	}
	loaded_notes_fingerprint_ = deluge::project::notes_fingerprint(read);

	y_ = std::max(y_, (int16_t)*minY);
	*minY = y_ + 1;
	if (newBendRange != -1) {
		ExpressionParamSet* expressionParams = paramManager.getOrCreateExpressionParamSet();
		if (expressionParams) {
			expressionParams->setBendRange(BEND_RANGE_FINGER_LEVEL, newBendRange);
		}
		if (docNoteRow_ != nullptr) {
			docNoteRow_->bend_range = newBendRange;
		}
	}

	// Mirror the fully-read scalar fields into the DOM record (bound at the load insert site). Guarded on non-null.
	if (docNoteRow_ != nullptr) {
		docNoteRow_->y = y_;
	}
	return Error::NONE;
}

namespace {
/// Emit one `noteDataWithSplitProb` hex record (current format). Field widths:
/// pos/length default 8, velocity/lift/probability/fill 2, iterance 4.
void writeSplitProbRecord(Serializer& writer, int32_t pos, int32_t length, uint8_t velocity, uint8_t lift,
                          uint8_t probability, uint16_t iteranceInt, uint8_t fill) {
	namespace text = deluge::base::text;
	std::array<char, 9> buffer{};
	writer.write(text::format_hex(buffer, static_cast<uint32_t>(pos)).data());
	writer.write(text::format_hex(buffer, static_cast<uint32_t>(length)).data());
	writer.write(text::format_hex(buffer, velocity).data());
	writer.write(text::format_hex(buffer, lift).data());
	writer.write(text::format_hex(buffer, probability).data());
	writer.write(text::format_hex(buffer, iteranceInt).data());
	writer.write(text::format_hex(buffer, fill).data());
}
} // namespace

void NoteRow::writeNoteAnchors(Serializer& writer) {
	// Each note's anchor marker byte, in note order: main's `noteAnchors`, only when some note is marked.
	if (std::ranges::all_of(notes(), [](const Note& note) { return note.anchor.is_derived(); })) {
		return;
	}
	writer.insertCommaIfNeeded();
	writer.write("\n");
	writer.printIndents();
	writer.writeTagNameAndSeperator("noteAnchors");
	writer.write("\"0x");
	for (const Note& note : notes()) {
		std::array<char, 3> buffer{};
		writer.write(deluge::base::text::format_hex(buffer, static_cast<uint8_t>(note.anchor.byte())).data());
	}
	writer.write("\"");
}

void NoteRow::writeToFile(Serializer& writer, std::optional<uint32_t> drum_id, InstrumentClip* clip) {
	writer.writeOpeningTagBeginning("noteRow", true);

	bool forKit = (clip->output->type == OutputType::KIT);

	if (!forKit) {
		writer.writeAttribute("y", y());
	}
	if (muted()) {
		writer.writeAttribute("muted", muted());
	}

	if (forKit) {
		writer.writeAttribute("colourOffset", getColourOffset(clip));
	}

	if (loopLengthIfIndependent()) {
		writer.writeAttribute("length", loopLengthIfIndependent());
	}
	if (sequenceDirectionMode() != SequenceDirection::OBEY_PARENT) {
		writer.writeAttribute("sequenceDirection", deluge::project::to_string(sequenceDirectionMode()).data());
	}
	writeMainKeys(writer);

	if (!notes().empty()) {
		writer.insertCommaIfNeeded();
		writer.write("\n");
		writer.printIndents();
		writer.writeTagNameAndSeperator("noteDataWithSplitProb");
		writer.write("\"0x");
		for (const Note& note : notes()) {
			writeSplitProbRecord(writer, note.pos, note.length, note.velocity, note.lift, note.probability,
			                     note.iterance.packed(), note.fill);
		}
		writer.write("\"");

		writeNoteAnchors(writer);
	}

	ExpressionParamSet* expressionParams = paramManager.getExpressionParamSet();
	if (expressionParams && forKit) {
		writer.writeAttribute("bendRange", docNoteRow_ != nullptr && docNoteRow_->bend_range
		                                       ? *docNoteRow_->bend_range
											   : expressionParams->bendRange(BEND_RANGE_FINGER_LEVEL));
	}

	bool closedOurTagYet = false;

	if (drum) {
		if (drum_id) {
			writer.writeAttribute("drumId", static_cast<int32_t>(*drum_id));
		}

		if (paramManager.containsAnyMainParamCollections()) {
			writer.writeOpeningTagEnd();
			closedOurTagYet = true;

			writer.writeOpeningTagBeginning("soundParams");
			const SynthMode mode =
			    drum->type == DrumType::SOUND ? static_cast<SoundDrum*>(drum)->getSynthMode() : SynthMode::Subtractive;
			Sound::writeParamsToFile(writer, &paramManager, true, mode);
			writer.writeClosingTag("soundParams", true);
		}
	}

	if (expressionParams) {
		bool wroteAny = expressionParams->writeToFile(writer, !closedOurTagYet);
		closedOurTagYet = closedOurTagYet || wroteAny;
	}

	if (closedOurTagYet) {
		writer.writeClosingTag("noteRow", true, true);
	}

	else {
		writer.closeTag(true);
	}
}

void NoteRow::forgetStaleMainKeys() {
	if (docNoteRow_ == nullptr || docNoteRow_->extras.empty()) {
		return;
	}
	// Main's note locks point at the notes the row was read with: once its notes changed they are forgotten
	deluge::project::NotesFingerprint fingerprint{static_cast<size_t>(notes().size())};
	for (int32_t n = 0; n < std::ssize(notes()); n++) {
		fingerprint.add(notes()[n]);
	}
	if (fingerprint.value() != loaded_notes_fingerprint_) {
		deluge::project::drop_positional(docNoteRow_->extras, deluge::project::MainKeyHome::NoteRow);
	}
}

void NoteRow::writeMainKeys(Serializer& writer) {
	forgetStaleMainKeys();
	if (docNoteRow_ == nullptr || docNoteRow_->extras.empty()) {
		return;
	}
	auto attributes = deluge::serialization::Value::make_map();
	auto body = deluge::serialization::Value::make_map();
	deluge::project::write_main_keys(docNoteRow_->extras, deluge::project::MainKeyHome::NoteRow, attributes, body);
	writer.writeValue(attributes);
}

int8_t NoteRow::getColourOffset(InstrumentClip* clip) {
	if (clip->output->type == OutputType::KIT) {
		return colourOffset();
	}
	else {
		return 0;
	}
}

// If NULL or a gate drum, no need to supply a Kit
// song not required if setting to NULL
// Can handle NULL newParamManager.
void NoteRow::setDrum(Drum* newDrum, Kit* kit, ModelStackWithNoteRow* modelStack,
                      InstrumentClip* favourClipForCloningParamManager, ParamManager* newParamManager,
                      bool backupOldParamManager) {
	// The row's sets change with its drum (a MIDI or gate drum's arp set, a sound's): its kit's players take them at
	// the render's next block start, announced once the change is made (on every way out)
	struct AnnounceOnExit {
		AnnounceOnExit() = default;
		AnnounceOnExit(const AnnounceOnExit&) = delete;
		AnnounceOnExit& operator=(const AnnounceOnExit&) = delete;
		~AnnounceOnExit() { ParamCollection::noteSetChanged(); }
	} announce;

	if (backupOldParamManager && paramManager.containsAnyMainParamCollections()) {
		// Its lanes stay in the model under (old drum, clip); its expression params stay here with this NoteRow
		deluge::bridge::park_params(*modelStack->song, drum, *static_cast<Clip*>(modelStack->getTimelineCounter()),
		                            paramManager);
	}
	else {
		// Nothing else will own the main collections (or a MIDI or gate row's arp set, which is not backed up) - free
		// them rather than leaking them
		paramManager.destructAndForgetMainParamCollections();
	}
	paramManager.forgetParamCollections();

	drum = (SoundDrum*)newDrum; // Better set this temporarily for this call. See comment above for why we can't
	                            // set it permanently yet

	if (newParamManager) {
		paramManager.receive(*newParamManager); // made for this row
		if (paramManager.containsAnyParamCollectionsIncludingExpression()) {
			trimParamManager(modelStack);
		}
	}

	// Set drum to NULL first - it's crucial because we're about to call the following functions:
	// - currentSong->findParamManagerForDrum() looks for NoteRows with this Drum. We don't want to be one just
	// yet, or we'll be the one that's found
	drum = nullptr;

	// Grab new ParamManager from that backed up in Drum
	if (newDrum && newDrum->type == DrumType::SOUND) {

		SoundDrum* soundDrum = (SoundDrum*)newDrum;

		if (!paramManager.containsAnyMainParamCollections()) {
			if (favourClipForCloningParamManager) {
				NoteRow* noteRow = favourClipForCloningParamManager->row_playing(soundDrum);
				if (noteRow) {
					paramManager.cloneParamCollectionsFrom(&noteRow->paramManager, false, true);
					// That might not work if there was insufficient RAM, but we'll still try the other options
					// below
				}
			}

			if (!paramManager.containsAnyMainParamCollections()) {

				drum = soundDrum; // Better set this temporarily for this call. See comment above for why we
				                  // can't set it permanently yet
				bool success = deluge::bridge::take_parked(
				    *modelStack->song, soundDrum, *static_cast<Clip*>(modelStack->getTimelineCounter()), paramManager);
				if (success) {
					trimParamManager(modelStack);
				}
				drum = nullptr;

				// If there still isn't one, grab from another NoteRow
				if (!paramManager.containsAnyMainParamCollections()) {

					ParamManagerForTimeline* paramManagerForDrum =
					    modelStack->song->findParamManagerForDrum(kit, soundDrum);

					if (paramManagerForDrum) {
						paramManager.cloneParamCollectionsFrom(paramManagerForDrum, false, true);

						// If there also was no RAM...
						deluge::contract::check(paramManager.containsAnyMainParamCollections(), "E101"_f);
					}

					// If there is no NoteRow for this Drum... Oh dear. Make a blank ParamManager and pray?
					else {
						Error error = paramManager.setupWithPatching();
						// If there also was no RAM, we're really in trouble.
						deluge::contract::check(error == Error::NONE, "E010"_f);
						Sound::initParams(&paramManager);

						// This is at least not ideal, so we'd better tell the user
						deluge::base::notify::notice("E073");
					}
				}
			}
		}

		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack->addOtherTwoThings(soundDrum, &paramManager);
		drum = soundDrum;
		soundDrum->ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(modelStackWithThreeMainThings);
		drum = nullptr; // Yup this ugliness again, sorry!

		ParamCollectionSummary* patchCablesSummary = paramManager.getPatchCableSetSummary();
		PatchCableSet* patchCableSet = (PatchCableSet*)patchCablesSummary->paramCollection;

		patchCableSet->grabVelocityToLevelFromMIDIInput(
		    &soundDrum->midiInput); // Should happen before we call setupPatching().

		{
			ModelStackWithParamCollection* modelStackWithParamCollection =
			    modelStackWithThreeMainThings->addParamCollection(patchCableSet, patchCablesSummary);
			patchCableSet->setupPatching(deluge::model::sound_of(modelStackWithParamCollection->owner),
			                             *modelStackWithParamCollection->paramManager);
		}

		// The SoundDrum's param manager is fully sourced here (steal / clone / restore / fresh): borrow-point its
		// unpatched + patched sets at DOM stores. Idempotent, so a manager restored
		// from the model (already bound to its lanes) is left untouched.
		paramManager.bindMainParamSetDomStores();

		Clip* clip = (Clip*)modelStack->getTimelineCounter();

		if (playbackHandler.isEitherClockActive() && paramManager.mightContainAutomation()
		    && modelStack->song->isClipActive(clip)) {
			deluge::playback::MoveSection section{"NoteRow::setDrum"};
			paramManager.setPlayPos(clip->getLivePos(), modelStackWithThreeMainThings,
			                        modelStackWithThreeMainThings->isCurrentlyPlayingReversed());
		}

		if (clip->isActiveOnOutput()) {
			soundDrum->performInitialPatching(soundDrum->matrixBlock(paramManager, Sound::PresetGather::ALL));
		}
	}
	// A MIDI or gate drum's row holds its own arp's set, as a sound drum's row holds its sound's, starting at its
	// drum's values.
	else if (newDrum != nullptr && paramManager.getArpParamSet() == nullptr) {
		// If there was no RAM, we're really in trouble.
		deluge::contract::check(paramManager.setupArpOnly(deluge::note_devices::arp::params::Owner::Row) == Error::NONE,
		                        "E010"_f);
		paramManager.getArpParamSet()->set_words(newDrum->arpSettings.host_values);
	}

	drum = newDrum;
	sync_kit_row(); // `drum` is now the real newDrum (or nullptr) — mirror it into the DOM shadow.
	deluge::bridge::bind_row_to_tree(modelStack->song->project, *static_cast<Clip*>(modelStack->getTimelineCounter()),
	                                 *this);

	if (drum) {
		drum->noteRowAssignedTemp = true;

		// Copy bend range, if appropriate. This logic is duplicated in View::noteOnReceivedForMidiLearn()
		LearnedMIDI* midiInput = &drum->midiInput;
		if (midiInput->containsSomething() && midiInput->cable) {
			// MPE input takes its zone's finger range, a channel its own; a CC or program change names neither.
			// A stored device names a port: its bend ranges are the port's saved ones, which follow what its
			// connections received
			int32_t newBendRange = 0;
			if (const auto zone = mpeZoneOf(midiInput->channelOrZone)) {
				newBendRange = zoneBendRange(midiInput->cable->expression_config(), *zone, BEND_RANGE_FINGER_LEVEL);
			}
			else if (midiInput->channelOrZone < IS_A_CC) {
				newBendRange = channelBendRange(midiInput->cable->expression_config(), midiInput->channelOrZone);
			}

			if (newBendRange) {
				ExpressionParamSet* expressionParams = paramManager.getOrCreateExpressionParamSet(true);
				if (expressionParams) {
					if (!expressionParams->params[0].isAutomated(*expressionParams->docForParam(0))) {
						// The row's setting: its record, projected onto the set
						deluge::edits::noteRowSettingFor(
						    *this, *static_cast<InstrumentClip*>(modelStack->getTimelineCounter()), "bendRange",
						    deluge::serialization::Value::make_integer(newBendRange));
					}
				}
			}
		}
	}
}

void NoteRow::sync_kit_row() {
	if (docNoteRow_ == nullptr) {
		return;
	}
	const std::optional<uint32_t> id = drum != nullptr ? drum->id() : std::nullopt;
	docNoteRow_->kit_row = id ? std::optional{deluge::project::KitRowId{*id}} : std::nullopt;
}

void NoteRow::rememberDrumName() {

	if (drum && drum->type == DrumType::SOUND) {

		SoundDrum* soundDrum = (SoundDrum*)drum;

		// If it's all numeric (most likely meaning it's a slice), don't store it
		if (deluge::base::text::all_digits(soundDrum->name())) {
			return;
		}

		// Go through all existing old names
		DrumName** prevPointer = firstOldDrumName.ptr();
		while (*prevPointer) {

			// If we'd already stored the name we were gonna store now, no need to do anything
			if (deluge::base::text::caseless_equal((*prevPointer)->name.c_str(), soundDrum->name())) {
				return;
			}

			prevPointer = &((*prevPointer)->next);
		}

		// If we're here, we're at the end of the list, didn't find an instance of the name, and want to add it
		// to the end of the list now Paul: Might make sense to put these into Internal?
		void* drumNameMemory = deluge::memory::alloc_sdram(sizeof(DrumName));
		if (drumNameMemory) {
			*prevPointer = new (drumNameMemory) DrumName(soundDrum->name());
		}
	}
}

int32_t NoteRow::getDistanceToNextNote(int32_t pos, ModelStackWithNoteRow const* modelStack, bool reversed) {
	int32_t effectiveLength = modelStack->getLoopLength();

	const int32_t played = played_until(effectiveLength); // a take's repeat ahead is past the loop
	if (played == 0) {
		return effectiveLength;
	}

	int32_t i = heard_notes().first_at_or_after(pos + !reversed) - reversed;

	if (i == played) {
		i = 0;
	}
	else {
goAgain:
		if (i == -1) {
			i = played - 1;
		}
	}

	const Note* note = &heard_notes()[i];

	int32_t distance = note->pos - pos;
	if (reversed) {
		distance = -distance;
	}

	if (distance <= 0) {
		distance += effectiveLength;
	}

	// If reversed, we need to actually consider the note's rightmost edge, where its "length" ends.
	if (reversed) {
		distance -= note->length;

		// But if that length actually touches or passes right through us...
		if (distance <= 0) {

			// If there only is one note, there's no point looking to the next one - just think about the next
			// time we'll come around.
			if (played == 1) {
				distance += effectiveLength;
			}

			// Otherwise, then yes, we want to look at the next note along (left).
			else {
				i--;
				if (i > -effectiveLength)
					goto goAgain;
			}
		}
	}

	return distance;
}

// Caller must call expectEvent() on the Clip, and paramManager->setPlayPos on this NoteRow, if (and only if)
// playbackHandler.isEitherClockActive().
void NoteRow::shiftHorizontally(int32_t amount, ModelStackWithNoteRow* modelStack, bool shiftSequenceAndMPE) {
	// Its lanes, MPE included, are the caller's (edits::ShiftClip, edits::ShiftNoteRow): only its notes move here
	int32_t effectiveLength = modelStack->getLoopLength();

	// if shiftSequenceAndMPE is true, shift notes
	if (shiftSequenceAndMPE) {
		write_notes().shift_horizontal(amount, effectiveLength);
	}
}

void NoteRow::clear(ModelStackWithNoteRow* modelStack, bool clearAutomation, bool clearSequenceAndMPE) {
	// the following code iterates through all param collections and clears automation and MPE separately
	// automation only gets cleared if clearAutomation is true
	// MPE only gets cleared if clearSequenceAndMPE is true
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow();

	if (paramManager.containsAnyParamCollectionsIncludingExpression()) {
		ParamCollectionSummary* summary = paramManager.summaries;

		int32_t i = 0;

		while (summary->paramCollection) {

			ModelStackWithParamCollection* modelStackWithParamCollection =
			    modelStackWithThreeMainThings->addParamCollection(summary->paramCollection, summary);

			// Special case for MPE only - not even "mono" / Clip-level expression.
			if (i == paramManager.getExpressionParamSetOffset()) {
				if (clearSequenceAndMPE) {
					((ExpressionParamSet*)summary->paramCollection)->deleteAllAutomation(modelStackWithParamCollection);
				}
			}

			// Normal case (non MPE automation)
			else {
				if (clearAutomation) {
					summary->paramCollection->deleteAllAutomation(modelStackWithParamCollection);
				}
			}
			summary++;
			i++;
		}
	}

	// if clearSequenceAndMPE is true, clear notes
	if (clearSequenceAndMPE) {

		stopCurrentlyPlayingNote(modelStack);

		write_notes().clear();
	}
}

bool NoteRow::doesProbabilityExist(int32_t apartFromPos, int32_t probability, int32_t secondProbability) {

	for (int32_t n = 0; n < std::ssize(notes()); n++) {
		Note* note = &write_notes()[n];
		if (note->pos != apartFromPos) {
			if (note->probability == probability) {
				return true;
			}
			if (secondProbability != -1 && note->probability == secondProbability) {
				return true;
			}
		}
	}

	return false;
}

bool NoteRow::paste(ModelStackWithNoteRow* modelStack, std::span<const Note> notes, float scaleFactor,
                    int32_t screenStartPos, int32_t screenEndPos) {

	int32_t minPos = 0;
	int32_t effectiveLength = modelStack->getLoopLength();
	int32_t maxPos = std::min(screenEndPos, effectiveLength);

	// TODO: this could be done without all these many inserts
	for (const Note& noteSource : notes) {

		int32_t newPos = screenStartPos + (int32_t)roundf((float)noteSource.pos * scaleFactor);

		// Make sure that with dividing and rounding, we're not overlapping the previous note - or past the end
		// of the screen / Clip
		if (newPos < minPos || newPos >= maxPos) {
			continue;
		}

		int32_t newLength = roundf((float)noteSource.length * scaleFactor);
		newLength = std::max(newLength, (int32_t)1);
		newLength = std::min(newLength, maxPos - newPos);

		// Prevents pasting of overlapping notes, which leads to sequentialTest Error "E319"
		attemptNoteAdd(newPos, newLength, noteSource.velocity, noteSource.probability, noteSource.iterance,
		               noteSource.fill, modelStack);

		minPos = newPos + newLength;
	}
	return true;
}

void NoteRow::giveMidiCommandsToDrum() {
	// Prior to V2.0, NoteRows had MIDI sound / mute commands. Now this belongs to the Drum, so copy that over
	if (muteMIDICommand.containsSomething()) {
		if (!drum->muteMIDICommand.containsSomething()) {
			drum->muteMIDICommand = muteMIDICommand;
		}
		muteMIDICommand.clear();
	}

	if (midiInput.containsSomething()) {
		if (!drum->midiInput.containsSomething()) {
			drum->midiInput = midiInput;
		}
		midiInput.clear();
	}
}

void NoteRow::grabMidiCommandsFromDrum() {
	if (drum) {
		muteMIDICommand = drum->muteMIDICommand;
		drum->muteMIDICommand.clear();

		midiInput = drum->midiInput;
		drum->midiInput.clear();
	}
}

// This function completely flattens iteration dependence (but not probability).
RepeatArgs NoteRow::repeatArgs(ModelStackWithNoteRow* otherModelStack, int32_t offset, int32_t whichRepeatThisIs,
                               int32_t otherNoteRowLength) {
	NoteRow* otherNoteRow = otherModelStack->getNoteRow();
	SequenceDirection effectiveSequenceDirectionMode = otherNoteRow->getEffectiveSequenceDirectionMode(otherModelStack);
	bool pingpongingGenerally = effectiveSequenceDirectionMode == SequenceDirection::PINGPONG;
	bool reversingNow = (effectiveSequenceDirectionMode == SequenceDirection::REVERSE
	                     || (pingpongingGenerally && (whichRepeatThisIs & 1)));
	return {.offset = offset,
	        .reverseThisRepeatWithLength = reversingNow ? otherNoteRowLength : 0,
	        .pingpongingGenerally = pingpongingGenerally};
}

Error NoteRow::appendNoteRow(ModelStackWithNoteRow* thisModelStack, ModelStackWithNoteRow* otherModelStack,
                             int32_t offset, int32_t whichRepeatThisIs, int32_t otherNoteRowLength) {

	NoteRow* otherNoteRow = otherModelStack->getNoteRow();
	InstrumentClip* clip = (InstrumentClip*)thisModelStack->getTimelineCounter();

	SequenceDirection effectiveSequenceDirectionMode = otherNoteRow->getEffectiveSequenceDirectionMode(otherModelStack);
	bool pingpongingGenerally = effectiveSequenceDirectionMode == SequenceDirection::PINGPONG;
	bool reversingNow = (effectiveSequenceDirectionMode == SequenceDirection::REVERSE
	                     || (pingpongingGenerally && (whichRepeatThisIs & 1)));

	int32_t numToInsert = std::ssize(otherNoteRow->notes());
	if (!numToInsert) {
		return Error::NONE;
	}

	// Deal with single droning note case - but don't do this for samples in CUT or STRETCH mode
	// (This row can be empty - then there's no note of ours to extend, so take the normal path)
	if (numToInsert == 1 && !notes().empty() && notes()[0].length == otherNoteRowLength) {
		Sound* sound = nullptr;
		ParamManagerForTimeline* paramManagerNow = nullptr;

		if (drum && drum->type == DrumType::SOUND) {
			sound = (SoundDrum*)drum;
			paramManagerNow = &paramManager;
		}

		else {
			if (clip->output->type == OutputType::SYNTH) {
				sound = (SoundInstrument*)clip->output;
				paramManagerNow = &clip->paramManager;
			}
		}

		if (!sound
		    || (!sound->hasCutModeSamples(paramManagerNow) && !sound->hasAnyTimeStretchSyncing(paramManagerNow))) {

			int32_t numNotesHere = std::ssize(notes());
			if (numNotesHere) {
				Note* existingNote = &write_notes()[numNotesHere - 1];
				existingNote->length += otherNoteRowLength;
			}
			return Error::NONE;
		}
	}

	// Or, if still here, do normal case.
	int32_t insertIndex = std::ssize(notes());

	// Pre-emptively insert space for all the notes.
	Error error = deluge::error_of(write_notes().insert_at(insertIndex, numToInsert));
	if (error != Error::NONE) {
		return error;
	}

	// If reversing / pingponging backwards now...
	if (reversingNow) {

		// If yes note tails...
		if (clip->allowNoteTails(thisModelStack)) {

			// Investigate whether there's a wrapped note
			const Note* lastNote = &otherNoteRow->notes()[numToInsert - 1];

			int32_t lengthBeforeWrap = otherNoteRowLength - lastNote->pos;
			int32_t lengthAfterWrap = lastNote->length - lengthBeforeWrap;
			bool anyWrapping = (lengthAfterWrap > 0);

			// If there is a wrapped note, we need to edit the length of the copy of it that already exists at
			// the end of this NoteRow *before* we do the appending.
			if (anyWrapping && pingpongingGenerally) {
				if (insertIndex) {
					Note* lastNoteMe = &write_notes()[insertIndex - 1];
					int32_t distanceFromEnd = offset - lastNoteMe->pos;
					if (lastNoteMe->length > distanceFromEnd) {
						lastNoteMe->length = distanceFromEnd + lengthBeforeWrap;
					}
				}
			}

			const int32_t repeatStart = insertIndex;
			for (int32_t iNewWithinRepeat = 0; iNewWithinRepeat < numToInsert; iNewWithinRepeat++) {
				int32_t iOld = numToInsert - 1 - iNewWithinRepeat - anyWrapping;
				if (iOld < 0) {
					iOld = numToInsert - 1; // In case of wrapping
				}

				const Note* oldNote = &otherNoteRow->notes()[iOld];

				int32_t newLength = oldNote->length;
				int32_t newPos = otherNoteRowLength - oldNote->pos - newLength;

				if (newPos < 0) { // This means we've got the wrapped note, while reversing
					if (pingpongingGenerally) {
						newPos = otherNoteRowLength - lengthAfterWrap;
						newLength = lengthAfterWrap << 1;
					}
					else {
						newPos += otherNoteRowLength;
					}
				}

				Note* newNote = &write_notes()[insertIndex++];
				newNote->pos = newPos + offset;
				newNote->length = newLength;
				newNote->probability = static_cast<uint8_t>(oldNote->probability);
				newNote->velocity = static_cast<uint8_t>(oldNote->velocity);
				newNote->lift = static_cast<uint8_t>(oldNote->lift);
				newNote->anchor = oldNote->anchor;
				newNote->iterance = oldNote->iterance;
				newNote->fill = static_cast<uint8_t>(oldNote->fill);
			}
			if (anyWrapping) {
				sort_last_into_place(write_notes(), repeatStart, insertIndex);
			}
		}

		// No-tails (e.g. one-shot samples):
		else {

			const Note* firstNote = &otherNoteRow->notes()[0];
			bool anythingAtZero = (firstNote->pos == 0);

			for (int32_t iNewWithinRepeat = 0; iNewWithinRepeat < numToInsert; iNewWithinRepeat++) {
				int32_t iOld = -iNewWithinRepeat - !anythingAtZero;
				if (iOld < 0) {
					iOld += numToInsert;
				}

				const Note* oldNote = &otherNoteRow->notes()[iOld];

				int32_t newPos = -oldNote->pos;
				if (newPos < 0) {
					newPos += otherNoteRowLength;
				}

				Note* newNote = &write_notes()[insertIndex++];
				newNote->pos = newPos + offset;
				newNote->length = 1;
				newNote->probability = static_cast<uint8_t>(oldNote->probability);
				newNote->velocity = static_cast<uint8_t>(oldNote->velocity);
				newNote->lift = static_cast<uint8_t>(oldNote->lift);
				newNote->anchor = oldNote->anchor;
				newNote->iterance = oldNote->iterance;
				newNote->fill = static_cast<uint8_t>(oldNote->fill);
			}
		}
	}

	// Or if not reversing, easier.
	else {

		for (int32_t i = 0; i < numToInsert; i++) {
			const Note* oldNote = &otherNoteRow->notes()[i];
			Note* newNote = &write_notes()[insertIndex++];
			newNote->pos = oldNote->pos + offset;
			newNote->length = oldNote->length;
			newNote->velocity = oldNote->velocity;
			newNote->lift = static_cast<uint8_t>(oldNote->lift);
			newNote->anchor = oldNote->anchor;
			newNote->probability = oldNote->probability;
			newNote->iterance = oldNote->iterance;
			newNote->fill = oldNote->fill;
		}
	}

	// We may not have ended up using all the elements we inserted, due to iteration dependence, so delete any
	// extra.
	int32_t numExtraToDelete = std::ssize(notes()) - insertIndex;
	if (numExtraToDelete) {
		write_notes().erase(write_notes().begin() + insertIndex,
		                    write_notes().begin() + insertIndex + numExtraToDelete);
	}

	return Error::NONE;
}

// This gets called on the "unique" copy of the original NoteRow
void NoteRow::resumeOriginalNoteRowFromThisClone(ModelStackWithNoteRow* modelStackOriginal,
                                                 ModelStackWithNoteRow* modelStackClone) {

	const RowPlayer* clone_player =
	    deluge::players::row_player_of(*static_cast<InstrumentClip*>(modelStackClone->getTimelineCounter()), *this);
	bool wasSounding = (!muted() && clone_player != nullptr && clone_player->sounding());

	NoteRow* originalNoteRow =
	    modelStackOriginal->getNoteRowAllowNull(); // It might be NULL - we'll check for that below.

	if (originalNoteRow && !originalNoteRow->muted()) {
		originalNoteRow->silentlyResumePlayback(modelStackOriginal);
	}

	const RowPlayer* original_player =
	    originalNoteRow != nullptr
	        ? deluge::players::row_player_of(*static_cast<InstrumentClip*>(modelStackOriginal->getTimelineCounter()),
	                                         *originalNoteRow)
	        : nullptr;
	bool stillSounding =
	    (originalNoteRow && !originalNoteRow->muted() && original_player != nullptr && original_player->sounding());

	bool shouldSoundNoteOffNow = (wasSounding && !stillSounding);

	stopCurrentlyPlayingNote(modelStackClone, shouldSoundNoteOffNow);
}

void NoteRow::trimParamManager(ModelStackWithNoteRow* modelStack) {
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow();
	int32_t effectiveLength = modelStackWithThreeMainThings->getLoopLength();
	paramManager.trimToLength(effectiveLength, modelStackWithThreeMainThings, false);
}

uint32_t NoteRow::getLivePos(ModelStackWithNoteRow const* modelStack) {

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	// Often this is up to the parent Clip
	if (!hasIndependentPlayPos()) {
		return clip->getLivePos();
	}

	const deluge::players::RowPlayView view = deluge::players::row_play_view(*clip, *this);
	int32_t effectiveLastProcessedPos = view.pos; // We established this, above

	int32_t numSwungTicksInSinceLastActioned =
	    playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick() + deluge::players::rows_ticks_behind_view(*clip);

	if (modelStack->isCurrentlyPlayingReversed()) {
		numSwungTicksInSinceLastActioned = -numSwungTicksInSinceLastActioned;
	}

	int32_t livePos = effectiveLastProcessedPos + numSwungTicksInSinceLastActioned;

	if (livePos < 0) {
		livePos += modelStack->getLoopLength(); // Could happen if reversing and currentPosHere is 0.
	}

	return livePos;
}

bool NoteRow::hasIndependentPlayPos() {
	return (heard_loop_length() || heard_direction() != SequenceDirection::OBEY_PARENT);
}

void NoteRow::getMPEValues(ModelStackWithNoteRow* modelStack, int16_t* mpeValues) {

	ExpressionParamSet* mpeParams = paramManager.getExpressionParamSet();
	if (!mpeParams) {
		for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
			mpeValues[m] = 0;
		}
		return;
	}

	for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
		mpeValues[m] = deluge::players::shownValue(*mpeParams, m) >> 16; // what plays: the row's player where one does
	}
}

// This is obviously very inefficient, doing deletions for every "screen", sequentially.
// Also, pos is provided as the squareStart, but in a perfect world, we'd actually use the pos of the first note
// within that square - for each "screen"! Or something like that...
void NoteRow::clearMPEUpUntilNextNote(ModelStackWithNoteRow* modelStack, int32_t pos, int32_t wrapEditLevel,
                                      bool shouldJustDeleteNodes) {

	ParamCollectionSummary* mpeParamsSummary = paramManager.getExpressionParamSetSummary();
	ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;
	if (!mpeParams) {
		return;
	}

	/*
	for (int32_t i = 0; i < kNumExpressionDimensions; i++) {
	    if (mpeParams->params[i].isAutomated(*mpeParams->docForParam(i))) goto needToDoIt;
	}
	return;
	*/

needToDoIt:
	int32_t effectiveLength = modelStack->getLoopLength();

	pos = (uint32_t)pos % (uint32_t)wrapEditLevel;

	do {

		int32_t length = getDistanceToNextNote(pos, modelStack);

		ModelStackWithParamCollection* modelStackWithParamCollection =
		    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(mpeParams, mpeParamsSummary);

		for (int32_t i = 0; i < kNumExpressionDimensions; i++) {
			AutoParam* param = &mpeParams->params[i];
			ModelStackWithAutoParam* modelStackWithAutoParam = modelStackWithParamCollection->addAutoParam(i, param);

			if (shouldJustDeleteNodes) {
				deluge::automation::delete_nodes_within_region(
				    deluge::bridge::target_of(*modelStackWithAutoParam, std::nullopt), pos, length,
				    modelStackWithAutoParam->getLoopLength());
			}
			else {
				param->setValueForRegion(pos, length, 0,
				                         deluge::bridge::target_of(*modelStackWithAutoParam, std::nullopt),
				                         deluge::project::Interpolation::step());
			}
		}

		pos += wrapEditLevel;
	} while (pos < effectiveLength);
}

// Returns whether success.
bool NoteRow::recordPolyphonicExpressionEvent(ModelStackWithNoteRow* modelStack, int32_t newValueBig,
                                              int32_t expressionDimension, bool forDrum,
                                              deluge::project::WhileRecording whileRecording) {

	uint32_t livePos = modelStack->getLivePos();
	const RowPlayer* player =
	    deluge::players::row_player_of(*static_cast<InstrumentClip*>(modelStack->getTimelineCounter()), *this);
	if (player != nullptr && livePos < player->ignore_note_ons_before()) {
		return false;
	}

	paramManager.ensureExpressionParamSetExists(forDrum);
	ParamCollectionSummary* mpeParamsSummary = paramManager.getExpressionParamSetSummary();
	ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;
	if (!mpeParams) {
		return false;
	}

	AutoParam* param = &mpeParams->params[expressionDimension];

	ModelStackWithAutoParam* modelStackWithAutoParam =
	    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParam(mpeParams, mpeParamsSummary,
		                                                                   expressionDimension, param);

	// Notes held for editing on this row take the value over their span; else it is recorded as the song plays
	std::optional<deluge::project::NoteRowAddress> row;
	if (deluge::model::mpe_notes_held()) {
		row = deluge::edits::noteRowAddressFor(*modelStack);
	}
	if (!row.has_value() || !deluge::model::mpe_value(*row, expressionDimension, newValueBig)) {
		int32_t distanceToNextNote =
		    getDistanceToNextNote(livePos, modelStackWithAutoParam, modelStack->isCurrentlyPlayingReversed());
		int32_t distanceToNextNode = deluge::automation::distance_to_next_node(
		    deluge::bridge::target_of(*modelStackWithAutoParam, std::nullopt), livePos,
		    modelStackWithAutoParam->getLoopLength(), modelStackWithAutoParam->isCurrentlyPlayingReversed());

		bool doMPEMode = (distanceToNextNode >= distanceToNextNote);

		if (const std::optional<deluge::project::ParamAddress> address =
		        deluge::edits::addressFor(*modelStackWithAutoParam)) {
			deluge::edits::Context editCtx{*currentSong, currentSong->project};
			deluge::edits::RecordExpressionValue edit{*address, newValueBig, static_cast<int32_t>(livePos), doMPEMode,
			                                          whileRecording};
			deluge::edits::apply(editCtx, edit);
		}
	}

	return true;
}

void NoteRow::setSequenceDirectionMode(ModelStackWithNoteRow* modelStack, SequenceDirection newMode) {
	// The position the render's tick reads, its new direction and the resume from them, with the render held off
	deluge::playback::MoveSection section{"NoteRow::setSequenceDirectionMode"};
	int32_t lastProcessedPosBefore = modelStack->getLastProcessedPos();

	bool reversedBefore = modelStack->isCurrentlyPlayingReversed();
	setSequenceDirectionModeRaw(newMode);
	deluge::playback::notePositionWrite();
	RowPlayer scratch;
	RowPlayer& player = player_of(modelStack->getTimelineCounter(), *this, scratch);
	player.set_pos(lastProcessedPosBefore); // We might change this, below.

	// If now pingponging...
	if (getEffectiveSequenceDirectionMode(modelStack) == SequenceDirection::PINGPONG) {
		player.set_reversed(reversedBefore);
	}

	// Or if now *not* pingponging...
	else {
		// Won't necessarily have an effect - if we're now set to obey-parent.
		player.set_reversed(newMode == SequenceDirection::REVERSE);

		// If we just changed direction...
		if (reversedBefore != modelStack->isCurrentlyPlayingReversed()) {
			player.set_pos(modelStack->getLoopLength() - player.pos()); // Again, might have no effect.
			if (!muted() && playbackHandler.isEitherClockActive()
			    && modelStack->song->isClipActive((Clip*)modelStack->getTimelineCounter())) {
				resumePlayback(modelStack, true);
			}
		}
	}
}

/// check to see if this note row has only one note and that note is a drone note
/// drone note = note at position 0 with length equal to the note row's length
bool NoteRow::isDroning(int32_t effectiveLength) {
	int32_t numNotes = std::ssize(heard_notes());
	if (numNotes == 1) {
		Note* note = &write_notes()[0];
		if (deluge::project::is_drone(*note, effectiveLength)) {
			return true;
		}
	}
	return false;
}

/*
for (int32_t n = 0; n < std::ssize(notes()); n++) {
    Note* note = &notes()[n];

}
 */
