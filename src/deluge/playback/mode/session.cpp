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

#include "playback/mode/session.h"
#include "base/notify/dirty_set.h"
#include "base/notify/outcome.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/channel/recording_changes.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/clip_length.h"
#include "model/edits/edit.h"
#include "model/note/note_row.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "playback/mode/launch_command.h"
#include "playback/mode/playback_mode.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "playback/playhead_checks.h"
#include "playback/recording_pass.h"
#include "playback/render_requests.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "processing/players/player_block.h"
#include "processing/recording/foreground_recording.h"
#include "processing/sound/sound_instrument.h"
#include "processing/stem_export/stem_export.h"
import std.compat;
#include <string.h>
// #include <algorithm>
#include "model/clip/audio_clip.h"
#include "model/model_stack.h"
#include "model/topology/render_walk.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_log.h"
#include "project/topology/ids.h"
#include "storage/load/song_loader.h"
#include "storage/storage_manager.h"
#include "util/containers.h"
#include "util/outcome.h"
#include "util/render_model_writes.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.base.contract;

using namespace deluge::site::literals;

using deluge::playback::playback_log;

using deluge::storage::load::songLoader;
using deluge::ui::gfx::Color;

Session session{};

enum class LaunchStatus {
	NOTHING_TO_SYNC_TO,
	LAUNCH_USING_QUANTIZATION,
	LAUNCH_ALONG_WITH_EXISTING_LAUNCHING,
};

using namespace deluge::ui::gfx::colors;
const Color defaultClipSectionColours[] = {Color::from_hue(102), // bright light blue
                                           Color::from_hue(168), // bright dark pink
                                           Color::from_hue(24),  // bright light orange
                                           Color::from_hue(84),  // bright turquoise
                                           red,
                                           lime,
                                           blue,
                                           Color::from_hue(12),  // bright dark orange
                                           Color::from_hue(147), // bright purple
                                           yellow,
                                           green,
                                           Color::from_hue(157), // bright magenta
                                           pastel::blue,
                                           pink_full,
                                           pastel::orange,
                                           pastel::green,
                                           pink.for_tail(),
                                           lime.for_tail(),
                                           cyan.for_tail(),
                                           orange.for_tail(),
                                           purple.for_tail(),
                                           pastel::yellow.for_tail(),
                                           green.for_tail(),
                                           magenta.for_tail()};

// Manual clip launch doesn't pre-arm an outgoing active audio clip when another clip is launching on the same output;
// doLaunch() stops it when the incoming clip takes that output. Section launch keeps the same pre-launch state for
// active audio clips on outputs that the target section will take.
static ArmState
getSectionLaunchStopArmStateForActiveClip(Clip* clip, const deluge::fast_set<Output*>& outputsTakenBySectionLaunch) {
	if (clip->type == ClipType::AUDIO && outputsTakenBySectionLaunch.contains(clip->output)) {
		return ArmState::OFF;
	}

	return ArmState::ON_NORMAL;
}

Session::Session() {
	cancelAllLaunchScheduling();
	lastSectionArmed = REALLY_OUT_OF_RANGE;
}

void Session::armAllClipsToStop(int32_t afterNumRepeats) {

	Clip* waitForClip = currentSong->getLongestClip(false, true);

	if (!waitForClip) {
		return; // Nothing to do if no Clips are playing
	}

	uint32_t quantization;
	uint32_t currentPosWithinQuantization;
	LaunchStatus launchStatus =
	    investigateSyncedLaunch(waitForClip, &currentPosWithinQuantization, &quantization, 0xFFFFFFFF, false);

	if (launchStatus == LaunchStatus::NOTHING_TO_SYNC_TO) {
		// We'd never actually get here, because there always are Clips playing if this function gets called I think
	}

	else if (launchStatus == LaunchStatus::LAUNCH_USING_QUANTIZATION) {
		int32_t pos = currentPosWithinQuantization % quantization;
		int32_t ticksTilSwap = quantization - pos;
		scheduleLaunchTiming(launchReadAtTick_ + ticksTilSwap, afterNumRepeats, quantization);
	}

	else if (launchStatus == LaunchStatus::LAUNCH_ALONG_WITH_EXISTING_LAUNCHING) {
		// Nothing to do!
	}

	// If any soloing Clips
	if (currentSong->getAnyClipsSoloing()) {
		for (int32_t l = 0; l < std::ssize(currentSong->live.clips.session_clips); l++) {
			Clip* clip = currentSong->live.clips.session_clips[l];
			clip->activeIfNoSolo = false;
			if (clip->soloingInSessionMode) {
				clip->setArmState(ArmState::ON_NORMAL);
			}
		}
	}

	// Or if no soloing Clips
	else {
		for (int32_t l = 0; l < std::ssize(currentSong->live.clips.session_clips); l++) {
			Clip* clip = currentSong->live.clips.session_clips[l];
			clip->setArmState(clip->activeIfNoSolo ? ArmState::ON_NORMAL : ArmState::OFF);
		}
	}
}

void Session::armNextSectionRendered(int32_t oldSection, int32_t numRepetitions) {
	armNextSectionOn<true>(oldSection, numRepetitions);
}

template <bool kRendered>
void Session::armNextSectionOn(int32_t oldSection, int32_t numRepetitions) {
	if (numRepetitions <= -1) {
		numRepetitions = currentSong->project.arrangement.sections[oldSection].num_repetitions;
	}
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeRows) {
		if (currentSong->live.clips.session_clips[0]->section() != oldSection) {

			int32_t newSection = SECTION_OUT_OF_RANGE;
			for (int32_t c = 1; c < std::ssize(currentSong->live.clips.session_clips);
			     c++) { // NOTE: starts at 1, not 0
				Clip* clip = currentSong->live.clips.session_clips[c];
				int32_t tempSection = currentSong->live.clips.session_clips[c - 1]->section();
				if (currentSong->project.arrangement.sections[tempSection].num_repetitions != LAUNCH_EXCLUSIVE) {
					newSection = tempSection;
				}
				if (clip->section() == oldSection && newSection != SECTION_OUT_OF_RANGE) {
					armClipsToStartOrSoloOn<kRendered>(newSection, nullptr, true, false, false, numRepetitions, false,
					                                   ArmState::ON_NORMAL);
					lastSectionArmed = newSection;
					return;
				}
			}
		}
	}
	// grid mode - just go to the next section, no need to worry about what order they're in
	else if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		if (oldSection < kMaxNumSections) {
			int32_t newSection = SECTION_OUT_OF_RANGE;
			for (int32_t c = oldSection + 1; c <= kMaxNumSections; ++c) {
				if (currentSong->project.arrangement.sections[c].num_repetitions != LAUNCH_EXCLUSIVE) {
					newSection = c;
					break;
				}
			}
			if (newSection != SECTION_OUT_OF_RANGE) {
				armClipsToStartOrSoloOn<kRendered>(newSection, nullptr, true, false, false, numRepetitions, false,
				                                   ArmState::ON_NORMAL);
				lastSectionArmed = newSection;
			}
			return;
		}
	}

	// If we're here, that was the last section
	armAllClipsToStop(numRepetitions);
	lastSectionArmed = SECTION_OUT_OF_RANGE;
}

// Returns whether it began
bool Session::giveClipOpportunityToBeginLinearRecording(Clip* clip, int32_t clipIndex, int32_t buttonPressLatency) {
	return giveClipOpportunityOn<false>(clip, clipIndex, buttonPressLatency);
}

template <bool kRendered>
bool Session::giveClipOpportunityOn(Clip* clip, int32_t clipIndex, int32_t buttonPressLatency) {

	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		return false; // Not allowed if recording to arranger
	}

	// Must do this before calling opportunityToBeginLinearLoopRecording(), which may clone a new Output
	bool currentClipHasSameOutput = (getCurrentClip() && getCurrentOutput() == clip->output);

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);

	bool newOutputCreated;
	// May create new Output
	bool begun = clip->opportunityToBeginSessionLinearRecording(modelStack, &newOutputCreated, buttonPressLatency);
	if constexpr (!kRendered) {
		if (begun && !deluge::memory::onRenderTier()) {
			// After what the render changed before it; no clip is handed in, as a caller may be walking the lists
			deluge::channel::record_take(*currentSong);
		}
	}

	if (begun) {

		// The session's row repaints, or a clip view on the output the user was viewing follows the new take: the
		// UI's call, made before the arming below
		deluge::outcome::raise(deluge::base::notify::OutcomeKind::SessionTakeBegan,
		                       deluge::base::notify::SessionTakeOutcome{clip->id(), currentClipHasSameOutput});

		if (clip->overdubNature != OverDubType::Normal && playbackHandler.isEitherClockActive()) {
			armClipToStopAction(clip);

			if (clip->getCurrentlyRecordingLinearly() && clip->overdubNature == OverDubType::ContinuousLayering) {
				// Create new clip if we're continuous-layering
				// Make it spawn more too
				if constexpr (kRendered) {
					currentSong->createPendingNextOverdubBelowClipRendered(clip, clipIndex,
					                                                       OverDubType::ContinuousLayering);
				}
				else {
					currentSong->createPendingNextOverdubBelowClip(clip, clipIndex, OverDubType::ContinuousLayering);
				}
			}
		}
	}

	if (newOutputCreated) {
		// The arranger takes the new track in at its next tick: it leaves a hold it was in and draws its rows again.
		deluge::base::notify::raise(deluge::base::notify::Dirty::OutputChanged);
	}

	return begun;
}

/**
 * doLaunch
 *
 * Launches / stops clips at a 'launch event'. This occurs at the end of the current loop in song mode,
 * and additionally to launch fill clips.
 *
 * @param isFillLaunch - A non-fill launch acts on the arm states of all clips:
 * 	                        - Regular clips that are:
 * 								- stopping or starting
 * 								- stopping or starting soloing
 *                              - becoming active or inactive due to some other clip soloing
 *                              - finishing recording
 *                          - Fill clips that are still active and are armed to stop.
 *                       After a regular launch, no regular clips should be armed.
 * 						 Fill clips can remain armed across such a launch, since if
 * 	                     the section repeat count is > 1, or a single clip has had its
 *                       repeat count incread with the select knob, the fill waits until
 *                       the last repeat, whereas doLaunch is called at the end of every
 *                       repeat.
 *
 * 	                     A fill launch starts fill clips at the correct time, such
 *                       that they _finish_ at the next launch event. A fill launch
 *                       should leave non-fill clips unaffected. Fills that launch
 *                       may override other fills if they need the same synth/kit/audio
 *                       output, but must not override a non-fill.
 *
 */
void Session::doLaunch(bool isFillLaunch) {

	if (!isFillLaunch) {
		// For a normal launch, all armed clips either stop or start, and nothing is armed afterwards.
		// For a fill launch this is not true, fills can come in and then immediately arm to stop later,
		// Plus non fills should be unaffected and must remain armed (and visibly so).
		deluge::base::notify::raise(deluge::base::notify::Dirty::ClipArming);
	}
	currentSong->deactivateAnyArrangementOnlyClips(); // In case any still playing after switch from arrangement

	bool anyLinearRecordingBefore = false;
	bool anySoloingAfter = false;
	bool anyClipsStillActiveAfter = false;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	deluge::fast_set<Output*> outputsLaunchedFor;

	// The session clips the render made since the last commit, as this launch began: not those it makes as it goes,
	// which take places the walks below have already passed, as an inserted clip's would
	const deluge::channel::PendingMadeClips pending_at_launch = deluge::channel::pending_made_clips(*currentSong);

	// First do a loop through all Clips seeing which ones are going to launch, so we can then go through again and
	// deactivate those Outputs' other Clips
	const auto gather = [&](Clip* clip, int32_t c) {
		if (isFillLaunch
		    && (clip->fillEventAtTickCount <= 0
		        || playbackHandler.lastSwungTickActioned < clip->fillEventAtTickCount)) {
			/* This clip needs no action, since it is not a fill clip,
			   or it is but it's not time to start it, or it's not armed at all. */
			return;
		}

		// Just gather a tiny bit of other info while we're at it
		anyLinearRecordingBefore = (anyLinearRecordingBefore || clip->getCurrentlyRecordingLinearly());

		// If this one's gonna launch to become active on its output (i.e. not gonna clone its output) when it wasn't
		// before...
		if (clip->armState != ArmState::OFF && !currentSong->isClipActive(clip)
		    && (!clip->isPendingOverdub || !clip->willCloneOutputForOverdub())) {

			Output* output = clip->output;

			if (isFillLaunch && clip->launchStyle() == LaunchStyle::FILL && output->getActiveClip()
			    && output->getActiveClip()->launchStyle() != LaunchStyle::FILL) {
				/* There's a non fill clip already on this output, don't launch */
				clip->setArmState(ArmState::OFF);
				return;
			}

			bool alreadyLaunchedFor = !outputsLaunchedFor.insert(output).second;

			// If already seen another Clip to launch with same Output...
			if (alreadyLaunchedFor) {

				// No need to make note of that again, but we do get dibs if we're gonna be soloing
				if (clip->armState == ArmState::ON_TO_SOLO) {
					output->isGettingSoloingClip = true;
				}
			}

			// Or if haven't yet...
			else {
				output->alreadyGotItsNewClip = false;
				output->isGettingSoloingClip = (clip->armState == ArmState::ON_TO_SOLO);
			}
		}

		if (clip->soloingInSessionMode) {
			// If it's not armed, or its arming is just to stop recording, then it's still gonna be soloing afterwards
			if (clip->armState == ArmState::OFF || clip->getCurrentlyRecordingLinearly()) {
				anySoloingAfter = true;
				anyClipsStillActiveAfter = true;
			}
		}
		else {
			if (clip->armState == ArmState::ON_TO_SOLO) {
				anySoloingAfter = true;
				anyClipsStillActiveAfter = true;
			}
			else if (clip->armState == ArmState::ON_NORMAL) {
				if (!clip->activeIfNoSolo || clip->soloingInSessionMode || clip->getCurrentlyRecordingLinearly()) {
					anyClipsStillActiveAfter = true;
				}
			}
			else { // Not armed
				if (clip->soloingInSessionMode || clip->activeIfNoSolo) {
					anyClipsStillActiveAfter = true;
				}
			}
		}
	};
	for (int32_t c = std::ssize(currentSong->live.clips.session_clips) - 1; c >= 0; c--) {
		gather(currentSong->live.clips.session_clips[c], c);
	}
	{
		// The session clips the render made since the last commit, at the places they will take
		const deluge::channel::PendingMadeClips& pending = pending_at_launch;
		for (std::size_t i = pending.count; i > 0; i--) {
			if (pending.lists[i - 1] == deluge::model::ClipList::Session
			    && !deluge::channel::dropped(*pending.clips[i - 1])
			    && !std::ranges::contains(currentSong->live.clips.session_clips, pending.clips[i - 1])) {
				gather(pending.clips[i - 1], pending.indexes[i - 1]);
			}
		}
	}

	// Normally it's enough that we set alreadyGotItsNewClip and isGettingSoloingClip on just the Outputs who have a
	// Clip launching. But in the case where soloing is stopping entirely, other Clips are going to be launching, so
	// we'll need to actually set these on all Outputs.
	if (!anySoloingAfter && currentSong->anyClipsSoloing) {
		deluge::model::for_each_output(*currentSong, [&](Output& each) {
			Output* const output = &each;
			output->alreadyGotItsNewClip = false;
			output->isGettingSoloingClip = false;
		});
	}
	int32_t distanceTilLaunchEvent = 0; // For if clips automatically armed cos they just started recording a loop

	// Ok, now action all currently playing clips. This includes clips armed to start recording or stop - including ones
	// which weren't actually armed to stop but need to stop in order to make way for other ones which were armed to
	// start. But we can't action the starting of any Clips yet, until all stopping is done.
	const auto action_playing = [&](Clip* clip, int32_t c) {
		clip->wasActiveBefore = currentSong->isClipActive(clip);

		// If active now (same as before cos we haven't changed it yet)...
		if (clip->wasActiveBefore) {

			bool stoppedLinearRecording = false;
			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);
			Output* output = clip->output;

			if (isFillLaunch && clip->launchStyle() != LaunchStyle::FILL) {
				/* For a fill launch, ignore all other clips */
				return;
			}

			// If armed to solo...
			if (clip->armState == ArmState::ON_TO_SOLO) {

				// We were active before, and we'll still be active, so no big change, just this:
				clip->soloingInSessionMode = true;
				clip->setArmState(ArmState::OFF);

				// If wanting to stop recording linearly at the same time as that...
				if (clip->getCurrentlyRecordingLinearly()) {
					// Won't be a pending overdub - those aren't allowed if we're gonna be soloing
					clip->finishLinearRecording(modelStackWithTimelineCounter, nullptr);
					stoppedLinearRecording = true;
				}
			}

			// start up an overdub
			else if (clip->armState == ArmState::ON_TO_RECORD) {
				if (clip->getCurrentlyRecordingLinearly()) {
					clip->finishLinearRecording(modelStackWithTimelineCounter, nullptr);
					stoppedLinearRecording = true;
				}
				clip->setArmState(ArmState::OFF);
				clip->setPos(modelStackWithTimelineCounter, 0, false);

				giveClipOpportunityOn<true>(clip, c, 0); // a launch: the render's

				// If that caused it to be armed *again*...
				if (clip->armState == ArmState::ON_NORMAL) {
					distanceTilLaunchEvent = std::max(distanceTilLaunchEvent, clip->loopLength());
				}
			}
			// If armed to stop (these mean stop normally or end soloing respectively)
			else if ((clip->armState == ArmState::ON_NORMAL || clip->armState == ArmState::ON_TO_SOLO)
			         && !isFillLaunch) {

				clip->setArmState(ArmState::OFF);

				// If output-recording (resampling) is stopping, we don't actually want to deactivate this Clip
				if (playbackHandler.stopOutputRecordingAtLoopEnd) {
					goto stopOnlyIfOutputTaken;
				}

				// Recording linearly
				if (clip->getCurrentlyRecordingLinearly()) {
doFinishLinearRecording:
					Clip* nextPendingOverdub = currentSong->getPendingOverdubWithOutput(clip->output);
					if (nextPendingOverdub) {
						// Copy this again, in case it's changed since it was created. On the tick the copy's reads of
						// the source's record are its write's own, which W4 moves off the render
						std::optional<deluge::RenderReadProbe> probe;
						if (deluge::memory::onRenderTier()) {
							probe.emplace();
						}
						nextPendingOverdub->copyBasicsFrom(clip);
					}

					clip->finishLinearRecording(modelStackWithTimelineCounter, nextPendingOverdub);
					stoppedLinearRecording = true;

					// After finishing recording linearly, normally we just keep playing.
					goto stopOnlyIfOutputTaken;
				}

				// Or, all other cases
				else {

					// If stopping soloing...
					if (clip->soloingInSessionMode) {

						clip->soloingInSessionMode = false;

						if (anySoloingAfter) {
							goto becameInactiveBecauseOfAnotherClipSoloing;
						}
						else {
							if (clip->activeIfNoSolo) {
								goto stopOnlyIfOutputTaken;
							}
							else {
								goto becameInactiveBecauseOfAnotherClipSoloing;
							}
						}
					}

becameInactiveNormally:
					clip->activeIfNoSolo = false;

becameInactiveBecauseOfAnotherClipSoloing:
					clip->expectNoFurtherTicks(currentSong, true);

					if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
						clip->getClipToRecordTo()->endInstance(playbackHandler.getActualArrangementRecordPos(), true);
					}
				}
			}

			// Or if not armed, check we're allowed to still be going
			else {

stopOnlyIfOutputTaken:
				// If some other Clip is gonna start soloing
				if (!currentSong->anyClipsSoloing && anySoloingAfter) {
					if (!stoppedLinearRecording && clip->getCurrentlyRecordingLinearly()) {
						goto doFinishLinearRecording;
					}
					else {
						goto becameInactiveBecauseOfAnotherClipSoloing; // Specifically do not change
						                                                // clip->activeIfNoSolo!
					}
				}

				// If some other Clip is launching for this Output, we gotta stop
				if (outputsLaunchedFor.contains(output)) {

					if (clip->launchStyle() == LaunchStyle::FILL) {
						// Must also disarm it if a fill clip to avoid it
						// re-starting at the eventual launch event.
						clip->setArmState(ArmState::OFF);
					}

					// If we're linearly recording, we want to stop that as well as ceasing to be active
					if (!stoppedLinearRecording && clip->getCurrentlyRecordingLinearly()) {
						goto doFinishLinearRecording;
					}
					else {
						if (clip->soloingInSessionMode) {
							clip->soloingInSessionMode = false;
							goto becameInactiveBecauseOfAnotherClipSoloing; // Specifically do not change
							                                                // clip->activeIfNoSolo!
						}
						else {
							goto becameInactiveNormally;
						}
					}
				}

				// Otherwise, no action needed - this Clip can just keep being active
			}
		}
	};
	for (int32_t c = std::ssize(currentSong->live.clips.session_clips) - 1; c >= 0; c--) {
		action_playing(currentSong->live.clips.session_clips[c], c);
	}
	{
		// The session clips the render made since the last commit, at the places they will take
		const deluge::channel::PendingMadeClips& pending = pending_at_launch;
		for (std::size_t i = pending.count; i > 0; i--) {
			if (pending.lists[i - 1] == deluge::model::ClipList::Session
			    && !deluge::channel::dropped(*pending.clips[i - 1])
			    && !std::ranges::contains(currentSong->live.clips.session_clips, pending.clips[i - 1])) {
				action_playing(pending.clips[i - 1], pending.indexes[i - 1]);
			}
		}
	}

	// Now's the point where old linear recording has ended, and new is yet to begin: the next pass, so what was noted
	// of the old take goes in its step and what the new takes record in one of their own
	deluge::playback::begin_pass();

	bool sectionWasJustLaunched = (lastSectionArmed < SECTION_OUT_OF_RANGE);
	bool anyLinearRecordingAfter = false;

	// Now action the launching of Clips
	const auto launch = [&](Clip* clip, int32_t c) {
		if (isFillLaunch
		    && (clip->fillEventAtTickCount <= 0
		        || playbackHandler.lastSwungTickActioned < clip->fillEventAtTickCount)) {
			// In fill launches, ignore everything except fill clips that are launching
			// this very moment.
			return;
		}

		// Once we laucnh a fill clip, reset its fill event tick count otherwise it will
		// trigger again later.
		clip->fillEventAtTickCount = 0;

		Output* output = clip->output;

		// If we didn't already deal with this Clip, meaning it wasn't active before this launch event...
		if (!clip->wasActiveBefore) {

			bool wasArmedToStartSoloing = (clip->armState == ArmState::ON_TO_SOLO);

			// If it's not armed, normally nothing needs to happen of course - it can just stay inactive
			if (clip->armState == ArmState::OFF) {

				// But if other soloing has stopped and we're suddenly to become active as a result...
				if (!anySoloingAfter && clip->activeIfNoSolo && currentSong->anyClipsSoloing) {
					goto probablyBecomeActive;
				}
			}

			// But if it is armed, to start playing, recording, or soloing...
			else {

				clip->setArmState(ArmState::OFF);

probablyBecomeActive:
				// If the Output already got its new Clip, then this Clip has missed out and can't become active on it
				if (output->alreadyGotItsNewClip || (output->isGettingSoloingClip && !wasArmedToStartSoloing)) {
					// This clip is not the solo clip

					// But, if we're a pending overdub that's going to clone its Output...
					if (clip->isPendingOverdub && clip->willCloneOutputForOverdub()) {
						goto doNormalLaunch;
					}

					clip->activeIfNoSolo = false;
				}

				// Otherwise, everything's fine and we can launch this Clip
				else {

					output->alreadyGotItsNewClip = true;

doNormalLaunch:
					clip->soloingInSessionMode = wasArmedToStartSoloing;
					if (!wasArmedToStartSoloing) {
						clip->activeIfNoSolo = true;
					}

					ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

					clip->setPos(modelStackWithTimelineCounter, 0, false);

					giveClipOpportunityOn<true>(clip, c, 0);
					output = clip->output; // A new Output may have been created as recording began

					// If that caused it to be armed *again*...
					if (clip->armState == ArmState::ON_NORMAL) {
						distanceTilLaunchEvent = std::max(distanceTilLaunchEvent, clip->loopLength());
					}

					// Arm it again if a fill, so it stops at the launchEvent
					if (isFillLaunch && (clip->launchStyle() == LaunchStyle::FILL)) {
						clip->setArmState(ArmState::ON_NORMAL);
					}

					// Must be after giveClipOpportunityToBeginLinearRecording(),
					// cos this call clears any recorded-early notes
					// A launched clip now its output's active one: MIDI follow's controller takes its values, sent
					// by the interaction tier (a launch runs on the render)
					if (output->setActiveClip(modelStackWithTimelineCounter)) {
						deluge::base::notify::raise(deluge::base::notify::Dirty::FollowFeedback);
					}

					if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
						clip->beginInstance(currentSong, playbackHandler.getActualArrangementRecordPos());
					}
				}
			}
		}

		// Arm it again if a ONCE clip, so it stops at the launchEvent
		if (!isFillLaunch && (clip->activeIfNoSolo || clip->soloingInSessionMode)
		    && clip->launchStyle() == LaunchStyle::ONCE && clip->armState == ArmState::OFF) {
			clip->setArmState(ArmState::ON_NORMAL);
			distanceTilLaunchEvent = std::max(distanceTilLaunchEvent, clip->loopLength());
		}

		bool clipActiveAfter = clip->soloingInSessionMode || (clip->activeIfNoSolo && !anySoloingAfter);

		if (clipActiveAfter) {
			anyLinearRecordingAfter = (anyLinearRecordingAfter || clip->getCurrentlyRecordingLinearly());
		}

		// If we found a playing Clip outside of the armed section, or vice versa, then we can't say we legitimately
		// just launched a section
		if (clip->launchStyle() != LaunchStyle::FILL && clipActiveAfter != (clip->section() == lastSectionArmed)
		    && currentSong->project.arrangement.sections[clip->section()].num_repetitions != LAUNCH_EXCLUSIVE) {
			sectionWasJustLaunched = false;
		}
	};
	for (int32_t c = std::ssize(currentSong->live.clips.session_clips) - 1; c >= 0; c--) {
		launch(currentSong->live.clips.session_clips[c], c);
	}
	{
		// The session clips the render made since the last commit, at the places they will take
		const deluge::channel::PendingMadeClips& pending = pending_at_launch;
		for (std::size_t i = pending.count; i > 0; i--) {
			if (pending.lists[i - 1] == deluge::model::ClipList::Session
			    && !deluge::channel::dropped(*pending.clips[i - 1])
			    && !std::ranges::contains(currentSong->live.clips.session_clips, pending.clips[i - 1])) {
				launch(pending.clips[i - 1], pending.indexes[i - 1]);
			}
		}
	}

	currentSong->anyClipsSoloing = anySoloingAfter;

	if (!isFillLaunch) {
		// If some Clips are playing and they're all in the same section, we want to arm the next section
		if (sectionWasJustLaunched
		    && currentSong->project.arrangement.sections[lastSectionArmed].num_repetitions >= 1) {
			armNextSectionRendered(lastSectionArmed);
		}

		// Otherwise...
		else {

			bool sectionManuallyStopped = (lastSectionArmed == SECTION_OUT_OF_RANGE);

			lastSectionArmed = REALLY_OUT_OF_RANGE;

			// If no Clips active anymore...
			if (!anyClipsStillActiveAfter) {

				// If we're using the internal clock, we have the power to stop playback entirely
				if (playbackHandler.isInternalClockActive()) {

					// If user is stopping resampling...
					if (playbackHandler.stopOutputRecordingAtLoopEnd) {
						playbackHandler.endPlaybackRendered();
					}

					// Or if the action was to manually stop all sections, which could happen if the last section in the
					// song was playing, or if the user ended output recording with playback
					else if (sectionManuallyStopped) {

						// Stop playback entirely
						playbackHandler.endPlaybackRendered();

						int32_t sectionToArm;
						// And re-activate the first section
						if (currentSong->sectionToReturnToAfterSongEnd < SECTION_OUT_OF_RANGE) {
							sectionToArm = currentSong->sectionToReturnToAfterSongEnd;
						}
						else {
							Clip* topClip = currentSong->live.clips
							                    .session_clips[std::ssize(currentSong->live.clips.session_clips) - 1];
							sectionToArm = topClip->section();
						}
						armSectionWhenNeitherClockActive(modelStack, sectionToArm, true);
						armingChanged();
					}
				}
			}

			// Or if some Clips still active...
			else {

				// If AudioClip recording just began...
				if (distanceTilLaunchEvent) {
					scheduleLaunchTiming(playbackHandler.lastSwungTickActioned + distanceTilLaunchEvent, 1,
					                     distanceTilLaunchEvent);
					armingChanged();
				}
			}
		}
	}

	// If we were doing linear recording before, but we just stopped, then exit RECORD mode, as indicated on LED
	if (anyLinearRecordingBefore && !anyLinearRecordingAfter) {
		if (playbackHandler.recording == RecordingMode::NORMAL) {
			playbackHandler.recording = RecordingMode::OFF;
			playbackHandler.setLedStates();
		}
	}

	AudioEngine::bypassCulling = true;
}

void Session::justAbortedSomeLinearRecording() {
	if (playbackHandler.isEitherClockActive() && currentPlaybackMode == this) {

		for (int32_t c = std::ssize(currentSong->live.clips.session_clips) - 1; c >= 0; c--) {
			Clip* clip = currentSong->live.clips.session_clips[c];

			if ((clip->isPendingOverdub && !deluge::channel::dropped(*clip)) || clip->getCurrentlyRecordingLinearly()) {
				return;
			}
		}
		for (Clip* clip : deluge::channel::pending_made_clips(*currentSong)) {
			if (clip->isPendingOverdub && !deluge::channel::dropped(*clip)) {
				return; // one the render made since the last commit
			}
		}

		// Exit RECORD mode, as indicated on LED
		if (playbackHandler.recording == RecordingMode::NORMAL) {
			playbackHandler.switch_recording_off();
			playbackHandler.setLedStates();
		}
	}
}

void Session::scheduleLaunchTiming(int64_t atTickCount, int32_t numRepeatsUntil,
                                   int32_t armedLaunchLengthForOneRepeat) {
	// The launch's schedule is the render's tick's: read and written with the render held off
	deluge::playback::MoveSection section{"Session::scheduleLaunchTiming"};
	if (atTickCount > launchEventAtSwungTickCount) {
		deluge::playback::notePositionWrite();
		playbackHandler.stopOutputRecordingAtLoopEnd = false;
		switchToArrangementAtLaunchEvent = false;
		launchEventAtSwungTickCount = atTickCount;
		numRepeatsTilLaunch = numRepeatsUntil;
		currentArmedLaunchLengthForOneRepeat = armedLaunchLengthForOneRepeat;

		int32_t ticksTilLaunchEvent = atTickCount - playbackHandler.lastSwungTickActioned;
		if (playbackHandler.swungTicksTilNextEvent > ticksTilLaunchEvent) {
			playbackHandler.swungTicksTilNextEvent = ticksTilLaunchEvent;
			playbackHandler.scheduleSwungTick();
		}
	}
}

int32_t Session::getNumSixteenthNotesRemainingTilLaunch() {
	float ticksRemaining = static_cast<float>(launchEventAtSwungTickCount - playbackHandler.lastSwungTickActioned
	                                          - playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick());
	float sixteenthNotesRemaining = std::round(ticksRemaining / currentSong->getSixteenthNoteLength());
	// if there is more than 1 repeat remaining, we need to adjust the number of sixteenth notes remaining
	// as number of ticksRemaining is only accurate for 1 repeat
	if (numRepeatsTilLaunch > 1) {
		sixteenthNotesRemaining += (((numRepeatsTilLaunch - 1) * currentArmedLaunchLengthForOneRepeat)
		                            / currentSong->getSixteenthNoteLength());
	}
	return static_cast<int32_t>(sixteenthNotesRemaining);
}

void Session::scheduleFillEvent(Clip* clip, int64_t atTickCount) {
	// The fill's schedule is the render's tick's: read and written with the render held off
	deluge::playback::MoveSection section{"Session::scheduleFillEvent"};
	deluge::playback::notePositionWrite();
	clip->fillEventAtTickCount = atTickCount;
	int32_t ticksTilFillEvent = atTickCount - playbackHandler.lastSwungTickActioned;
	if (playbackHandler.swungTicksTilNextEvent > ticksTilFillEvent) {
		playbackHandler.swungTicksTilNextEvent = ticksTilFillEvent;
		playbackHandler.scheduleSwungTick();
	}
}

void Session::cancelAllLaunchScheduling() {
	launchEventAtSwungTickCount = 0;
}

void Session::showLaunchRepeatsRemaining() {
	if (songLoader.isLoadingSong()) {
		songLoader.displayLoopsRemainingPopup();
	}
	else {
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
	}
}

void Session::launchSchedulingMightNeedCancelling() {
	// A song swap is armed only once the loaded song is complete: until then any scheduled launch is the clips'.
	if (!preLoadedSongIsComplete.load(std::memory_order_acquire) && !areAnyClipsArmed()) {
		cancelAllLaunchScheduling();
		if (songLoader.isLoadingSong()) {
			songLoader.displayLoopsRemainingPopup(); // Wait, could this happen?
		}
		else {
			deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		}
	}
}

// Taking sync-scaling and the Clip's length into account, puts us at the place in the Clip as if playback had occurred
// under these conditions since the input clock started. Presumably we'd call this if the conditions have changed (e.g.
// sync-scaling changed) and we want to restore order
void Session::reSyncClipToSongTicks(Clip* clip) {

	if (clip->armState != ArmState::OFF) {
		clip->setArmState(ArmState::OFF);
		launchSchedulingMightNeedCancelling();
	}

	// If Clip inactive, nothing to do
	if (!currentSong->isClipActive(clip)) {
		return;
	}

	// The render's tick count and the clip's move, with the render held off between them
	deluge::playback::MoveSection section{"Session::reSyncClipToSongTicks"};

	// I've sort of forgotten why this bit here is necessary (well, I know it deals with the skipping of ticks). Could
	// it just be put into the setPos() function? I basically copied this from Editor::launchClip()
	int32_t modifiedStartPos = (int32_t)playbackHandler.lastSwungTickActioned;
	while (modifiedStartPos < 0) {
		modifiedStartPos += clip->loopLength(); // Fairly unlikely I think
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);

	clip->setPos(modelStack, modifiedStartPos);

	clip->resumePlayback(modelStack);
}

// Will appropriately change a Clip's play-pos to sync it to input MIDI clock or another appropriate Clip's play-pos.
// Currently called only when a Clip is created or resized. In some cases, it'll determine that it doesn't want to
// resync the Clip - e.g. if there's nothing "nice" to sync it to. But if mustSetPosToSomething is supplied as true,
// then we'll make sure we still set the pos to something / sync it to something (because it presumably didn't have a
// valid pos yet). Check playbackHandler.isEitherClockActive() before calling this.
void Session::reSyncClip(ModelStackWithTimelineCounter* modelStack, bool mustSetPosToSomething, bool mayResumeClip) {

	Clip* clip = (Clip*)modelStack->getTimelineCounter();

	bool armingCancelled = clip->cancelAnyArming();
	if (armingCancelled) {
		launchSchedulingMightNeedCancelling();
	}

	if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(clip)) {
		// What the render's tick has reached and the clip's move to it, with the render held off between them
		deluge::playback::MoveSection section{"Session::reSyncClip"};

		// If following external clock...
		if (playbackHandler.isExternalClockActive()) {

			// If this is in fact the sync-scaling Clip, we want to resync all Clips. The song will have already updated
			// its inputTickMagnitude
			if (modelStack->song->sync_scaling_clip_id() == std::optional<uint32_t>{clip->id()}) {
				playbackHandler.resyncInternalTicksToInputTicks(modelStack->song);
			}

			// Otherwise, set its position according to the incoming clock count. (Wait, why on earth do I have it not
			// syncing to other Clips in such cases? Some weird historical Deluge relic?)
			else {

				if (mustSetPosToSomething) {
doReSyncToSongTicks:
					reSyncClipToSongTicks(clip);
				}

				else {
					// ...but only if Clip length is a square multiple of input clock scaling
					uint32_t a = modelStack->song->getInputTickScale();
					while (a < clip->loopLength()) {
						a <<= 1;
					}
					if (a == clip->loopLength()) {
						goto doReSyncToSongTicks;
					}
				}
			}
		}

		// Or if playing from internal clock, then try to sync to another Clip with a similar-looking length (i.e.
		// hopefully the same time signature)
		else {
			Clip* syncToClip =
			    modelStack->song->getLongestActiveClipWithMultipleOrFactorLength(clip->loopLength(), false, clip);
			if (syncToClip) {

				int32_t oldPos = clip->lastProcessedPos;
				clip->setPos(modelStack, syncToClip->getCurrentPosAsIfPlayingInForwardDirection());
				int32_t newPos = clip->lastProcessedPos;

				// Only call "resume" if pos actually changed. This way, we can save some dropping out of AudioClips
				if (oldPos != newPos || mustSetPosToSomething) {
					if (mayResumeClip) {
						clip->resumePlayback(modelStack);
					}
				}
				else {
					goto doAudioClipStuff;
				}
			}
			else {
				if (mustSetPosToSomething) {
					goto doReSyncToSongTicks;
				}

				// For AudioClips, even if we're not gonna call resumePlayback(), we still need to do some other stuff
				// if length has been changed (which it probably has if we're here)
doAudioClipStuff:
				if (clip->type == ClipType::AUDIO) {
					((AudioClip*)clip)->setupPlaybackBounds();
					((AudioClip*)clip)->sampleZoneChanged(modelStack);
				}
			}
		}
	}
}

void Session::userWantsToUnsoloClip(Clip* clip, bool forceLateStart, int32_t buttonPressLatency) {
	// If Deluge not playing session, easy
	if (!hasPlaybackActive()) {
doUnsolo:
		unsoloClip(clip);
	}

	// Or if Deluge *is* playing session...
	else {

		if (forceLateStart) {
			if (!playbackHandler.isEitherClockActive()) {
				goto doTempolessRecording;
			}
			else {
				goto doUnsolo;
			}
		}

		else {

			// Tempoless recording
			if (!playbackHandler.isEitherClockActive()) {
doTempolessRecording:
				if (clip->getCurrentlyRecordingLinearly()) { // Always true?
					playbackHandler.finishTempolessRecording(true, buttonPressLatency);
					return;
				}
			}

			// Otherwise, normal case - arm this Clip to stop soloing
			else {

				// armClips0(0, clip, false, forceLateStart); // Force "late start" if user holding shift button
				clip->setArmState(ArmState::ON_NORMAL);
				int64_t wantToStopAtTime =
				    playbackHandler.getActualSwungTickCount()
				    - clip->getClipToRecordTo()->getActualCurrentPosAsIfPlayingInForwardDirection()
				    + clip->loopLength();
				scheduleLaunchTiming(wantToStopAtTime, 1, clip->loopLength());
			}
		}
	}
}

// clipIndex is optional
void Session::cancelArmingForClip(Clip* clip, int32_t* clipIndex) {
	clip->setArmState(ArmState::OFF);

	if (clip->getCurrentlyRecordingLinearly()) {
		bool anyDeleted = currentSong->deletePendingOverdubs(clip->output, clipIndex);
		if (anyDeleted) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
		}
	}

	launchSchedulingMightNeedCancelling();
}

// Beware - calling this might insert or delete a Clip! E.g. if we disarm a Clip that had a pending overdub, the overdub
// will get deleted. clipIndex is optional.
void Session::toggleClipStatus(Clip* clip, int32_t* clipIndex, bool doInstant, int32_t buttonPressLatency) {

	// Not allowed if playing arrangement
	if (playbackHandler.playbackState && currentPlaybackMode == &arrangement) {
		return;
	}

	// An arrangement-only clip has no section (255); it is never launch-exclusive.
	const uint8_t section = clip->section();
	if (section >= kMaxNumSections
	    || currentSong->project.arrangement.sections[section].num_repetitions != LAUNCH_EXCLUSIVE) {
		lastSectionArmed = REALLY_OUT_OF_RANGE;
	}

	// If Clip armed, cancel arming - but not if it's an "instant" toggle
	if (clip->launchStyle() == LaunchStyle::FILL && clip->armState != ArmState::OFF && !clip->isActiveOnOutput()) {
		// Fill clips can be disarmed (to start) if they haven't started yet
		// Allowing the user to disarm them while armed to stop risks them
		// getting stuck on after the launchEvent.
		cancelArmingForClip(clip, clipIndex);
	}
	else if (clip->armState != ArmState::OFF && !doInstant) {
		cancelArmingForClip(clip, clipIndex);
	}

	// If Clip soloing
	else if (clip->soloingInSessionMode) {
		userWantsToUnsoloClip(clip, doInstant, buttonPressLatency);
	}

	// Or, if some other Clip is soloed, just toggle the playing status - it won't make a difference
	else if (currentSong->getAnyClipsSoloing()) {
		clip->activeIfNoSolo = !clip->activeIfNoSolo;

		// If became "active" (in background behind soloing), need to "deactivate" any other Clips - still talking about
		// in the "background" here.
		if (clip->activeIfNoSolo) {
			// For each Clip in session
			for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
				Clip* thisClip = currentSong->live.clips.session_clips[c];

				if (thisClip != clip && thisClip->output == clip->output) {
					thisClip->activeIfNoSolo = false;
				}
			}
		}
	}

	// Or if no other Clip was soloed...
	else {

		// If Clip STOPPED
		if (!clip->activeIfNoSolo) {

			// If Deluge not playing, easy
			if (!playbackHandler.isEitherClockActive()) {
				clip->activeIfNoSolo = true;

				alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
				ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
				ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

				currentSong->assertActiveness(modelStackWithTimelineCounter);

				// Special case if doing tempoless recording elsewhere - this action stops that
				if (playbackHandler.playbackState) {
					playbackHandler.finishTempolessRecording(true, buttonPressLatency);
					deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
					return;
				}
			}

			// Or if Deluge playing
			else {
				userWantsToArmClipsToStartOrSolo(0, clip, false,
				                                 doInstant); // Force "late start" if user holding shift button
			}
		}

		// Or if Clip PLAYING
		else {

			// Playback on
			if (playbackHandler.playbackState) {

				// Tempoless recording
				if (!playbackHandler.isEitherClockActive()) {

					if (clip->getCurrentlyRecordingLinearly()) { // Always true?
						playbackHandler.finishTempolessRecording(true, buttonPressLatency);
						return;
					}
				}

				// Session active
				else if (currentPlaybackMode == this) {

					// Instant-stop
					if (doInstant || clip->launchStyle() == LaunchStyle::FILL) {
						if (clip->armState != ArmState::OFF) { // In case also already armed
							clip->setArmState(ArmState::OFF);
							launchSchedulingMightNeedCancelling();
						}

						// Linear recording - stopping instantly in this case means reducing the Clip's length and
						// arming to stop recording real soon, at next tick
						if (clip->getCurrentlyRecordingLinearly()) {
							cancelAllArming();
							cancelAllLaunchScheduling();
							deluge::edits::Context ctx{*currentSong, currentSong->project};
							(void)deluge::edits::set_recorded_length(ctx, deluge::project::ClipId{clip->id()},
							                                         clip->getLivePos() + 1);
							armClipToStopAction(clip);

							clip->notify_content_changed();
							if (getCurrentClip()) {
								if (getCurrentClip()->onAutomationClipView) {
									deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
								}
								else {
									deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
								}
							}
						}

						// Or normal
						else {
							clip->expectNoFurtherTicks(currentSong);

							if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
								clip->getClipToRecordTo()->endInstance(playbackHandler.getActualArrangementRecordPos());
							}

							clip->activeIfNoSolo = false;
						}
					}

					// Or normal arm-to-stop
					else {
						armClipToStopAction(clip);
					}
				}

				// Arranger active
				else {
					return;
				}
			}

			// Playback off
			else {
				clip->activeIfNoSolo = false;
			}
		}
	}

	armingChanged();
}

void Session::apply(const deluge::playback::LaunchCommand& command) {
	using Kind = deluge::playback::LaunchCommand::Kind;
	Clip* clip = currentSong->clipForId(std::to_underlying(command.clip));
	if (clip == nullptr) {
		return; // its clip went before the command reached the engine
	}
	switch (command.kind) {
	case Kind::TOGGLE:
		toggleClipStatus(clip, nullptr, command.immediate, command.button_latency);
		break;
	case Kind::SOLO:
		soloClipAction(clip, command.immediate, command.button_latency);
		break;
	case Kind::SET_RECORD_ARM:
		clip->armedForRecording = command.armed;
		break;
	case Kind::DISARM:
		clip->setArmState(ArmState::OFF);
		break;
	}
}

// Beware - calling this might insert a Clip!
void Session::armClipToStopAction(Clip* clip) {
	clip->setArmState(ArmState::ON_NORMAL);

	int32_t actualCurrentPos = (uint32_t)clip->getClipToRecordTo()->getActualCurrentPosAsIfPlayingInForwardDirection()
	                           % (uint32_t)clip->loopLength();
	int64_t wantToStopAtTime = playbackHandler.getActualSwungTickCount() - actualCurrentPos + clip->loopLength();

	scheduleLaunchTiming(wantToStopAtTime, 1, clip->loopLength());
}

void Session::soloClipAction(Clip* clip, bool doInstant, int32_t buttonPressLatency) {
	lastSectionArmed = REALLY_OUT_OF_RANGE;

	bool anyClipsDeleted = false;

	// If it was already soloed...
	if (clip->soloingInSessionMode) {
		userWantsToUnsoloClip(clip, doInstant, buttonPressLatency);
	}

	// Or if it wasn't...
	else {

		// No automatic overdubs are allowed during soloing, cos that's just too complicated
		anyClipsDeleted = currentSong->deletePendingOverdubs();

		// If either playback is off or there's tempoless recording...
		if (!playbackHandler.isEitherClockActive()) {

			alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

			soloClipRightNow(modelStackWithTimelineCounter);

			// Special case if doing tempoless recording elsewhere
			if (playbackHandler.playbackState) {
				playbackHandler.finishTempolessRecording(true, buttonPressLatency);
				deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
				goto renderAndGetOut;
			}
		}

		else {
			userWantsToArmClipsToStartOrSolo(0, clip, false, doInstant, true, 1, true,
			                                 ArmState::ON_TO_SOLO); // Force "late start" if user holding shift button
		}
	}

	armingChanged();

renderAndGetOut:
	if (anyClipsDeleted) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	}
}

void Session::armSection(uint8_t section, int32_t buttonPressLatency) {

	// Get rid of soloing. And if we're not a "share" section, get rid of arming too
	currentSong->turnSoloingIntoJustPlaying(currentSong->project.arrangement.sections[section].num_repetitions >= 0);

	// If every Clip in this section is already playing, and no other Clips are (unless we're a "share" section), then
	// there's no need to launch the section because it's already playing. So, make sure this isn't the case before we
	// go and do anything more
	for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
		Clip* clip = currentSong->live.clips.session_clips[c];

		// If a Clip in the section is not playing...
		if (clip->section() == section && !clip->activeIfNoSolo) {
			goto yupThatsFine; // Remember, we cancelled any soloing, above
		}

		// If a Clip in another section is playing and we're not a "share" section...
		if (currentSong->project.arrangement.sections[section].num_repetitions > -1 && clip->section() != section
		    && ((clip->armState != ArmState::OFF) != clip->activeIfNoSolo)) {
			goto yupThatsFine;
		}
	}

	// If we're here, no need to continue
	launchSchedulingMightNeedCancelling();
	armingChanged();
	return;

yupThatsFine:
	bool stopAllOtherClips = (currentSong->project.arrangement.sections[section].num_repetitions >= 0);

	// If Deluge not playing
	if (!playbackHandler.isEitherClockActive()) {

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

		armSectionWhenNeitherClockActive(modelStack, section, stopAllOtherClips);

		if (playbackHandler.playbackState) {
			playbackHandler.finishTempolessRecording(true, buttonPressLatency);
			return;
		}
	}

	// Or if Deluge playing
	else {
		userWantsToArmClipsToStartOrSolo(
		    section, nullptr, stopAllOtherClips, false,
		    false); // Don't allow "late start". It's too fiddly to implement, and rarely even useful for sections

		if (currentSong->project.arrangement.sections[section].num_repetitions != LAUNCH_EXCLUSIVE) {
			lastSectionArmed = section;
		}
	}

	armingChanged();
}

// Probably have to call armingChanged() after this.
// Can sorta be applicable either then !playback state, or when tempoless recording.
void Session::armSectionWhenNeitherClockActive(ModelStack* modelStack, int32_t section, bool stopAllOtherClips) {
	for (int32_t c = 0; c < std::ssize(modelStack->song->live.clips.session_clips); c++) {
		Clip* clip = modelStack->song->live.clips.session_clips[c];

		if (clip->section() == section && clip->launchStyle() != LaunchStyle::FILL && !clip->activeIfNoSolo) {
			clip->activeIfNoSolo = true;

			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

			modelStack->song->assertActiveness(modelStackWithTimelineCounter);
		}

		if (stopAllOtherClips && clip->section() != section && clip->activeIfNoSolo
		    && currentSong->project.arrangement.sections[clip->section()].num_repetitions != LAUNCH_EXCLUSIVE) {
			// thisClip->expectNoFurtherTicks(currentSong); // No, don't need this, cos it's not playing!
			clip->activeIfNoSolo = false;
		}
	}
}

// Updates LEDs after arming changed
void Session::armingChanged() {
	// Each surface that shows arming draws it again; the others ignore the facts.
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	// The song screen (the launch countdown, which a finished launch takes down).
	deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
	if (hasPlaybackActive()) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::ClipArming);
	}
}

void Session::scheduleOverdubToStartRecording(Clip* overdub, Clip* clipAbove) {

	if (!playbackHandler.isEitherClockActive()) {
		return;
	}

	Clip* waitForClip = clipAbove;
	if (!waitForClip || !currentSong->isClipActive(waitForClip)) {
		waitForClip = currentSong->getLongestActiveClipWithMultipleOrFactorLength(overdub->loopLength(), true, overdub);
	}

	uint32_t quantization;
	uint32_t currentPosWithinQuantization;
	LaunchStatus launchStatus =
	    investigateSyncedLaunch(waitForClip, &currentPosWithinQuantization, &quantization, overdub->loopLength(), true);

	// If nothing to sync to, which means no other Clips playing...
	if (launchStatus == LaunchStatus::NOTHING_TO_SYNC_TO) {
		playbackHandler.endPlayback();
		playbackHandler.setupPlaybackUsingInternalClock(); // We're restarting playback, but it was already happening,
		                                                   // so no need for PGMs
	}

	// This case, too, can only actually happen if no Clips are playing
	else if (launchStatus == LaunchStatus::LAUNCH_ALONG_WITH_EXISTING_LAUNCHING) {}

	else { // LaunchStatus::LAUNCH_USING_QUANTIZATION
		currentPosWithinQuantization = currentPosWithinQuantization % quantization;
		uint32_t ticksTilStart = quantization - currentPosWithinQuantization;
		int64_t launchTime = launchReadAtTick_ + ticksTilStart;

		scheduleLaunchTiming(launchTime, 1, quantization);
	}

	armingChanged();
}

void Session::armClipsAlongWithExistingLaunching(ArmState armState, uint8_t section, Clip* clip) {
	// If just one Clip...
	if (clip) {
		armClipLowLevel(clip, armState);
	}
	else // Or, if a whole section...
	{
		for (int l = 0; l < std::ssize(currentSong->live.clips.session_clips); l++) {
			Clip* thisClip = currentSong->live.clips.session_clips[l];
			if (thisClip->section() == section && thisClip->launchStyle() != LaunchStyle::FILL) {
				// If we're arming a section, we know there's no soloing or armed Clips, so that's easy.
				// Only arm if it's not playing
				if (!thisClip->activeIfNoSolo) {
					armClipLowLevel(thisClip, armState);
				}
			}
		}
	}
}

void Session::restartPlaybackOnSection(uint8_t section, int32_t repeats) {
	// Asked for by the launch tick a job ago: only if the session still plays on its own clock
	if (currentPlaybackMode != &session || !playbackHandler.isInternalClockActive()) {
		return;
	}
	// The launch is investigated again: a clip launched since gives the section something to sync to, and then it is
	// armed to that, not restarted
	userWantsToArmClipsToStartOrSolo(section, nullptr, true, false, false, repeats, false);
	armingChanged();
}

void Session::armClipsWithNothingToSyncTo(uint8_t section, Clip* clip) {
	playbackHandler.endPlayback();
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
	// Restart playback.
	// If just one Clip...
	if (clip) {
		clip->activeIfNoSolo = true;
		currentSong->assertActiveness(modelStack->addTimelineCounter(clip));
	}
	else // Or, if a whole section...
	{
		for (int c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
			Clip* thisClip = currentSong->live.clips.session_clips[c];
			if (thisClip->section() == section && thisClip->launchStyle() != LaunchStyle::FILL) {
				thisClip->activeIfNoSolo = true;
				currentSong->assertActiveness(modelStack->addTimelineCounter(thisClip)); // Very inefficient
			}
		}
	}
	playbackHandler.setupPlaybackUsingInternalClock(); // We're restarting playback, but it was already happening, so no
	                                                   // need for PGMs
}

// This can only be called if the Deluge is currently playing
void Session::userWantsToArmClipsToStartOrSolo(uint8_t section, Clip* clip, bool stopAllOtherClips, bool forceLateStart,
                                               bool allowLateStart, int32_t newNumRepeatsTilLaunch,
                                               bool allowSubdividedQuantization, ArmState armState) {
	armClipsToStartOrSoloOn<false>(section, clip, stopAllOtherClips, forceLateStart, allowLateStart,
	                               newNumRepeatsTilLaunch, allowSubdividedQuantization, armState);
}

template <bool kRendered>
void Session::armClipsToStartOrSoloOn(uint8_t section, Clip* clip, bool stopAllOtherClips, bool forceLateStart,
                                      bool allowLateStart, int32_t newNumRepeatsTilLaunch,
                                      bool allowSubdividedQuantization, ArmState armState) {
	// The render arms only sections (the next one, as a section's repeats run out): it has no clip
	if constexpr (kRendered) {
		clip = nullptr;
	}

	// Find longest starting Clip length, and what Clip we're waiting on
	uint32_t longestStartingClipLength;
	Clip* waitForClip;

	// ... if launching just a Clip
	if (!kRendered && clip) {

		// Now (Nov 2020), we're going to call getLongestActiveClipWithMultipleOrFactorLength() for all launching of a
		// Clip (not a section). It seems that for the past several years(?) this was broken and would always just wait
		// for the longest Clip.
		waitForClip = currentSong->getLongestActiveClipWithMultipleOrFactorLength(
		    clip->loopLength()); // Allow it to return our same Clip if it wants - and if it's active, which could be
			                     // what we want in the case of arming-to-solo if Clip already active

		if (clip->launchStyle() == LaunchStyle::FILL) {
			longestStartingClipLength = waitForClip->loopLength();
		}
		else {
			longestStartingClipLength = clip->loopLength();
		}
	}

	// ... or if launching a whole section
	else {

		// We don't want to call getLongestActiveClipWithMultipleOrFactorLength(), because when launching a new section,
		// the length of any of the new Clips being launched is irrelevant, cos they won't be playing at the same time
		// as any previously playing ones (normally). Also, this is how it seems to have worked for several years(?)
		// until the bugfix above, and I wouldn't want the behaviour changing on any users.
		waitForClip = currentSong->getLongestClip(false, true);
		longestStartingClipLength = 0;
		for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
			Clip* thisClip = currentSong->live.clips.session_clips[c];

			if (thisClip->section() == section && thisClip->launchStyle() != LaunchStyle::FILL
			    && thisClip->loopLength() > longestStartingClipLength) {
				longestStartingClipLength = thisClip->loopLength();
			}
		}

		// If section was empty, use longest clip waitForClip length instead
		if (longestStartingClipLength == 0) {
			longestStartingClipLength = waitForClip->loopLength();
		}
	}

	uint32_t quantization;
	uint32_t currentPosWithinQuantization;
	LaunchStatus launchStatus = investigateSyncedLaunch(waitForClip, &currentPosWithinQuantization, &quantization,
	                                                    longestStartingClipLength, allowSubdividedQuantization);
	const int64_t posReadAtTick = launchReadAtTick_;
	deluge::playback::injectRenderAt(deluge::playback::InjectAt::LaunchBeforeMove);

	// If nothing to sync to, which means no other Clips playing...
	if (launchStatus == LaunchStatus::NOTHING_TO_SYNC_TO) {
		// Restarting playback is the interaction tier's: the render posts it, to run before that tier's next job
		if constexpr (kRendered) {
			deluge::playback::sectionRestartWantedRendered(section, newNumRepeatsTilLaunch);
		}
		else {
			armClipsWithNothingToSyncTo(section, clip);
		}
	}

	// This case, too, can only actually happen if no Clips are playing
	else if (launchStatus == LaunchStatus::LAUNCH_ALONG_WITH_EXISTING_LAUNCHING) {
		armClipsAlongWithExistingLaunching(armState, section, clip);
	}

	else { // LaunchStatus::LAUNCH_USING_QUANTIZATION
		armWithQuantizationOn<kRendered>(currentPosWithinQuantization, quantization, section, stopAllOtherClips, clip,
		                                 forceLateStart, allowLateStart, newNumRepeatsTilLaunch, armState,
		                                 posReadAtTick);

		if (!kRendered && clip) {
			scheduleFillClip(clip);
		}
		else {
			scheduleFillClips(section);
		}
	}
}

LaunchStatus Session::investigateSyncedLaunch(Clip* waitForClip, uint32_t* currentPosWithinQuantization,
                                              uint32_t* quantization, uint32_t longestStartingClipLength,
                                              bool allowSubdividedQuantization) {
	// What the clips have reached and the tick count it was read at, together: a launch is timed from that count
	deluge::playback::MoveSection section{"Session::investigateSyncedLaunch"};
	launchReadAtTick_ = playbackHandler.getActualSwungTickCount();

	// If no Clips are playing...
	if (!waitForClip) {

		// See if any other Clips are armed. We can start at the same time as them
		if (launchEventAtSwungTickCount) {
			return LaunchStatus::LAUNCH_ALONG_WITH_EXISTING_LAUNCHING;

			// Otherwise...
		}
		else {

			// If a clock is coming in or out, or metronome is on, use that to work out the loop point
			if (playbackHandler.isExternalClockActive() || playbackHandler.midiOutClockEnabled
			    || playbackHandler.metronomeOn
			    || cvEngine.gateChannels[WHICH_GATE_OUTPUT_IS_CLOCK].mode == GateType::SPECIAL
			    || playbackHandler.recording == RecordingMode::ARRANGEMENT) {

				uint32_t oneBar = currentSong->getBarLength();

				// If using internal clock (meaning metronome or clock output is on), just quantize to one bar. This is
				// potentially imperfect.
				if (playbackHandler.isInternalClockActive()) {
					*quantization = oneBar;
				}

				// Otherwise, quantize to: the sync scale, magnified up to be at least 3 beats long
				else {

					// Work out the length of 3 beats, given the length of 1 bar. Or if 1 bar is already too short, just
					// use that, to avoid bugs
					uint32_t threeBeats;
					if (oneBar >= 2) {
						threeBeats = (oneBar * 3) >> 2;
					}
					else {
						threeBeats = oneBar;
					}

					*quantization = currentSong->getInputTickScale();
					while (*quantization < threeBeats) {
						*quantization <<= 1;
					}
				}

				*currentPosWithinQuantization = playbackHandler.getActualSwungTickCount();
				return LaunchStatus::LAUNCH_USING_QUANTIZATION;
			}

			// Or if using internal clock with no metronome or clock incoming or outgoing, then easy - we can really
			// just restart playback
			else {
				return LaunchStatus::NOTHING_TO_SYNC_TO;
			}
		}
	}

	// Or, the more normal case where some Clips were already playing
	else {

		// Quantize the launch to the length of the already-playing long Clip, or if the new Clip / section fits into it
		// a whole number of times, use that length
		if (allowSubdividedQuantization && longestStartingClipLength < waitForClip->loopLength()
		    && ((uint32_t)waitForClip->loopLength() % longestStartingClipLength) == 0) {
			*quantization = longestStartingClipLength;
		}
		else {
			*quantization = waitForClip->loopLength();
		}

		*currentPosWithinQuantization =
		    waitForClip->getClipToRecordTo()->getActualCurrentPosAsIfPlayingInForwardDirection();
		return LaunchStatus::LAUNCH_USING_QUANTIZATION;
	}
}

// Returns whether we are now armed. If not, it means it's just done the swap already in this function
bool Session::armForSongSwap() {
	playback_log::debug("Session::armForSongSwap()"_f);

	Clip* waitForClip = currentSong->getLongestClip(false, true);

	uint32_t quantization;
	uint32_t currentPosWithinQuantization;
	LaunchStatus launchStatus =
	    investigateSyncedLaunch(waitForClip, &currentPosWithinQuantization, &quantization, 0xFFFFFFFF, false);

	// If nothing to sync to, just do the swap right now
	if (launchStatus == LaunchStatus::NOTHING_TO_SYNC_TO) {
		playbackHandler.doSongSwap();
		playbackHandler.endPlayback();
		playbackHandler.setupPlaybackUsingInternalClock(); // No need to send PGMs - they're sent in doSongSwap().
		return false;
	}

	else if (launchStatus == LaunchStatus::LAUNCH_USING_QUANTIZATION) {
		int32_t pos = currentPosWithinQuantization % quantization;
		int32_t ticksTilSwap = quantization - pos;
		scheduleLaunchTiming(launchReadAtTick_ + ticksTilSwap, 1, quantization);
		playback_log::debug("ticksTilSwap:  {}"_f, ticksTilSwap);
	}
	else if (launchStatus == LaunchStatus::LAUNCH_ALONG_WITH_EXISTING_LAUNCHING) {
		// Nothing to do!
	}

	return true;
}

// Returns whether we are now armed. If not, it means it's just done the swap already in this function
bool Session::armForSwitchToArrangement() {

	Clip* waitForClip = currentSong->getLongestClip(false, true);

	uint32_t quantization;
	uint32_t currentPosWithinQuantization;
	LaunchStatus launchStatus =
	    investigateSyncedLaunch(waitForClip, &currentPosWithinQuantization, &quantization, 2147483647, false);

	if (launchStatus == LaunchStatus::NOTHING_TO_SYNC_TO) {
		playbackHandler.switchToArrangement();
		return false;
	}

	else if (launchStatus == LaunchStatus::LAUNCH_USING_QUANTIZATION) {
		int32_t pos = currentPosWithinQuantization % quantization;
		int32_t ticksTilSwap = quantization - pos;
		scheduleLaunchTiming(launchReadAtTick_ + ticksTilSwap, 1, quantization);
		switchToArrangementAtLaunchEvent = true;
	}
	else if (launchStatus == LaunchStatus::LAUNCH_ALONG_WITH_EXISTING_LAUNCHING) {
		switchToArrangementAtLaunchEvent = true;
	}

	return true;
}

void Session::armClipsToStartOrSoloWithQuantization(uint32_t pos, uint32_t quantization, uint8_t section,
                                                    bool stopAllOtherClips, Clip* clip, bool forceLateStart,
                                                    bool allowLateStart, int32_t newNumRepeatsTilLaunch,
                                                    ArmState armState, int64_t posReadAtTick) {
	armWithQuantizationOn<false>(pos, quantization, section, stopAllOtherClips, clip, forceLateStart, allowLateStart,
	                             newNumRepeatsTilLaunch, armState, posReadAtTick);
}

template <bool kRendered>
void Session::armWithQuantizationOn(uint32_t pos, uint32_t quantization, uint8_t section, bool stopAllOtherClips,
                                    Clip* clip, bool forceLateStart, bool allowLateStart,
                                    int32_t newNumRepeatsTilLaunch, ArmState armState, int64_t posReadAtTick) {

	// We want to allow the launch point to be a point "within" the longest Clip, at multiple lengths of our shortest
	// launching Clip
	pos = pos % quantization;

	bool doLateStart = forceLateStart;

	// If we were doing this just for one Clip (so a late-start might be allowed too)... The render's form arms only
	// sections, so the late start (and the launch scheduling it may cancel) is compiled out of it.
	if (clip) {
		if constexpr (!kRendered) {
			if (clip->launchStyle() == LaunchStyle::DEFAULT || !doLateStart) {
				if (!doLateStart && allowLateStart) { // Reminder - late start is never allowed for sections - just cos
				                                      // it's not that useful, and tricky to implement

					// See if that given point was only just reached a few milliseconds ago - in which case we'll do a
					// "late start"
					uint32_t timeAgo = pos * playbackHandler.getTimePerInternalTick(); // Accurate enough
					doLateStart = (timeAgo < kAmountNoteOnLatenessAllowed);
				}

				armClipToStartOrSoloUsingQuantization(clip, doLateStart, pos, armState, true, posReadAtTick);
			}
		}
	}

	// Or, if we were doing it for a whole section - which means that we know armState == ArmState::ON_NORMAL, and no
	// late-start
	else {
		deluge::fast_set<Output*> outputsWeHavePickedAClipFor;
		deluge::fast_set<Output*> outputsTakenBySectionLaunch;

		// Look ahead before the main arming pass so active audio clips can stay unarmed if this section launch will
		// replace them on the same output. That matches manual clip launch, where doLaunch() stops the old clip when
		// the incoming clip takes the output.
		for (int32_t c = std::ssize(currentSong->live.clips.session_clips) - 1; c >= 0; c--) {
			Clip* sectionClip = currentSong->live.clips.session_clips[c];

			// Clips outside the launched section are not incoming clips for this section launch.
			if (sectionClip->section() != section) {
				continue;
			}

			// Fill clips are skipped by normal section launch, so they cannot take an output here.
			if (sectionClip->launchStyle() == LaunchStyle::FILL) {
				continue;
			}

			// doLaunch() only records inactive armed clips as taking an output; already-active clips keep playing.
			if (currentSong->isClipActive(sectionClip)) {
				continue;
			}

			// doLaunch() also excludes pending overdubs that clone the output from its output-takeover list.
			if (sectionClip->isPendingOverdub && sectionClip->willCloneOutputForOverdub()) {
				continue;
			}

			outputsTakenBySectionLaunch.insert(sectionClip->output);
		}

		// Ok, we're going to do a big complex thing where we traverse just once (or occasionally twice) through all
		// sessionClips. Reverse order so behaviour of this new code is the same as the old code
		for (int32_t c = std::ssize(currentSong->live.clips.session_clips) - 1; c >= 0; c--) {
			Clip* thisClip = currentSong->live.clips.session_clips[c];

			if (thisClip->launchStyle() == LaunchStyle::FILL) {
				continue;
			}

			// If thisClip is in the section we're wanting to arm...
			if (thisClip->section() == section) {
				// Because we're arming a section, we know there's no soloing Clips, so that's easy.
				Output* output = thisClip->output;

				bool alreadyPickedAClip = !outputsWeHavePickedAClipFor.insert(output).second;

				// If we've already picked a Clip for this same Output...
				if (alreadyPickedAClip) {

					if (!output->nextClipFoundShouldGetArmed) {
						if (thisClip->activeIfNoSolo) {
							output->nextClipFoundShouldGetArmed = true;
						}
						goto weWantThisClipInactive;
					}
					else {

						// We're gonna make this Clip active, but we may have already tried to make a previous
						// one on this Output active, so go back through all previous ones and deactivate / disarm them
						for (int32_t d = std::ssize(currentSong->live.clips.session_clips) - 1; d > c; d--) {
							Clip* thatClip = currentSong->live.clips.session_clips[d];
							if (thatClip->output == output) {
								thatClip->setArmState(thatClip->activeIfNoSolo
								                          ? getSectionLaunchStopArmStateForActiveClip(
								                                thatClip, outputsTakenBySectionLaunch)
														  : ArmState::OFF);
							}
						}

						output->nextClipFoundShouldGetArmed = false;
						goto wantActive;
					}
				}

				// Or if haven't yet picked a Clip for this Output...
				else {
wantActive:
					// If it's already active (less common)...
					if (thisClip->activeIfNoSolo) {
						// If it's armed to stop, cancel that
						if (thisClip->armState != ArmState::OFF && thisClip->launchStyle() != LaunchStyle::ONCE) {
							thisClip->setArmState(ArmState::OFF);
						}
						output->nextClipFoundShouldGetArmed = true;
					}

					// Or if it's inactive (the most normal case), we want to arm it to launch.
					else {
						thisClip->setArmState(armState);
						output->nextClipFoundShouldGetArmed = false;
					}
				}
			}

			// Or if thisClip is in a different section, and if we're going to stop all such Clips...
			else {

				// If we definitely want to stop it because of its section...
				if (stopAllOtherClips) {

weWantThisClipInactive:
					// Clip is launched exclusively
					if (currentSong->project.arrangement.sections[thisClip->section()].num_repetitions
					    == LAUNCH_EXCLUSIVE) {
						if (thisClip->activeIfNoSolo) {
							thisClip->setArmState(ArmState::OFF);
						}
					}

					// If it's active, arm it to stop
					else if (thisClip->activeIfNoSolo) {
						thisClip->setArmState(
						    getSectionLaunchStopArmStateForActiveClip(thisClip, outputsTakenBySectionLaunch));
					}

					// Or if it's already inactive...
					else {
						// If it's armed to start, cancel that
						if (thisClip->armState != ArmState::OFF) {
							thisClip->setArmState(ArmState::OFF);
						}
					}
				}

				// Or, if we don't want to stop it because of its section, we'll need to make sure that it just doesn't
				// share an Output with one of the clips which is gonna get launched, in our new section. Unfortunately,
				// we haven't seen all of those yet, so we'll have to come through and do this in a separate, second
				// traversal - see next comment below
			}
		}

		// Ok, and as mentioned in the big comment directly above, if we're not doing a stopAllOtherClips, only now are
		// we in a position to know which of those other Clips we still will need to stop because of their Output
		if (!stopAllOtherClips) {

			for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
				Clip* thisClip = currentSong->live.clips.session_clips[c];

				// Ok, so if it's from another section (only those, because we've already dealt with the ones in our
				// section)...
				if (thisClip->section() != section) {

					// And if it's currently active...
					if (thisClip->activeIfNoSolo) {

						// If we've already picked a Clip for this same Output, we definitely don't want this one
						// remaining active, so arm it to stop
						if (outputsWeHavePickedAClipFor.contains(thisClip->output)) {
							thisClip->setArmState(
							    getSectionLaunchStopArmStateForActiveClip(thisClip, outputsTakenBySectionLaunch));
						}
					}
				}
			}
		}
	}

	if (!doLateStart) {
		uint32_t ticksTilStart = quantization - pos;
		// From when pos was read: the arming above may have taken ticks
		int64_t launchTime =
		    ((posReadAtTick != kPosNotStamped) ? posReadAtTick : playbackHandler.getActualSwungTickCount())
		    + ticksTilStart;

		scheduleLaunchTiming(launchTime, newNumRepeatsTilLaunch, quantization);
	}
}

// (I'm fairly sure) this shouldn't be / isn't called if the Clip is soloing
void Session::armClipToStartOrSoloUsingQuantization(Clip* thisClip, bool doLateStart, uint32_t pos, ArmState armState,
                                                    bool mustUnarmOtherClipsWithSameOutput, int64_t posReadAtTick) {

	// Arm to start, to begin at the next launch
	if (!doLateStart) {
		if (armState == ArmState::ON_TO_SOLO) {
			armClipLowLevel(thisClip, ArmState::ON_TO_SOLO);
		}
		else {
			armClipLowLevel(thisClip, ArmState::ON_NORMAL, mustUnarmOtherClipsWithSameOutput);
		}
		return;
	}

	// Or enact the change now: a late start. The clip is moved to where the playhead has reached, so the render must
	// not tick between reading that and the move.
	std::optional<int32_t> instancePos;
	{
		deluge::playback::MoveSection section{"Session::lateStart"};

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, thisClip);

		// The ticks the render has counted since the launch position was read
		// (none if the render's count started again since, at a count-in's end or a song swap)
		if (posReadAtTick != kPosNotStamped) {
			const int64_t ticksSince = playbackHandler.getActualSwungTickCount() - posReadAtTick;
			if (ticksSince > 0) {
				pos += static_cast<uint32_t>(ticksSince);
			}
		}

		bool move = true;

		// Start soloing
		if (armState == ArmState::ON_TO_SOLO) {
			// If that was already armed, un-arm it
			if (thisClip->armState != ArmState::OFF) {
				thisClip->setArmState(ArmState::OFF);
				launchSchedulingMightNeedCancelling();
			}

			// currentSong->deactivateAnyArrangementOnlyClips(); // In case any left playing after switch from
			// arrangement

			bool wasAlreadyActive = currentSong->isClipActive(thisClip);

			soloClipRightNow(modelStack);

			move = !wasAlreadyActive;
		}

		// Start regular play
		else {
			if (thisClip->armState != ArmState::OFF
			    && thisClip->launchStyle() == LaunchStyle::DEFAULT) { // In case also already armed
				thisClip->setArmState(ArmState::OFF);
				launchSchedulingMightNeedCancelling();
			}

			thisClip->activeIfNoSolo = true;

			// Must call this before setPos, because that does stuff with ParamManagers
			currentSong->assertActiveness(modelStack, playbackHandler.getActualArrangementRecordPos() - pos);
		}

		if (move) {
			// pos is a "live" pos, so we have to subtract swungTicksSkipped before setting the Clip's
			// lastProcessedPos, because it's soon going to be jumped forward by that many ticks
			int32_t modifiedStartPos = (int32_t)pos - playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick();
			thisClip->setPos(modelStack, modifiedStartPos);

			thisClip->resumePlayback(modelStack);

			// If recording session to arranger, do that (once the render runs again: its instance is allocated)
			if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
				instancePos = playbackHandler.getActualArrangementRecordPos() - pos;
			}
		}
	}

	if (instancePos) {
		thisClip->beginInstance(currentSong, *instancePos);
	}
}

/**
 * scheduleFillClip - schedules a fill clip. It must reach its endpoint
 *                    at the next launch event, ie right aligned to the
 *                    usual song mode loop. If there is less time until
 *                    then than the clip is long, start right now mid way
 *                    through. Otherwise schedule for the correct time.
 *
 * @param clip - the clip to launch.
 *
 */
void Session::scheduleFillClip(Clip* clip) {

	if (clip->launchStyle() != LaunchStyle::FILL || launchEventAtSwungTickCount <= 0) {
		return;
	}

	int64_t fillStartTime = launchEventAtSwungTickCount - clip->getMaxLength()
	                        + (numRepeatsTilLaunch - 1) * currentArmedLaunchLengthForOneRepeat;
	std::optional<int32_t> instancePos;
	// Work out if a 'launchEvent' is already scheduled,
	// and if closer than the fill clip length, do immediate launch */
	// if (launchEventAtSwungTickCount < playbackHandler.getActualSwungTickCount() + clip->getMaxLength()) {
	if (fillStartTime >= playbackHandler.getActualSwungTickCount()) {
		scheduleFillEvent(clip, fillStartTime);
		armClipLowLevel(clip, ArmState::ON_NORMAL, false);
		return;
	}
	{
		// Where the playhead has reached and the fill's move there, with the render held off between them
		deluge::playback::MoveSection section{"Session::scheduleFillClip"};
		if (clip->output->getActiveClip()) {
			if (clip->output->getActiveClip()->launchStyle() == LaunchStyle::FILL) {
				/* A fill clip is already here, steal the output */
			}
			else {
				/* Something else is on this output and is not a fill, leave it alone.*/
				return;
			}
		}

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);
		uint32_t pos;
		pos = clip->getMaxLength() - (launchEventAtSwungTickCount - playbackHandler.getActualSwungTickCount());

		if (clip->armState != ArmState::OFF) { // In case also already armed
			clip->setArmState(ArmState::OFF);
		}

		clip->activeIfNoSolo = true;

		// Must call this before setPos, because that does stuff with ParamManagers
		currentSong->assertActiveness(modelStack, playbackHandler.getActualArrangementRecordPos() - pos);

		// pos is a "live" pos, so we have to subtract swungTicksSkipped before setting the Clip's
		// lastProcessedPos, because it's soon going to be jumped forward by that many ticks
		int32_t modifiedStartPos = (int32_t)pos - playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick();
		clip->setPos(modelStack, modifiedStartPos);

		clip->resumePlayback(modelStack);

		// If recording session to arranger, do that (once the render runs again: its instance is allocated)
		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			instancePos = playbackHandler.getActualArrangementRecordPos() - pos;
		}

		/* Arm to stop once started */
		clip->setArmState(ArmState::ON_NORMAL);
	}
	if (instancePos) {
		clip->beginInstance(currentSong, *instancePos);
	}
}

/**
 * scheduleFillClips - schedules all fill clips in a section. If
 *                     a non-fill clip is already playing on the same output
 *                     that we want to use, we prevent the fill from starting.
 *
 * @param section - the section number to launch fill clips for.
 *
 */
void Session::scheduleFillClips(uint8_t section) {
	for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
		Clip* thisClip = currentSong->live.clips.session_clips[c];

		// If thisClip is in the section we're wanting to arm...
		if (thisClip->section() == section && thisClip->launchStyle() == LaunchStyle::FILL) {

			Output* output = thisClip->output;
			if (output->getActiveClip() && output->getActiveClip()->launchStyle() != LaunchStyle::FILL) {
				/* Some non-fill already has this output. We can't steal it.*/
				continue;
			}
			scheduleFillClip(thisClip);
		}
	}
}

void Session::cancelAllArming() {
	for (int32_t l = 0; l < std::ssize(currentSong->live.clips.session_clips); l++) {
		Clip* clip = currentSong->live.clips.session_clips[l];
		clip->cancelAnyArming();
	}
}

void Session::armClipLowLevel(Clip* clipToArm, ArmState armState, bool mustUnarmOtherClipsWithSameOutput) {

	clipToArm->setArmState(armState);

	// Unarm any armed Clips with same Output, if we're doing that
	if (mustUnarmOtherClipsWithSameOutput) {
		// All session Clips
		for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
			Clip* clip = currentSong->live.clips.session_clips[c];

			if (clip != clipToArm && !clip->soloingInSessionMode && !clip->activeIfNoSolo
			    && clip->armState != ArmState::OFF && clip->output == clipToArm->output) {
				clip->setArmState(ArmState::OFF);
			}
		}
	}
}

int32_t Session::userWantsToArmNextSection(int32_t numRepetitions) {
	return userWantsToArmNextSectionOn<false>(numRepetitions);
}

int32_t Session::userWantsToArmNextSectionRendered(int32_t numRepetitions) {
	return userWantsToArmNextSectionOn<true>(numRepetitions);
}

template <bool kRendered>
int32_t Session::userWantsToArmNextSectionOn(int32_t numRepetitions) {
	int32_t currentSection = getCurrentSection();
	if (currentSection < SECTION_OUT_OF_RANGE) {
		if (numRepetitions <= -1) {
			numRepetitions = currentSong->project.arrangement.sections[currentSection].num_repetitions;
		}

		if (numRepetitions >= 1) {
			armNextSectionOn<kRendered>(currentSection, numRepetitions);
			armingChanged();
		}
	}
	return currentSection;
}

// Only returns result if all Clips in section are playing, and no others
// Exactly what the return values of 255 and 254 mean has been lost, but they're treated as interchangeable by the
// function that calls this anyway
int32_t Session::getCurrentSection() {

	if (currentSong->getAnyClipsSoloing()) {
		return REALLY_OUT_OF_RANGE;
	}

	int32_t section = REALLY_OUT_OF_RANGE;

	bool anyUnlaunchedLoopablesInSection[kMaxNumSections];
	memset(anyUnlaunchedLoopablesInSection, 0, sizeof(anyUnlaunchedLoopablesInSection));

	for (int32_t l = 0; l < std::ssize(currentSong->live.clips.session_clips); l++) {
		Clip* clip = currentSong->live.clips.session_clips[l];

		// section indexes both sections[] and anyUnlaunchedLoopablesInSection[] below. Loading clamps it, so this
		// shouldn't happen - but if it does, skip the Clip rather than read or write out of bounds
		if (clip->section() >= kMaxNumSections) {
			if (ALPHA_OR_BETA_VERSION) {
				deluge::contract::fail("E243"_f);
			}
			continue;
		}

		// Launch exclusively section
		if (currentSong->project.arrangement.sections[clip->section()].num_repetitions == LAUNCH_EXCLUSIVE) {
			continue;
		}

		if (clip->activeIfNoSolo) {
			if (section == REALLY_OUT_OF_RANGE) {
				section = clip->section();
			}
			else if (section != clip->section()) {
				return SECTION_OUT_OF_RANGE;
			}
		}
		else {
			anyUnlaunchedLoopablesInSection[clip->section()] = true;
		}
	}

	// No active Clips - section is still REALLY_OUT_OF_RANGE, which isn't a valid index
	if (section == REALLY_OUT_OF_RANGE) {
		return REALLY_OUT_OF_RANGE;
	}

	if (anyUnlaunchedLoopablesInSection[section]) {
		return REALLY_OUT_OF_RANGE;
	}
	return section;
}

bool Session::areAnyClipsArmed() {
	for (int32_t l = 0; l < std::ssize(currentSong->live.clips.session_clips); l++) {
		Clip* clip = currentSong->live.clips.session_clips[l];

		if (clip->armState != ArmState::OFF) {
			return true;
		}
	}

	return false;
}

// This is a little bit un-ideal, but after an undo or redo, this will be called, and it will tell every active Clip
// to potentially expect a note or automation event - and to re-get all current automation values.
// I wish we could easily just do this to the Clips that need it, but we don't store an easy list of just the Clips
// affected by each Action. This is only to be called if playbackHandler.isEitherClockActive().
void Session::reversionDone() {
	if (!currentSong) {
		return;
	}
	deluge::playback::MoveSection section{"Session::reversionDone"};
	for (Clip* clip : AllClips::everywhere(currentSong)) {
		if (currentSong->isClipActive(clip)) {
			alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
			    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);

			clip->reGetParameterAutomation(modelStackWithTimelineCounter);
			clip->expectEvent();
		}
	}
}

// PlaybackMode implementation -----------------------------------------------------------------------

void Session::setupPlayback() {

	currentSong->setParamsInAutomationMode(playbackHandler.recording == RecordingMode::ARRANGEMENT);

	lastSectionArmed = REALLY_OUT_OF_RANGE;
}

// Returns whether to do an instant song swap
bool Session::endPlayback() {
	return endPlaybackOn<false>();
}

bool Session::endPlaybackRendered() {
	return endPlaybackOn<true>();
}

template <bool kRendered>
bool Session::endPlaybackOn() {
	lastSectionArmed = REALLY_OUT_OF_RANGE;

	bool anyClipsRemoved;
	if constexpr (kRendered) {
		anyClipsRemoved = currentSong->deletePendingOverdubsRendered();
	}
	else {
		anyClipsRemoved = currentSong->deletePendingOverdubs();
	}

	for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
		Clip* clip = currentSong->live.clips.session_clips[c];

		clip->cancelAnyArming();
		if (currentSong->isClipActive(clip)) {
			clip->expectNoFurtherTicks(currentSong);
		}
	}

	currentSong->deactivateAnyArrangementOnlyClips(); // In case any still playing after switch from arrangement

	// If we were waiting for a launch event, we've now stopped so will never reach that point in time, so we'd better
	// swap right now.
	if (launchEventAtSwungTickCount || songLoader.arm_state() == deluge::base::notify::ArmState::Unarmed) {
		cancelAllLaunchScheduling();

		// A song still being loaded is not swapped in: the loader swaps it in itself once it is complete.
		if (preLoadedSongIsComplete.load(std::memory_order_acquire) && preLoadedSong != nullptr) {
			return true;
		}
		else {
			armingChanged();
		}
	}

	// If pending overdubs deleted...
	if (anyClipsRemoved) {

		// Re-render
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);

		// And exit RECORD mode, as indicated on LED
		if (playbackHandler.recording == RecordingMode::NORMAL) {
			playbackHandler.recording = RecordingMode::OFF;
			// I guess we're gonna update the LED states sometime soon...
		}
	}
	return false; // No song swap
}

bool Session::wantsToDoTempolessRecord(int32_t newPos) {

	bool mightDoTempolessRecord =
	    (!newPos && playbackHandler.recording == RecordingMode::NORMAL && !playbackHandler.metronomeOn);
	if (!mightDoTempolessRecord) {
		return false;
	}

	bool anyActiveClips = false;

	for (int32_t c = std::ssize(currentSong->live.clips.session_clips) - 1; c >= 0; c--) {
		Clip* clip = currentSong->live.clips.session_clips[c];

		if (currentSong->isClipActive(clip)) {
			anyActiveClips = true;

			if (clip->type != ClipType::AUDIO) {
				return false; // Cos there's a non-audio clip playing or recording
			}

			if (!clip->wantsToBeginLinearRecording(currentSong)) {
				return false;
			}

			// A looper clip that already has audio overdubs in place, so it should keep its loop length rather than
			// have a new tempo derived from the overdub
			if (((AudioClip*)clip)->sampleHolder.audioFile) {
				return false;
			}
		}
	}

	if (!anyActiveClips) {
		return false;
	}

	return true;
}

void Session::resetPlayPos(int32_t newPos, bool doingComplete, int32_t buttonPressLatency) {
	{
		deluge::playback::MoveSection section{"Session::moveToPos"};
		moveToPos(newPos, doingComplete);
	}
	deluge::playback::injectRenderAt(deluge::playback::InjectAt::AfterMove);
	afterMoveToPos<false>(newPos, doingComplete, buttonPressLatency);
}

void Session::resetPlayPosRendered(int32_t newPos, bool doingComplete, int32_t buttonPressLatency) {
	{
		deluge::playback::MoveSection section{"Session::moveToPos"};
		moveToPos(newPos, doingComplete);
	}
	deluge::playback::injectRenderAt(deluge::playback::InjectAt::AfterMove);
	afterMoveToPos<true>(newPos, doingComplete, buttonPressLatency);
}

void Session::moveToPos(int32_t newPos, bool doingComplete) {
	AudioEngine::bypassCulling = true;

	// In case any still playing after switch from arrangement. Remember,
	// this function will be called on playback begin, song swap, and more
	currentSong->deactivateAnyArrangementOnlyClips();

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    currentSong->setupModelStackWithSongAsTimelineCounter(modelStack);

		currentSong->paramManager.setPlayPos(arrangement.playbackStartedAtPos, modelStackWithThreeMainThings, false);
	}

	for (int32_t c = std::ssize(currentSong->live.clips.session_clips) - 1; c >= 0; c--) {
		Clip* clip = currentSong->live.clips.session_clips[c];

		// Sometimes, after finishing a tempoless record, a new pending overdub will have been created, and we need to
		// act on it here
		if (clip->isPendingOverdub && !deluge::channel::dropped(*clip)) {
			clip->activeIfNoSolo = true;
			clip->setArmState(ArmState::OFF);
			goto yeahNahItsOn;
		}

		// If Clip active, or if it's a pending overdub, which means we wanna make it active...
		if (currentSong->isClipActive(clip)) {

yeahNahItsOn:
			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

			clip->setPos(modelStackWithTimelineCounter, newPos, true);

			if (doingComplete) {
				// If starting after 0, must do the "resume" function, to get samples playing from right point, etc
				if (newPos) {
					clip->resumePlayback(modelStackWithTimelineCounter);
				}
				// Otherwise the clip may begin linear recording, which may give it a new output: that output's active
				// clip is set once it has had the chance (afterMoveToPos()).
				else {
					continue;
				}
			}

			// Rohan: Not quite sure why we needed to set this here?
			clip->output->setActiveClip(modelStackWithTimelineCounter);
		}
	}
}

template <bool kRendered>
void Session::afterMoveToPos(int32_t newPos, bool doingComplete, int32_t buttonPressLatency) {
	// This may begin a tempoless record - but it doesn't actually know or need to know whether that's the resulting
	// outcome
	if (!doingComplete) {
		return;
	}

	int32_t distanceTilLaunchEvent = 0;

	// Starting at 0 (so not doing a count-in), each playing clip may begin linear recording
	if (!newPos) {
		for (int32_t c = std::ssize(currentSong->live.clips.session_clips) - 1; c >= 0; c--) {
			Clip* clip = currentSong->live.clips.session_clips[c];
			if (!clip->isPendingOverdub && !currentSong->isClipActive(clip)) {
				continue;
			}

			giveClipOpportunityOn<kRendered>(clip, c, buttonPressLatency);

			if (clip->armState == ArmState::ON_NORMAL) { // Rohan: What's this for again? Auto arming of
			                                             // sections? I think not linear recording...
				distanceTilLaunchEvent = std::max(distanceTilLaunchEvent, clip->loopLength());
			}

			deluge::playback::MoveSection section{"Session::afterMoveToPos activeClip"};
			alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStack =
			    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);
			clip->output->setActiveClip(modelStack);
		}
	}

	if (!playbackHandler.isEitherClockActive()) { // If tempoless recording...
		cancelAllArming();
	}

	// If just became armed (audio clip began recording)... The placement of this probably isn't quite ideal...
	else if (distanceTilLaunchEvent) {
		{
			deluge::playback::MoveSection section{"Session::afterMoveToPos launch"};
			scheduleLaunchTiming(playbackHandler.lastSwungTickActioned + distanceTilLaunchEvent, 1,
			                     distanceTilLaunchEvent);
		}
		armingChanged(); // This isn't really ideal. Is here for AudioClips which just armed themselves in setPos()
		                 // call
	}
}

// TODO: I'd like to have it so this doesn't get called on the first tick of playback - now that this function is also
// responsible for doing the incrementing. It works fine because we supply the increment as 0 in that case, but it'd be
// more meaningful this proposed new way...

// Returns whether Song was swapped
bool Session::considerLaunchEvent(int32_t numTicksBeingIncremented) {

	bool swappedSong = false;
	Clip* nextClipWithFillEvent = nullptr;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	// We now increment the currentPos of all Clips before doing any launch event - so that any new Clips which get
	// launched won't then get their pos incremented

	// For each Clip in session and arranger (we include arrangement-only Clips, which might still be left playing after
	// switching from arrangement to session)
	// (and the takes the render made since the last commit, which are in no list yet)
	const auto increment = [&](Clip* clip) {
		if (clip->fillEventAtTickCount > 0) {
			if (!nextClipWithFillEvent || nextClipWithFillEvent->fillEventAtTickCount > clip->fillEventAtTickCount) {
				nextClipWithFillEvent = clip;
			}
		}
		else if (!currentSong->isClipActive(clip)) {
			return;
		}

		if (clip->output->getActiveClip() && clip->output->getActiveClip()->beingRecordedFromClip == clip) {
			clip = clip->output->getActiveClip();
		}

		ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

		clip->incrementPos(modelStackWithTimelineCounter, numTicksBeingIncremented);
	};
	for (ClipArray* clipArray :
	     {&currentSong->live.clips.session_clips, &currentSong->live.clips.arrangement_only_clips}) {
		for (int32_t c = 0; c < std::ssize(*clipArray); c++) {
			increment((*clipArray)[c]);
		}
	}
	for (Clip* clip : deluge::channel::pending_made_clips(*currentSong)) {
		increment(clip);
	}

	bool enforceSettingUpArming = false;

	if (nextClipWithFillEvent && playbackHandler.lastSwungTickActioned >= nextClipWithFillEvent->fillEventAtTickCount) {
		doLaunch(true);
		armingChanged();
		nextClipWithFillEvent->fillEventAtTickCount = 0;
	}

	// If launch event right now
	if (launchEventAtSwungTickCount && playbackHandler.lastSwungTickActioned >= launchEventAtSwungTickCount) {
		numRepeatsTilLaunch--;

		// If no more repeats remain, do the actual launch event now!
		if (numRepeatsTilLaunch <= 0) {

			if (playbackHandler.stopOutputRecordingAtLoopEnd && deluge::recording::isCurrentlyResampling()) {
				deluge::recording::endRecordingSoon();
			}

			// If we're doing a song swap... A launch that was already scheduled when a song load began does not swap
			// in the song still being read: it launches as normal, and the loader arms the swap once the song is
			// complete.
			if (preLoadedSongIsComplete.load(std::memory_order_acquire) && preLoadedSong != nullptr) {
				cancelAllLaunchScheduling();
				lastSectionArmed = REALLY_OUT_OF_RANGE;
				playbackHandler.doSongSwapRendered();
				swappedSong = true;

				// If new song has us in arrangement...
				if (currentPlaybackMode == &arrangement) {
					return swappedSong;
				}

				currentPlaybackMode->resetPlayPosRendered(0); // activeClips have been set up already / PGMs have been
				                                              // sent. Calling this will resync arpeggiators though...
				// If switching to arranger, that'll happen as part of doSongSwap(), above

				enforceSettingUpArming = true;
			}

			// Or if switching to arrangement...
			else if (switchToArrangementAtLaunchEvent) {
				playbackHandler.switchToArrangementRendered();
				return swappedSong;
			}

			// Or if Clips launching...
			else {

				// NOTE: we do NOT want to set playbackHandler.swungTicksSkipped to 0 here, cos that'd mess up all the
				// other Clips!

				cancelAllLaunchScheduling();
				doLaunch(false);
				armingChanged();

				// If playback was caused to end as part of that whole process, get out
				if (!playbackHandler.isEitherClockActive()) {
					return swappedSong;
				}
			}
		}

		// Or if repeats do remain, just go onto the next one
		else {

			launchEventAtSwungTickCount = playbackHandler.lastSwungTickActioned + currentArmedLaunchLengthForOneRepeat;
			deluge::playback::launchRepeatCountedRendered();
		}
	}

	// If this is the first tick, we have to do some stuff to arm the first song-section change
	if (playbackHandler.lastSwungTickActioned == 0 || enforceSettingUpArming) {
		int32_t currentSection = userWantsToArmNextSectionRendered();

		if (currentSection < SECTION_OUT_OF_RANGE && currentSong->areAllClipsInSectionPlaying(currentSection)) {
			currentSong->sectionToReturnToAfterSongEnd = currentSection;
		}
		else {
			currentSong->sectionToReturnToAfterSongEnd = REALLY_OUT_OF_RANGE;
		}
	}

	return swappedSong;
}

void Session::doTickForward(int32_t posIncrement) {
	// if we're exporting clip stems in song view (e.g. not arrangement tracks)
	// we want to export up to length of the longest sequence in the clip (clip or note row loop length)
	// when we reach longest loop length, we stop playback and allow recording to continue until silence
	if (stemExport.checkForLoopEnd()) [[unlikely]] {
		// if true, then stem export is running, we've already processed the full sequence,
		// and we've stopped playback
		// return as there is nothing else to process
		return;
	}

	if (launchEventAtSwungTickCount) {
		int32_t ticksTilLaunchEvent = launchEventAtSwungTickCount - playbackHandler.lastSwungTickActioned;

		playbackHandler.swungTicksTilNextEvent = std::min(ticksTilLaunchEvent, playbackHandler.swungTicksTilNextEvent);
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		if (deluge::players::songParamsAutomated(*currentSong)) {
			if (const std::optional<int32_t> next = deluge::players::stepSongParams(*currentSong, posIncrement)) {
				playbackHandler.swungTicksTilNextEvent = std::min(playbackHandler.swungTicksTilNextEvent, *next);
			}
		}
	}

	// Tell all the Clips that it's tick time. Including arrangement-only Clips, which might still be left playing after
	// switching from arrangement to session For each Clip in session and arranger
	ClipArray* clipArray;

	for (uint8_t iPass = 0; iPass < 4; iPass++) {

		if (iPass % 2 == 0) {
			clipArray = &currentSong->live.clips.session_clips;
		}
		else {
			clipArray = &currentSong->live.clips.arrangement_only_clips;
		}

		const auto process = [&](Clip* clip) {
			if (!(clip->output)) {
				// possible while swapping songs and render is called between deallocating the output and its clips
				return;
			}
			if (clip->output->needsEarlyPlayback() == (iPass > 1)) {
				return; // 1st/2nd time through, skip anything but priority clips, which must take effect first
				        // 3rd/4th time through, skip the priority clips already actioned.
			}

			if (clip->fillEventAtTickCount > 0) {
				int32_t ticksTilNextFillEvent = clip->fillEventAtTickCount - playbackHandler.lastSwungTickActioned;
				playbackHandler.swungTicksTilNextEvent =
				    std::min(ticksTilNextFillEvent, playbackHandler.swungTicksTilNextEvent);
			}

			if (!currentSong->isClipActive(clip)) {
				return;
			}

			if (clip->output->getActiveClip() && clip->output->getActiveClip()->beingRecordedFromClip == clip) {
				clip = clip->output->getActiveClip();
			}

			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

			// No need to do the actual incrementing - that's been done for all Clips (except ones which have only just
			// launched), up in considerLaunchEvent()

			// May create new Clip and put it in the ModelStack - we'll check below.
			clip->processCurrentPos(modelStackWithTimelineCounter, posIncrement);

			// NOTE: posIncrement is the number of ticks which we incremented by in considerLaunchEvent(). But for Clips
			// which were only just launched in there, well the won't have been incremented, so it would be more correct
			// if posIncrement were 0 here. But, I don't believe there's any ill-effect from having a posIncrement too
			// big in this case. It's just not super elegant.

			// New Clip may have been returned for AudioClips being recorded from session to arranger
			if (modelStackWithTimelineCounter->getTimelineCounter() != clip) {
				Clip* newClip = (Clip*)modelStackWithTimelineCounter->getTimelineCounter();
				newClip->processCurrentPos(modelStackWithTimelineCounter, 0);
			}
		};
		for (int32_t c = 0; c < std::ssize(*clipArray); c++) {
			process((*clipArray)[c]);
		}
		if (iPass % 2 != 0) {
			for (Clip* clip : deluge::channel::pending_made_clips(*currentSong)) {
				process(clip); // a take the render made since the last commit, in no list yet
			}
		}
	}

	// Do arps too (hmmm, could we want to do this in considerLaunchEvent() instead, just like the incrementing?)
	deluge::model::for_each_output(*currentSong, [&](Output& output) {
		int32_t posForArp;
		if (output.getActiveClip() && currentSong->isClipActive(output.getActiveClip())) {
			posForArp = output.getActiveClip()->lastProcessedPos;
		}
		else {
			posForArp = playbackHandler.lastSwungTickActioned;
		}

		int32_t ticksTilNextArpEvent = output.doTickForwardForArp(modelStack, posForArp);
		playbackHandler.swungTicksTilNextEvent = std::min(ticksTilNextArpEvent, playbackHandler.swungTicksTilNextEvent);
	});

	/*
	for (Instrument* thisInstrument = currentSong->firstInstrument; thisInstrument; thisInstrument =
	thisInstrument->next) { if (thisInstrument->activeClip && isClipActive(thisInstrument->activeClip)) {
	        thisInstrument->activeClip->doTickForward(posIncrement);
	    }
	}
	*/
}

void Session::resyncToSongTicks(Song* song) {

	for (int32_t c = 0; c < std::ssize(song->live.clips.session_clips); c++) {
		Clip* clip = song->live.clips.session_clips[c];

		if (song->isClipActive(clip)) {
			reSyncClipToSongTicks(clip);
		}
	}
}

void Session::unsoloClip(Clip* clip) {
	// The soloed clip's position and every clip restarted from it, with the render held off between them
	deluge::playback::MoveSection section{"Session::unsoloClip"};
	clip->soloingInSessionMode = false;

	currentSong->reassessWhetherAnyClipsSoloing();

	if (!hasPlaybackActive()) {
		return;
	}

	bool anyClipsStillSoloing = currentSong->getAnyClipsSoloing();

	// If any other Clips are still soloing, or this Clip isn't active outside of solo mode, we need to shut that Clip
	// up
	if (anyClipsStillSoloing || !clip->activeIfNoSolo) {
		clip->expectNoFurtherTicks(currentSong);

		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			clip->getClipToRecordTo()->endInstance(playbackHandler.getActualArrangementRecordPos());
		}
	}

	// Re-activate *other* Clips (i.e. not this one) if this was the only soloed Clip
	if (!anyClipsStillSoloing) {

		int32_t modifiedStartPos = (int32_t)clip->lastProcessedPos; // - swungTicksSkipped;
		if (modifiedStartPos < 0) {
			modifiedStartPos += clip->loopLength();
		}

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

		for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
			Clip* thisClip = currentSong->live.clips.session_clips[c];

			if (thisClip != clip && thisClip->activeIfNoSolo) {

				ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(thisClip);

				// Must call this before setPos, because that does stuff with ParamManagers
				currentSong->assertActiveness(modelStackWithTimelineCounter);

				if (hasPlaybackActive()) {
					thisClip->setPos(modelStackWithTimelineCounter,
					                 (uint32_t)modifiedStartPos % (uint32_t)thisClip->loopLength());
					thisClip->resumePlayback(modelStackWithTimelineCounter);
				}
			}
		}
	}
}

void Session::soloClipRightNow(ModelStackWithTimelineCounter* modelStack) {
	Clip* clip = (Clip*)modelStack->getTimelineCounter();

	bool anyOthersAlreadySoloed = modelStack->song->getAnyClipsSoloing();

	modelStack->song->anyClipsSoloing = true;
	clip->soloingInSessionMode = true;

	// If no other Clips were soloed yet
	if (!anyOthersAlreadySoloed) {

		bool cancelledAnyArming = false;

		if (playbackHandler.isEitherClockActive()) {

			// Need to deactivate all other Clips
			// - *and* also cancel any other arming, unless it's arming to become soloed.
			// Non-solo-related arming is not allowed when Clips are soloing.
			for (int32_t c = 0; c < std::ssize(modelStack->song->live.clips.session_clips); c++) {
				Clip* thisClip = modelStack->song->live.clips.session_clips[c];
				if (thisClip != clip) { // Only *other* Clips
					if (thisClip->activeIfNoSolo) {
						thisClip->expectNoFurtherTicks(modelStack->song);

						if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
							thisClip->getClipToRecordTo()->endInstance(playbackHandler.getActualArrangementRecordPos());
						}
					}

					// As noted above, non-solo arming is not allowed now that there will be a Clip soloing.
					if (thisClip->armState == ArmState::ON_NORMAL) {
						thisClip->setArmState(ArmState::OFF);
						cancelledAnyArming = true;
					}
				}
			}
		}

		// If we cancelled any arming, we need to finish that off
		if (cancelledAnyArming) {
			launchSchedulingMightNeedCancelling();
		}

		// Might need to activate this Clip
		if (!clip->activeIfNoSolo) {
			goto doAssertThisClip;
		}
	}

	// Or if other Clips were soloed...
	else {
doAssertThisClip:
		modelStack->song->assertActiveness(modelStack);
		// pos will get set by the caller if necessary
	}
}

bool Session::isOutputAvailable(Output* output) {
	if (!playbackHandler.playbackState || !output->getActiveClip()) {
		return true;
	}

	return !currentSong->doesOutputHaveActiveClipInSession(output);
}

void Session::stopOutputRecordingAtLoopEnd() {
	// If no launch-event currently, plan one
	if (!launchEventAtSwungTickCount) {
		armAllClipsToStop(1);
		lastSectionArmed = SECTION_OUT_OF_RANGE;
		armingChanged();
	}

	playbackHandler.stopOutputRecordingAtLoopEnd = true;
}

int32_t Session::getPosAtWhichClipWillCut(ModelStackWithTimelineCounter const* modelStack) {

	Clip* clip = (Clip*)modelStack->getTimelineCounter();

	// If recording arrangement, pretend it's gonna cut at the end of the current length, cos we're actually going to
	// auto-extend it when we get there, so we don't want any wrapping-around happening
	if (clip->isArrangementOnlyClip() && playbackHandler.recording == RecordingMode::ARRANGEMENT
	    && clip->beingRecordedFromClip) {
		return clip->currentlyPlayingReversed ? 0 : clip->loopLength();
	}

	int32_t cutPos;

	if (willClipContinuePlayingAtEnd(modelStack)) {
		cutPos = clip->currentlyPlayingReversed ? (-2147483648) : 2147483647; // If it's gonna loop, it's not gonna cut
	}

	else {
		int32_t ticksTilLaunchEvent = launchEventAtSwungTickCount - playbackHandler.lastSwungTickActioned;
		if (clip->currentlyPlayingReversed) {
			ticksTilLaunchEvent = -ticksTilLaunchEvent;
		}
		cutPos = clip->lastProcessedPos + ticksTilLaunchEvent;
	}

	// If pingponging, that's actually going to get referred to as a cut.
	if (clip->sequenceDirectionMode == SequenceDirection::PINGPONG) {
		if (clip->currentlyPlayingReversed) {
			if (cutPos < 0) {
				cutPos = clip->lastProcessedPos
				             ? 0
				             : -clip->loopLength(); // Check we're not right at pos 0, as we briefly will be when we
				                                    // pingpong at the right-hand end of the Clip/etc.
			}
		}
		else {
			if (cutPos > clip->loopLength()) {
				cutPos = clip->loopLength();
			}
		}
	}

	return cutPos;
}

bool Session::willClipContinuePlayingAtEnd(ModelStackWithTimelineCounter const* modelStack) {

	Clip* clip = (Clip*)modelStack->getTimelineCounter();

	if (!modelStack->song->isClipActive(clip)) {
		return false; // If Clip not active, just say it won't loop. We need that, cos an AudioClip's Sample may
	}
	// keep playing just after its Clip has stopped, and we don't wanna think it needs to loop

	// Note: this isn't quite perfect - it doesn’t know if Clip will cut out due to another one launching. But the ill
	// effects of this are pretty minor.
	// todo: fix this for LAST iteration
	bool willLoop =
	    !launchEventAtSwungTickCount             // If no launch event scheduled, obviously it'll loop
	    || numRepeatsTilLaunch > 1               // If the launch event is gonna just trigger another repeat, it'll loop
	    || clip->armState != ArmState::ON_NORMAL // If not armed, or armed to solo, it'll loop (except see above)
	    || (clip->soloingInSessionMode
	        && clip->activeIfNoSolo); // We know from the previous test that clip is armed. If it's soloing, that means
	                                  // it's armed to stop soloing. And if it is activeIfNoSolo, that means it'll keep
	                                  // playing, if we assume *all* clips are going to stop soloing (a false positive
	                                  // here doesn't matter too much)

	// Ok, that's most of our tests done. If one of them gave a true, we can get out now.
	if (willLoop) {
		return true;
	}

	// Otherwise, one final test, which needed a bit of pre-logic.
	int32_t ticksTilReachLoopPoint =
	    clip->currentlyPlayingReversed ? clip->lastProcessedPos : (clip->loopLength() - clip->lastProcessedPos);
	return (launchEventAtSwungTickCount - playbackHandler.lastSwungTickActioned
	        > ticksTilReachLoopPoint); // If launch event is after loop-point, it'll loop.
}

// TODO: should this now actually check that it's not pingponging?
bool Session::willClipLoopAtSomePoint(ModelStackWithTimelineCounter const* modelStack) {
	return willClipContinuePlayingAtEnd(modelStack);
}

// The point of this is to re-enable any other Clip with same Output
bool Session::deletingClipWhichCouldBeAbandonedOverdub(Clip* clip) {

	bool shouldBeActiveWhileExistent =
	    clip->activeIfNoSolo; // Yep, this works better (in some complex scenarios I tested) than calling
		                      // isClipActive(), which would take soloing into account

	if (shouldBeActiveWhileExistent && !(playbackHandler.playbackState && currentPlaybackMode == &arrangement)) {
		int32_t newClipIndex;
		Clip* newClip = currentSong->getSessionClipWithOutput(clip->output, -1, clip, &newClipIndex, true);
		if (newClip) {
			toggleClipStatus(newClip, &newClipIndex, true, 0);
		}
	}

	return shouldBeActiveWhileExistent;
}
