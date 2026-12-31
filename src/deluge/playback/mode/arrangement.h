/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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
#include "model/edits/reversible_edit.h"
#include "playback/mode/playback_mode.h"
#include "project/topology/ids.h"
import std.compat;

namespace deluge::model {
struct InstanceView;
} // namespace deluge::model

class Action;
class Output;
class Song;

class Arrangement final : public PlaybackMode {
public:
	Arrangement();

	// PlaybackMode implementation
	void setupPlayback() override;
	bool endPlayback() override; // Returns whether to do an instant song swap
	bool endPlaybackRendered() override;
	void doTickForward(int32_t posIncrement) override;
	void resetPlayPos(int32_t newPos, bool doingComplete = true, int32_t buttonPressLatency = 0) override;
	void resetPlayPosRendered(int32_t newPos, bool doingComplete = true, int32_t buttonPressLatency = 0) override;
	/// @brief [render] or [interaction] The moves of resetPlayPos(): the arrangement's and song lanes' positions, and
	///        each output's clip instance playing there, positioned and resumed. Nothing that allocates or logs undo.
	void moveToPos(int32_t newPos, bool doingComplete);
	/// @brief [render] or [interaction] What resetPlayPos() does once the clips are positioned: while recording, an
	///        output with no clip instance at @p newPos may begin arrangement recording. @p kRendered for
	///        resetPlayPosRendered()'s, which begins it by Output::possiblyBeginArrangementRecordingRendered().
	template <bool kRendered>
	void afterMoveToPos(int32_t newPos, bool doingComplete, int32_t buttonPressLatency);
	void resyncToSongTicks(Song* song) override;
	void reversionDone() override;
	bool isOutputAvailable(Output* output) override;
	void stopOutputRecordingAtLoopEnd() override;
	int32_t getPosAtWhichClipWillCut(ModelStackWithTimelineCounter const* modelStack) override;
	bool willClipContinuePlayingAtEnd(ModelStackWithTimelineCounter const* modelStack) override;
	bool willClipLoopAtSomePoint(ModelStackWithTimelineCounter const* modelStack) override;
	void reSyncClip(ModelStackWithTimelineCounter* modelStack, bool mustSetPosToSomething, bool mayResumeClip) override;

	// Clips remain "active" even after playback has stopped, or after they've finished playing but the next Clip for
	// the Instrument / row hasn't started yet. It'll also become active if the user starts editing one
	/// @brief Puts @p instance's clip where the play position has it, and resumes it when @p doingComplete.
	void resumeClipInstancePlayback(const deluge::model::InstanceView& instance, bool doingComplete = true,
	                                bool mayActuallyResumeClip = true);
	/// @brief The arrangement row of @p output changed between @p startPos and @p endPos: a clip that left it stops,
	/// and
	///        the instance @p added (when given) plays from where the play position is.
	void rowEdited(Output* output, int32_t startPos, int32_t endPos, Clip* clipRemoved,
	               const deluge::model::InstanceView* added);
	/// @brief Gives the instance @p id of @p output a clone of its clip of its own (an arrangement-only clip, handed to
	///        the model under its id), with @p newLength when given (-1 keeps its length), the clone's repeats made to
	///        it when @p shouldCloneRepeats. Its Edits record into @p *step, or, when that is null and @p opening is
	///        given, into a step @p opening opens, which @p *step is then set to.
	Error doUniqueCloneOnClipInstance(Output& output, deluge::project::InstanceId id, int32_t newLength,
	                                  bool shouldCloneRepeats, Action** step,
	                                  std::optional<deluge::edits::StepOpening> opening = std::nullopt);
	/// @brief @p output plays again in the arrangement, now: the instance under the playhead resumes from where the
	///        render's tick has reached, unless the track is recording into the arrangement.
	void resume_output(Output& output);
	/// @brief @p output falls silent in the arrangement: its auditioning ends, and while the arrangement plays its
	///        active clip expects no further ticks and stops (unless the track is recording into the arrangement).
	void silence_output(Output& output);
	int32_t getLivePos(uint32_t* timeRemainder = nullptr);
	void endAnyLinearRecording();

	int32_t lastProcessedPos{};
	int32_t playbackStartedAtPos{};

private:
	/// The body of endPlayback(): @p kRendered for the render's form, whose takes end by a note for the next commit.
	template <bool kRendered>
	bool endPlaybackOn();
};

extern Arrangement arrangement;
