/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "model/action/action.h"
#include "definitions_cxx.hpp"
#include "io/debug/log.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_clip_state.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_audio_clip_set_sample.h"
#include "model/consequence/consequence_clip_existence.h"
#include "model/consequence/consequence_clip_instance_existence.h"
#include "model/consequence/consequence_clip_length.h"
#include "model/consequence/consequence_note_array_change.h"
#include "model/consequence/consequence_note_existence.h"
#include "model/consequence/consequence_param_change.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "storage/audio/audio_file_manager.h"
#include "util/functions.h"
#include <cstdint>
#include <new>

Action::Action(ActionType newActionType) {
	firstConsequence = nullptr;
	nextAction = nullptr;
	type = newActionType;
	openForAdditions = true;

	clipStates = nullptr;
	numClipStates = 0;
	creationTime = AudioEngine::audioSampleTimer;

	offset = 0;
}

constinit EnumStringMap<ActionType, 29> action_type_map{
    {{{ActionType::MISC, "misc"},
      {ActionType::NOTE_EDIT, "note_edit"},
      {ActionType::NOTE_TAIL_EXTEND, "note_tail_extend"},
      {ActionType::CLIP_LENGTH_INCREASE, "clip_length_increase"},
      {ActionType::CLIP_LENGTH_DECREASE, "clip_length_decrease"},
      {ActionType::RECORD, "record"},
      {ActionType::AUTOMATION_DELETE, "automation_delete"},
      {ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE, "param_unautomated_value_change"},
      {ActionType::SWING_CHANGE, "swing_change"},
      {ActionType::TEMPO_CHANGE, "tempo_change"},
      {ActionType::CLIP_MULTIPLY, "clip_multiply"},
      {ActionType::CLIP_CLEAR, "clip_clear"},
      {ActionType::CLIP_DELETE, "clip_delete"},
      {ActionType::NOTES_PASTE, "notes_paste"},
      {ActionType::PATTERN_PASTE, "pattern_paste"},
      {ActionType::AUTOMATION_PASTE, "automation_paste"},
      {ActionType::CLIP_INSTANCE_EDIT, "clip_instance_edit"},
      {ActionType::ARRANGEMENT_TIME_EXPAND, "arrangement_time_expand"},
      {ActionType::ARRANGEMENT_TIME_CONTRACT, "arrangement_time_contract"},
      {ActionType::ARRANGEMENT_CLEAR, "arrangement_clear"},
      {ActionType::ARRANGEMENT_RECORD, "arrangement_record"},
      {ActionType::CLIP_HORIZONTAL_SHIFT, "clip_horizontal_shift"},
      {ActionType::NOTE_NUDGE, "note_nudge"},
      {ActionType::NOTE_REPEAT_EDIT, "note_repeat_edit"},
      {ActionType::EUCLIDEAN_NUM_EVENTS_EDIT, "euclidean_num_events_edit"},
      {ActionType::NOTEROW_ROTATE, "noterow_rotate"},
      {ActionType::NOTEROW_LENGTH_EDIT, "noterow_length_edit"},
      {ActionType::SECTION_REORDER, "section_reorder"},
      {ActionType::NOTEROW_HORIZONTAL_SHIFT, "noterow_horizontal_shift"}}}};

// Call this before the destructor!
void Action::prepareForDestruction(int32_t whichQueueActionIn, Song* song) {

	deleteAllConsequences(whichQueueActionIn, song, true);

	if (clipStates) {
		delugeDealloc(clipStates);
	}
}

void Action::deleteAllConsequences(int32_t whichQueueActionIn, Song* song, bool destructing) {
	Consequence* currentConsequence = firstConsequence;
	while (currentConsequence) {
		AudioEngine::routineWithClusterLoading();
		Consequence* toDelete = currentConsequence;
		currentConsequence = currentConsequence->next;
		toDelete->prepareForDestruction(whichQueueActionIn, song);
		toDelete->~Consequence();
		delugeDealloc(toDelete);
	}
	if (!destructing) {
		firstConsequence = nullptr;
	}
}

void Action::addConsequence(Consequence* consequence) {
	consequence->next = firstConsequence;
	firstConsequence = consequence;
}

Error Action::reservePatching(TimeType time, ModelStack* modelStack, PatchingReservation& reservation) const {
	for (Consequence* cons = firstConsequence; cons != nullptr; cons = cons->next) {
		Error error = cons->reservePatching(time, modelStack, reservation);
		if (error != Error::NONE) {
			return error;
		}
	}
	return Error::NONE;
}

// Returns error code
Error Action::revert(TimeType time, ModelStack* modelStack) {
	Consequence* thisConsequence = firstConsequence;

	// If we're a record-arrangement-from-session Action, there's a trick - we know that whether we're being undone or
	// redone, this will involve clearing the arrangement to the right of a certain pos. So we'll do that, and we'll
	// record the Consequences involved in doing so, so that this Action can then be reverted in the opposite direction
	// next time
	if (type == ActionType::ARRANGEMENT_RECORD) {
		firstConsequence = nullptr;
		currentSong->clearArrangementBeyondPos(posToClearArrangementFrom, this);
		time = BEFORE;
	}

	Consequence* newFirstConsequence = nullptr;

	Error error = Error::NONE;

	while (thisConsequence) {
		if (error == Error::NONE) {

			// Can't quite remember why, but we don't wanna revert param changes for arrangement-record actions
			if (type == ActionType::ARRANGEMENT_RECORD && thisConsequence->type == Consequence::PARAM_CHANGE) {}

			else {
				error = thisConsequence->revert(time, modelStack);
				// If an error occurs, keep swapping the order cos it's too late to stop, but don't keep calling the
				// things
			}
		}

		// These are deleted below, so each finishes at once.
		if (type == ActionType::ARRANGEMENT_RECORD && error == Error::NONE) {
			thisConsequence->actionReverted(time, modelStack);
		}

		Consequence* nextConsequence = thisConsequence->next;

		// Special case for arrangement-record. See big comment above
		if (type == ActionType::ARRANGEMENT_RECORD) {
			// Delete the old one
			thisConsequence->prepareForDestruction(
			    AFTER,
			    modelStack->song); // Have to put AFTER. See the effect this will have in
			                       // ConsequenceCDelete::prepareForDestruction()
			thisConsequence->~Consequence();
			delugeDealloc(thisConsequence);
		}

		// Or, normal case
		else {
			// Reverse the order, for next time we revert this, which will be in the other direction
			thisConsequence->next = newFirstConsequence;
			newFirstConsequence = thisConsequence;
		}

		thisConsequence = nextConsequence;
	}

	if (type != ActionType::ARRANGEMENT_RECORD) {
		firstConsequence = newFirstConsequence;
		if (error == Error::NONE) {
			for (Consequence* cons = firstConsequence; cons != nullptr; cons = cons->next) {
				cons->actionReverted(time, modelStack);
			}
		}
	}

	return error;
}

bool Action::containsConsequenceParamChange(ParamCollection* paramCollection, int32_t paramId) {
	// See if this param has already had its state snapshotted. If so, get out
	for (Consequence* thisCons = firstConsequence; thisCons; thisCons = thisCons->next) {
		if (thisCons->type == Consequence::PARAM_CHANGE) {
			ConsequenceParamChange* thisConsParamChange = (ConsequenceParamChange*)thisCons;
			if (thisConsParamChange->modelStack.paramCollection == paramCollection
			    && thisConsParamChange->modelStack.paramId == paramId) {
				return true;
			}
		}
	}
	return false;
}

void Action::recordParamChangeIfNotAlreadySnapshotted(ModelStackWithAutoParam const* modelStack, bool stealData) {

	// If we already have a snapshot of this, we can get out.
	if (containsConsequenceParamChange(modelStack->paramCollection, modelStack->paramId)) {

		// Except, if we were planning to steal the data, well we'd better pretend we've just done that by deleting it
		// instead.
		if (stealData) {
			modelStack->autoParam->releaseNodes();
		}
		return;
	}

	// If we're still here, we need to snapshot.
	recordParamChangeDefinitely(modelStack, stealData);
}

// Recording automation while a song plays snapshots curves through this, so it stays in internal RAM.
void Action::recordParamChangeDefinitely(ModelStackWithAutoParam const* modelStack, bool stealData) {

	void* consMemory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceParamChange));

	if (consMemory) {
		ConsequenceParamChange* newCons = new (consMemory) ConsequenceParamChange(modelStack, stealData);
		addConsequence(newCons);
	}
}

PLACE_SDRAM_TEXT bool Action::recordClipValueChange(ModelStackWithAutoParam const* modelStack,
                                                    bool silentForInactiveMidiClips) {
	// A snapshot of the whole parameter, or its clip value recorded earlier, already restores what this change
	// replaces.
	if (containsConsequenceParamChange(modelStack->paramCollection, modelStack->paramId)) {
		return true;
	}
	for (Consequence* cons = firstConsequence; cons != nullptr; cons = cons->next) {
		if (cons->type == Consequence::CLIP_VALUE_CHANGE
		    && static_cast<ConsequenceClipValueChange*>(cons)->records(modelStack->paramCollection,
		                                                               modelStack->paramId)) {
			return true;
		}
	}
	void* memory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceClipValueChange));
	if (memory == nullptr) {
		return false;
	}
	// Ownership passes to the action, which destroys and deallocates the consequence.
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
	addConsequence(new (memory) ConsequenceClipValueChange(modelStack, silentForInactiveMidiClips));
	return true;
}

bool Action::containsConsequenceNoteArrayChange(InstrumentClip* clip, int32_t noteRowId, bool moveToFrontIfFound) {

	for (Consequence** prevPointer = &firstConsequence; *prevPointer; prevPointer = &(*prevPointer)->next) {
		Consequence* thisCons = *prevPointer;
		if (thisCons->type == Consequence::NOTE_ARRAY_CHANGE) {
			ConsequenceNoteArrayChange* thisNoteArrayChange = (ConsequenceNoteArrayChange*)thisCons;
			if (thisNoteArrayChange->clip == clip && thisNoteArrayChange->noteRowId == noteRowId) {
				if (moveToFrontIfFound) {
					*prevPointer = thisCons->next;

					thisCons->next = firstConsequence;
					firstConsequence = thisCons;
				}
				return true;
			}
		}
	}
	return false;
}

Error Action::recordNoteArrayChangeIfNotAlreadySnapshotted(InstrumentClip* clip, int32_t noteRowId,
                                                           NoteVector* noteVector, bool stealData,
                                                           bool moveToFrontIfAlreadySnapshotted) {
	if (containsConsequenceNoteArrayChange(clip, noteRowId, moveToFrontIfAlreadySnapshotted)) {
		return Error::NONE;
	}

	// If we're still here, we need to snapshot.
	return recordNoteArrayChangeDefinitely(clip, noteRowId, noteVector, stealData);
}

Error Action::recordNoteArrayChangeDefinitely(InstrumentClip* clip, int32_t noteRowId, NoteVector* noteVector,
                                              bool stealData) {
	void* consMemory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceNoteArrayChange));

	if (!consMemory) {
		return Error::INSUFFICIENT_RAM;
	}

	ConsequenceNoteArrayChange* newCons =
	    new (consMemory) ConsequenceNoteArrayChange(clip, noteRowId, noteVector, stealData);
	addConsequence(newCons);

	return Error::NONE; // Though we wouldn't know if there was a RAM error as ConsequenceNoteArrayChange tried to clone
	                    // the data...
}

void Action::recordNoteExistenceChange(InstrumentClip* clip, int32_t noteRowId, Note* note, ExistenceChangeType type) {

	if (containsConsequenceNoteArrayChange(clip, noteRowId)) {
		return;
	}

	void* consMemory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceNoteExistence));

	if (consMemory) {
		ConsequenceNoteExistence* newConsequence =
		    new (consMemory) ConsequenceNoteExistence(clip, noteRowId, note, type);
		addConsequence(newConsequence);
	}
}

void Action::recordClipInstanceExistenceChange(Output* output, ClipInstance* clipInstance, ExistenceChangeType type) {

	void* consMemory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceClipInstanceExistence));

	if (consMemory) {
		ConsequenceClipInstanceExistence* newConsequence =
		    new (consMemory) ConsequenceClipInstanceExistence(output, clipInstance, type);
		addConsequence(newConsequence);
	}
}

void Action::recordClipLengthChange(Clip* clip, int32_t oldLength) {

	// Check we don't already have a Consequence for this Clip's length
	for (Consequence* cons = firstConsequence; cons; cons = cons->next) {
		if (cons->type == Consequence::CLIP_LENGTH) {
			ConsequenceClipLength* consequenceClipLength = (ConsequenceClipLength*)cons;
			if (consequenceClipLength->clip == clip) {
				return;
			}
		}
	}

	void* consMemory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceClipLength));

	if (consMemory) {
		ConsequenceClipLength* consequenceClipLength = new (consMemory) ConsequenceClipLength(clip, oldLength);
		addConsequence(consequenceClipLength);
	}
}

bool Action::recordClipExistenceChange(Song* song, ClipArray* clipArray, Clip* clip, ExistenceChangeType type) {
	void* consMemory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceClipExistence));
	if (!consMemory) {
		return false;
	}

	ConsequenceClipExistence* consequence = new (consMemory) ConsequenceClipExistence(clip, clipArray, type);
	if (type == ExistenceChangeType::DELETE) {
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, song);

		consequence->revert(AFTER, modelStack); // Does the actual "deletion" for us
	}
	addConsequence(consequence);

	// For undoing looping stuff, this helps:
	xScrollClip[BEFORE] = 0;
	xScrollClip[AFTER] = 0;

	return true;
}

// Call this *before* you change the Sample or its filePath
void Action::recordAudioClipSampleChange(AudioClip* clip) {
	// for some unknown reason this doesn't work on live looping?
	void* consMemory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceAudioClipSetSample));
	if (consMemory) {
		ConsequenceAudioClipSetSample* cons = new (consMemory) ConsequenceAudioClipSetSample(clip);
		addConsequence(cons);
	}
}

void Action::updateYScrollClipViewAfter(InstrumentClip* clip) {
	if (!numClipStates) {
		return;
	}

	if (numClipStates
	    != currentSong->sessionClips.getNumElements() + currentSong->arrangementOnlyClips.getNumElements()) {
		numClipStates = 0;
		delugeDealloc(clipStates);
		clipStates = nullptr;
		D_PRINTLN("discarded clip states");
		return;
	}

	// NOTE: i ranges over over all clips, not just instrument clips!
	int32_t i = 0;
	for (Clip* thisClip : AllClips::everywhere(currentSong)) {
		if (thisClip->type == ClipType::INSTRUMENT) {

			if (!clip || thisClip == clip) {
				clipStates[i].yScrollSessionView[AFTER] = ((InstrumentClip*)thisClip)->yScroll;
				break;
			}
		}

		i++;
	}
}
