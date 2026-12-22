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

#include "definitions_cxx.hpp"
#include "model/lane_owner.h"
#include "modulation/params/param_manager.h"
import std.compat;

class Song;
class Sound;
class ModelStackWithTimelineCounter;

class TimelineCounter;

/// @brief What the gold knobs move when a view points them at a timeline counter: the owner, and the counter its
///        lanes are in (none, with no owner, where the knobs move nothing there).
struct ActiveModOwner {
	TimelineCounter* timeline{nullptr};
	deluge::model::LaneOwner owner{};
};

class TimelineCounter {
public:
	TimelineCounter();
	virtual ~TimelineCounter();

	/// Get the tick at which this timeline counter last did anything
	[[nodiscard]] virtual int32_t getLastProcessedPos() const = 0;
	/// Get the current tick of this timeline counter relative to the playback handler
	[[nodiscard]] virtual uint32_t getLivePos() const = 0;
	[[nodiscard]] virtual int32_t getLoopLength() const = 0;
	[[nodiscard]] virtual bool isPlayingAutomationNow() const = 0;
	[[nodiscard]] virtual bool backtrackingCouldLoopBackToEnd() const = 0;
	[[nodiscard]] virtual int32_t
	getPosAtWhichPlaybackWillCut(ModelStackWithTimelineCounter const* modelStack) const = 0;
	virtual bool possiblyCloneForArrangementRecording(ModelStackWithTimelineCounter* modelStack) {
		return false;
	} // Returns whether any change.

	/// @brief What the gold knobs move when a view points them here.
	/// @param song_or_arranger_root Whether the root view is the song's or the arranger's: a kit without affect-entire
	///        hands the knobs its selected row everywhere but there.
	[[nodiscard]] virtual ActiveModOwner getActiveModOwner(bool song_or_arranger_root) = 0;
	virtual void expectEvent() = 0;
	virtual TimelineCounter* getTimelineCounterToRecordTo() = 0;
	virtual void instrumentBeenEdited() {}

	ParamManagerForTimeline paramManager;
	bool armedForRecording{true};

	bool currentlyPlayingReversed{};
	SequenceDirection sequenceDirectionMode;
};
