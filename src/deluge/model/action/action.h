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
#include "project/topology/ids.h"

#include "definitions_cxx.hpp"
#include "model/action/clip_view_state.h"
#include "model/action/step_owner.h"
#include "model/consequence/consequence.h"
#include "modulation/action/action_type.h" // ActionType (re-exported here so existing users are unaffected)
#include "util/container/enum_to_string_map.hpp"
import std.compat;

class InstrumentClip;
class ParamCollection;
class Sound;
class AutoParam;
class ConsequenceParamChange;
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
namespace deluge::bridge {
struct LaneTarget;
}

// enum class ActionType moved to modulation/action/action_type.h (included above).

extern EnumStringMap<ActionType, 34> actionTypeMap;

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
	/// @brief Each record's Consequence::revert_early, newest first: an undo's state before the step, as far as the
	///        views draw it, ahead of the records.
	void revert_early(Song& song) const;
	/// @brief What reverting this step would refuse with in @p song: the first record's refusal, each judged by the
	/// baselines the whole step leaves, or Error::NONE.
	[[nodiscard]] Error revert_refusal(Song& song) const;
	/// @brief Whether this Action already holds an undo record of the lane at @p address.
	bool containsConsequenceParamChange(const deluge::project::ParamAddress& address);
	/// @brief Record the lane @p modelStack names (by its address) unless this Action already holds a record of it;
	/// a lane with no address (a stack with no song) is not recorded.
	void recordParamChangeIfNotAlreadySnapshotted(ModelStackWithAutoParam const* modelStack, bool stealData = false);
	/// @brief Record @p lane (by its address) unless this Action already holds a record of it; a lane with no address
	/// is not recorded.
	void recordParamChangeIfNotAlreadySnapshotted(const deluge::bridge::LaneTarget& lane, bool stealData = false);
	/// @brief Record the lane @p modelStack names, by its address, whether or not this Action holds a record of it.
	void recordParamChangeDefinitely(ModelStackWithAutoParam const* modelStack, bool stealData);
	/// @brief Record @p lane, by its address, whether or not this Action holds a record of it.
	void recordParamChangeDefinitely(const deluge::bridge::LaneTarget& lane, bool stealData);
	/// @brief Takes @p clip's view scroll now as its state after the step.
	void updateYScrollClipViewAfter(InstrumentClip& clip);
	void prepareForDestruction(int32_t whichQueueActionIn, Song* song);
	void recordAudioClipSampleChange(AudioClip* clip);
	void deleteAllConsequences(int32_t whichQueueActionIn, Song* song, bool destructing = false);
	/// @return The bytes this step holds: itself, its clip states and its records, for the undo budget.
	[[nodiscard]] std::size_t memory_bytes() const noexcept;

	ActionType type;
	bool openForAdditions;

	/// The step's number: the UI's record of where each step was made is kept by it. Unique while the logger lives.
	uint32_t id{};

	// A bunch of snapshot-things here store their state both before or after the action - because the action could have
	// changed these
	int32_t xScrollClip[2]{};
	int32_t yScrollSongView[2]{};
	int32_t xZoomClip[2]{};

	int32_t xScrollArranger[2]{};
	int32_t yScrollArranger[2]{};
	int32_t xZoomArranger[2]{};

	// And a few more snapshot-things here only store one state - at the time of the action, because the action could
	// not change these things
	bool affectEntireSongView{};

	bool tripletsOn{};
	uint32_t tripletsLevel{};

	// bool inKeyboardView;

	// Grouping and navigation use the root view, including for edits made in an overlay.
	RootUI* view{};

	/// The clip current when the step opened, by id: none when no clip was (a song not yet in a clip view).
	std::optional<deluge::project::ClipId> current_clip;

	/// What the step belongs to, when it was opened for an owner (ActionLogger::step_for()): none for a step opened by
	/// type alone.
	std::optional<StepOwner> owner;

	Action* nextAction;
	Consequence* firstConsequence;

	/// Each instrument clip's view state, by its id: undo and redo bring it back where the clip is.
	std::vector<std::pair<deluge::project::ClipId, ClipViewState>> clip_states;

	uint32_t creationTime;

private:
	void recordParamChange(const deluge::project::ParamAddress& address, const deluge::bridge::LaneTarget& lane,
	                       bool stealData);
};
