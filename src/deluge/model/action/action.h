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

#pragma once

#include "project/param_address.h"

#include "definitions_cxx.hpp"
#include "model/consequence/consequence.h"
#include "model/note/note_vector.h"
#include "model/scale/note_set.h"
#include "modulation/action/action_type.h" // ActionType (re-exported here so existing users are unaffected)
#include "util/container/enum_to_string_map.hpp"
#include <cstddef>
#include <cstdint>

class InstrumentClip;
class ParamCollection;
class Sound;
class AutoParam;
class ConsequenceParamChange;
class Note;
class ActionClipState;
class RootUI;
class Instrument;
class Song;
class Output;
class Clip;
class ClipArray;
class AudioClip;
class ModelStackWithAutoParam;
class ModelStack;

// enum class ActionType moved to modulation/action/action_type.h (included above).

extern EnumStringMap<ActionType, 32> actionTypeMap;

namespace deluge::edits {
/// @brief [interaction] While alive, Action's note records (a row's note array, a note's existence) record nothing: an
///        Edit applying records its own inverse of the row's notes. Nests. The render's records (live recording) are
///        never held off.
class NoteRecordsByEdit {
public:
	NoteRecordsByEdit() noexcept;
	~NoteRecordsByEdit();
	NoteRecordsByEdit(const NoteRecordsByEdit&) = delete;
	NoteRecordsByEdit& operator=(const NoteRecordsByEdit&) = delete;
	NoteRecordsByEdit(NoteRecordsByEdit&&) = delete;
	NoteRecordsByEdit& operator=(NoteRecordsByEdit&&) = delete;
	/// @return Whether note records are held off for the calling tier.
	[[nodiscard]] static bool active() noexcept;
};
} // namespace deluge::edits

class Action {
public:
	Action(ActionType newActionType);
	void addConsequence(Consequence* consequence);
	/// @brief Takes @p record into this step's list, newest first; the step frees it from then on.
	/// @param record The record to add; not empty.
	void add_consequence(ConsequenceRecord record);
	/// @brief Adds @p record as the step's oldest: undo reverts it last, redo first. For what began before the step's
	///        other records, recorded after them (a recording's start, recorded at the commit after its notes).
	void add_consequence_oldest(ConsequenceRecord record);
	Error revert(TimeType time, ModelStack* modelStack);
	/// @brief Whether this Action already holds an undo record of the lane at @p address.
	bool containsConsequenceParamChange(const deluge::project::ParamAddress& address);
	/// @brief Record the lane @p modelStack names (by its address) unless this Action already holds a record of it;
	/// a lane with no address (a stack with no song) is not recorded.
	void recordParamChangeIfNotAlreadySnapshotted(ModelStackWithAutoParam const* modelStack, bool stealData = false);
	/// @brief Record the lane @p modelStack names, by its address, whether or not this Action holds a record of it.
	void recordParamChangeDefinitely(ModelStackWithAutoParam const* modelStack, bool stealData);
	Error recordNoteArrayChangeIfNotAlreadySnapshotted(InstrumentClip* clip, int32_t noteRowId, NoteVector* noteVector,
	                                                   bool stealData, bool moveToFrontIfAlreadySnapshotted = false);
	Error recordNoteArrayChangeDefinitely(InstrumentClip* clip, int32_t noteRowId, NoteVector* noteVector,
	                                      bool stealData);
	bool containsConsequenceNoteArrayChange(InstrumentClip* clip, int32_t noteRowId, bool moveToFrontIfFound = false);
	void recordNoteExistenceChange(InstrumentClip* clip, int32_t noteRowId, Note* note, ExistenceChangeType type);
	void recordNoteChange(InstrumentClip* clip, int32_t noteRowId, Note* note, int32_t lengthAfter,
	                      int32_t velocityAfter, int32_t probabilityAfter);
	void updateYScrollClipViewAfter(InstrumentClip* clip = nullptr);
	void prepareForDestruction(int32_t whichQueueActionIn, Song* song);
	void recordClipLengthChange(Clip* clip, int32_t oldLength);
	void recordAudioClipSampleChange(AudioClip* clip);
	void deleteAllConsequences(int32_t whichQueueActionIn, Song* song, bool destructing = false);
	/// @return The bytes this step holds: itself, its clip states and its records, for the undo budget.
	[[nodiscard]] std::size_t memory_bytes() const noexcept;

	ActionType type;
	bool openForAdditions;

	// A bunch of snapshot-things here store their state both before or after the action - because the action could have
	// changed these
	int32_t xScrollClip[2]{};
	int32_t yScrollSongView[2]{};
	int32_t xZoomClip[2]{};

	int32_t xScrollArranger[2]{};
	int32_t yScrollArranger[2]{};
	int32_t xZoomArranger[2]{};

	NoteSet modeNotes[2];

	// And a few more snapshot-things here only store one state - at the time of the action, because the action could
	// not change these things
	uint8_t modKnobModeSongView{};
	bool affectEntireSongView{};

	bool tripletsOn{};
	uint32_t tripletsLevel{};

	// bool inKeyboardView;

	// Grouping and navigation use the root view, including for edits made in an overlay.
	RootUI* view{};

	Clip* currentClip{}; // Watch out - this might get set to NULL

	Action* nextAction;
	Consequence* firstConsequence;

	// We store these kinds of consequences separately because we need to be able to search through them fast, when
	// there may be a large number of other kinds of consequences. Also, these don't need re-ordering each time we
	// revert

	ActionClipState* clipStates;

	uint32_t creationTime;

	int32_t numClipStates;

	int8_t offset; // Recorded for the purpose of knowing when we can do those "partial undos"

private:
	void recordParamChange(const deluge::project::ParamAddress& address, ModelStackWithAutoParam const* modelStack,
	                       bool stealData);
};
