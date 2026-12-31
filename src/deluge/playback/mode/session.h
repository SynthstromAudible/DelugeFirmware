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
#include "playback/mode/launch_command.h"
#include "playback/mode/playback_mode.h"
import std.compat;

import deluge.ui.gfx.color;
import deluge.base.numeric.int_limits;

class InstrumentClip;
class Clip;
class ModelStackWithTimelineCounter;
class ModelStack;
enum class LaunchStatus;

#define SECTION_OUT_OF_RANGE 254
#define REALLY_OUT_OF_RANGE 255
#define LAUNCH_EXCLUSIVE -2
#define LAUNCH_NON_EXCLUSIVE -1
#define LAUNCH_REPEAT_INFINITELY 0
#define LAUNCH_REPEAT_ONCE 1

class Session final : public PlaybackMode {
public:
	Session();

	void armAllClipsToStop(int32_t afterNumRepeats);
	/// @brief [render] Arm the section after @p oldSection, as a launch does when a section's repeats run out: a
	///        section with nothing to sync to, which would restart playback, is asked of the interaction tier
	///        (deluge::playback::sectionRestartWantedRendered()).
	void armNextSectionRendered(int32_t oldSection, int32_t numRepetitions = -1);
	/// @brief [interaction] Restart playback on @p section, the render's armed next section, which had nothing to sync
	///        to: what the launch tick asked for. The launch is investigated again, so a section that has something to
	///        sync to by now is armed to it instead; nothing is done once the session no longer plays on its own clock.
	/// @param repeats the repeats the section is armed for
	void restartPlaybackOnSection(uint8_t section, int32_t repeats);
	void doLaunch(bool isFillLaunch);
	void scheduleLaunchTiming(int64_t atTickCount, int32_t numRepeatsUntil, int32_t armedLaunchLengthForOneRepeat);
	int32_t getNumSixteenthNotesRemainingTilLaunch();
	void scheduleFillEvent(Clip* clip, int64_t atTickCount);
	void cancelAllLaunchScheduling();
	void launchSchedulingMightNeedCancelling();
	/// @brief [interaction] Show how many repeats are left until the armed launch: the load's popup while an armed song
	///        swap waits, otherwise the session's OLED. The render asks for this through
	///        deluge::playback::launchRepeatCountedRendered().
	void showLaunchRepeatsRemaining();
	void reSyncClipToSongTicks(Clip* clip);
	void reSyncClip(ModelStackWithTimelineCounter* modelStack, bool mustSetPosToSomething = false,
	                bool mayResumeClip = true) override;
	/// @brief [interaction] Applies @p command to its clip: the one way launch state changes from outside the engine. A
	///        clip the song does not hold makes the command do nothing.
	void apply(const deluge::playback::LaunchCommand& command);
	void userWantsToUnsoloClip(Clip* clip, bool forceLateStart, int32_t buttonPressLatency);
	void toggleClipStatus(Clip* clip, int32_t* clipIndex, bool doInstant, int32_t buttonPressLatency);
	void soloClipAction(Clip* clip, bool doInstant, int32_t buttonPressLatency);
	void armSection(uint8_t section, int32_t buttonPressLatency);
	void armingChanged();
	void userWantsToArmClipsToStartOrSolo(uint8_t section, Clip* clip, bool stopAllOtherClips,
	                                      bool forceLateStart = false, bool allowLateStart = true,
	                                      int32_t numRepeatsTilLaunch = 1, bool allowSubdividedQuantization = true,
	                                      ArmState armState = ArmState::ON_NORMAL);
	LaunchStatus investigateSyncedLaunch(Clip* waitForClip, uint32_t* currentPosWithinQuantization,
	                                     uint32_t* quantization, uint32_t longestStartingClipLength,
	                                     bool allowSubdividedQuantization);
	bool armForSongSwap();
	bool armForSwitchToArrangement();
	/// No swung-tick count stamped on a launch position: it is moved to as given.
	static constexpr int64_t kPosNotStamped = deluge::base::numeric::kMinOf<int64_t>;
	/// [interaction] The swung-tick count investigateSyncedLaunch() last read the clips' positions at: a launch is
	/// timed from it.
	int64_t launchReadAtTick_ = 0;
	/// @param posReadAtTick the swung-tick count when @p pos was read (kPosNotStamped if not stamped): a late start
	///        moves the clip on by the ticks the render has counted since
	void armClipsToStartOrSoloWithQuantization(uint32_t pos, uint32_t quantization, uint8_t section,
	                                           bool stopAllOtherClips, Clip* clip, bool forceLateStart,
	                                           bool allowLateStart, int32_t numRepeatsTilLaunch,
	                                           ArmState armState = ArmState::ON_NORMAL,
	                                           int64_t posReadAtTick = kPosNotStamped);
	/// @param posReadAtTick as armClipsToStartOrSoloWithQuantization()'s
	void armClipToStartOrSoloUsingQuantization(Clip* thisClip, bool doLateStart, uint32_t pos,
	                                           ArmState armState = ArmState::ON_NORMAL,
	                                           bool mustUnarmOtherClipsWithSameOutput = true,
	                                           int64_t posReadAtTick = kPosNotStamped);
	void cancelAllArming();
	void armClipLowLevel(Clip* loopableToArm, ArmState armState, bool mustUnarmOtherClipsWithSameOutput = true);
	int32_t userWantsToArmNextSection(int32_t numRepetitions = -1);
	/// @brief [render] userWantsToArmNextSection() as the launch tick calls it, through armNextSectionRendered().
	int32_t userWantsToArmNextSectionRendered(int32_t numRepetitions = -1);
	int32_t getCurrentSection();
	bool areAnyClipsArmed();
	void unsoloClip(Clip* clip);
	void soloClipRightNow(ModelStackWithTimelineCounter* modelStack);
	bool deletingClipWhichCouldBeAbandonedOverdub(Clip* clip);
	void scheduleOverdubToStartRecording(Clip* overdub, Clip* clipAbove);
	void justAbortedSomeLinearRecording();

	// PlaybackMode implementation
	void setupPlayback() override;
	bool endPlayback() override; // Returns whether to do an instant song swap
	/// @brief [render] endPlayback() as the render runs it (PlaybackMode::endPlaybackRendered(): a launch's stop or its
	///        switch to the arrangement): a pending overdub it drops is only disarmed and noted, for the next commit to
	///        remove.
	bool endPlaybackRendered() override;
	void doTickForward(int32_t posIncrement) override;
	void resetPlayPos(int32_t newPos, bool doingComplete = true, int32_t buttonPressLatency = 0) override;
	void resetPlayPosRendered(int32_t newPos, bool doingComplete = true, int32_t buttonPressLatency = 0) override;
	/// @brief [render] or [interaction] The moves of resetPlayPos(): every playing clip's and lane's position, the
	///        clips' resumes, their outputs' active clips. Nothing that allocates or logs undo.
	void moveToPos(int32_t newPos, bool doingComplete);
	/// @brief [render] or [interaction] What resetPlayPos() does once the clips are positioned: a start from 0 gives
	///        each playing clip its chance to begin linear recording (then sets its output's active clip), and launch
	///        timing follows what armed. @p kRendered for resetPlayPosRendered()'s.
	template <bool kRendered>
	void afterMoveToPos(int32_t newPos, bool doingComplete, int32_t buttonPressLatency);
	void resyncToSongTicks(Song* song) override;
	void reversionDone() override;
	bool isOutputAvailable(Output* output) override;
	bool considerLaunchEvent(int32_t numTicksBeingIncremented) override; // Returns whether Song was swapped
	void stopOutputRecordingAtLoopEnd() override;
	int32_t getPosAtWhichClipWillCut(ModelStackWithTimelineCounter const* modelStack) override;
	bool willClipContinuePlayingAtEnd(ModelStackWithTimelineCounter const* modelStack) override;
	bool willClipLoopAtSomePoint(ModelStackWithTimelineCounter const* modelStack) override;
	// this is probably the only time we want an audio clip to use threshold sampling?
	bool wantsToDoTempolessRecord(int32_t newPos) override;

	/// @brief Let @p clip begin a take if it wants one: raises `SessionTakeBegan` when it did (the UI repaints its row
	/// or
	///        follows it), and `OutputChanged` when the take made a new output.
	/// @param clip The clip.
	/// @param clipIndex Its session index.
	/// @param buttonPressLatency Samples from the press that began the take, or 0.
	/// @return Whether the take began.
	bool giveClipOpportunityToBeginLinearRecording(Clip* clip, int32_t clipIndex, int32_t buttonPressLatency);

	uint8_t lastSectionArmed; // 255 means none. 254 means the action was switch-off-all-sections
	uint32_t timeLastSectionPlayed{};

	int64_t launchEventAtSwungTickCount{};
	int16_t numRepeatsTilLaunch{};
	int32_t currentArmedLaunchLengthForOneRepeat{};
	bool switchToArrangementAtLaunchEvent{};

private:
	/// The bodies of endPlayback() and giveClipOpportunityToBeginLinearRecording(): @p kRendered for the render's
	/// forms, which record no take (the next commit does).
	template <bool kRendered>
	bool endPlaybackOn();
	template <bool kRendered>
	bool giveClipOpportunityOn(Clip* clip, int32_t clipIndex, int32_t buttonPressLatency);
	/// The bodies of the section-arming chain (userWantsToArmNextSection(), armNextSectionRendered(),
	/// userWantsToArmClipsToStartOrSolo(), armClipsToStartOrSoloWithQuantization()): @p kRendered for the render's
	/// forms, which arm sections only (no clip, so no late start) and post a restart of playback instead of running it.
	template <bool kRendered>
	int32_t userWantsToArmNextSectionOn(int32_t numRepetitions);
	template <bool kRendered>
	void armNextSectionOn(int32_t oldSection, int32_t numRepetitions);
	template <bool kRendered>
	void armClipsToStartOrSoloOn(uint8_t section, Clip* clip, bool stopAllOtherClips, bool forceLateStart,
	                             bool allowLateStart, int32_t newNumRepeatsTilLaunch, bool allowSubdividedQuantization,
	                             ArmState armState);
	template <bool kRendered>
	void armWithQuantizationOn(uint32_t pos, uint32_t quantization, uint8_t section, bool stopAllOtherClips, Clip* clip,
	                           bool forceLateStart, bool allowLateStart, int32_t newNumRepeatsTilLaunch,
	                           ArmState armState, int64_t posReadAtTick);
	void armClipToStopAction(Clip* clip);
	void cancelArmingForClip(Clip* clip, int32_t* clipIndex);
	void armSectionWhenNeitherClockActive(ModelStack* modelStack, int32_t section, bool stopAllOtherClips);
	void armClipsAlongWithExistingLaunching(ArmState armState, uint8_t section, Clip* clip);
	void armClipsWithNothingToSyncTo(uint8_t section, Clip* clip);
	void scheduleFillClip(Clip* clip);
	void scheduleFillClips(uint8_t section);
};

extern Session session;
extern const deluge::ui::gfx::Color defaultClipSectionColours[];
