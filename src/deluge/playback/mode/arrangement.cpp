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

#include "playback/mode/arrangement.h"
#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/session_root.h"
#include "gui/views/view.h"
#include "hid/led/pad_leds.h"
#include "model/channel/instance_copy.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/clip_edits.h"
#include "model/edits/instance_edits.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/instance_list.h"
#include "model/topology/render_instances.h"
#include "model/topology/track_table.h"
#include "modulation/params/param_manager.h"
#include "playback/mode/session.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "playback/render_requests.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/player_block.h"
#include "processing/recording/foreground_recording.h"
#include "util/functions.h"
#include "util/notify.h"
#include <iterator>
#include <optional>

extern "C" {}

Arrangement arrangement{};

Arrangement::Arrangement() {
}

// Call this *before* resetPlayPos
void Arrangement::setupPlayback() {

	currentSong->setParamsInAutomationMode(true);

	// Rohan: It seems strange that I ever put this here. It's now also in PlaybackHandler::setupPlayback,
	// so maybe extra unneeded here - but that's not the only place that calls us, so have left it in for now
	playbackHandler.swungTicksTilNextEvent = 0;

	for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
		Clip* clip = currentSong->live.clips.session_clips[c];

		clip->wasActiveBefore = clip->activeIfNoSolo;

		clip->activeIfNoSolo = false;
		clip->soloingInSessionMode = false;
	}

	currentSong->anyClipsSoloing = false; // Got to set this, since we just set them all to not-soloing, above

	// Got to deactiveate all arrangement-only Clips too! Especially cos some of them might be muted or something (this
	// made stuff look very buggy!) For each Clip in arrangement
	for (int32_t c = 0; c < std::ssize(currentSong->live.clips.arrangement_only_clips); c++) {
		Clip* clip = currentSong->live.clips.arrangement_only_clips[c];
		clip->activeIfNoSolo = false;
	}
	for (Clip* clip : deluge::channel::pending_made_clips(*currentSong)) {
		clip->activeIfNoSolo = false; // a take the render made since the last commit
	}
}

// Returns whether to do an instant song swap
bool Arrangement::endPlayback() {
	uint32_t timeRemainder;
	int32_t actualPos = getLivePos(&timeRemainder);

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* modelStack = currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);

	currentSong->paramManager.expectNoFurtherTicks(modelStack);

	for (Output* output = currentSong->live.media.first_output; output; output = output->next) {
		if (!currentSong->isOutputActiveInArrangement(output)) {
			continue;
		}

		output->endArrangementPlayback(currentSong, actualPos, timeRemainder);
	}

	currentSong->restoreClipStatesBeforeArrangementPlay();

	// Some Clips might have been reset to "disabled", so need their mute-square redrawn if we're actually viewing the
	// session view

	// Main rows too: in grid session layout the clip pads are the main pads, so both need
	// invalidating together.
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);

	// Work-around. Our caller, PlaybackHandler::endPlayback(), sets this next anyway, and can't do it earlier,
	// but we need it before reassessing sessionView's greyout.
	playbackHandler.playbackState = 0;

	if (getCurrentUI() == &sessionView) {
		PadLEDs::reassessGreyout();
	}

	return false; // No song swap
}

void Arrangement::doTickForward(int32_t posIncrement) {

	bool anyChangeToSessionClipsPlaying = false;

	lastProcessedPos += posIncrement;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	bool songParamManagerMightContainAutomation = currentSong->paramManager.mightContainAutomation();
	std::optional<int32_t> songParamsNext;

	if (songParamManagerMightContainAutomation) {
		ModelStackWithThreeMainThings* modelStackStackWithThreeMainThing =
		    modelStack->addTimelineCounter(modelStack->song)
		        ->addOtherTwoThingsButNoNoteRow(&modelStack->song->live.master_channel,
		                                        &modelStack->song->paramManager);

		// The song's params play from its track player
		songParamsNext = deluge::players::stepParams(currentSong->paramManager, *modelStackStackWithThreeMainThing,
		                                             posIncrement, false, false, true);
		currentSong->updateBPMFromAutomation();
	}

	int32_t nearestArpTickTime = 2147483647;

	for (uint8_t iPass = 0; iPass < 2; iPass++) {
		// Go through all Outputs, each with its instances as the published snapshot has them
		deluge::model::for_each_track(*currentSong, [&](Output& track, deluge::model::InstanceList instances) {
			Output* output = &track;

			if (output->needsEarlyPlayback() == (iPass == 1)) {
				return; // First time through, skip anything but priority clips, which must take effect first
				        // 2nd time through, skip the priority clips already actioned.
			}

			// If recording, we only stop when we hit the next instance
			if (output->recordingInArrangement) {
				int32_t searchPos = lastProcessedPos;
				if (!posIncrement) {
					searchPos++; // If first, 0-length tick, don't look at the one that starts here.
				}
				const int32_t nextI = instances.first_at_or_after(searchPos);
				if (nextI < instances.size()) {
					int32_t ticksTilStart = instances[nextI].pos - lastProcessedPos;

					// If it starts right now...
					if (!ticksTilStart) {
						output->endAnyArrangementRecording(currentSong, lastProcessedPos, 0);
						goto notRecording;
					}

					// Or if it starts later...
					else {
						playbackHandler.swungTicksTilNextEvent =
						    std::min(playbackHandler.swungTicksTilNextEvent, ticksTilStart);
					}
				}

				// Tick forward the Clip being recorded to
				output->getActiveClip()->lastProcessedPos += posIncrement;
				ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
				    modelStack->addTimelineCounter(output->getActiveClip());
				output->getActiveClip()->processCurrentPos(modelStackWithTimelineCounter, posIncrement);
			}

			else {
notRecording:
				// Or if inactive (and not recording), just check when final instance ends
				if (!currentSong->isOutputActiveInArrangement(output)) {

					if (!instances.empty()) {
						const deluge::model::InstanceView lastClipInstance = instances[instances.size() - 1];
						int32_t endPos = lastClipInstance.pos + lastClipInstance.length;

						if (lastProcessedPos < endPos) {
							int32_t ticksTilEnd = endPos - lastProcessedPos;
							if (ticksTilEnd > 0) {
								playbackHandler.swungTicksTilNextEvent =
								    std::min(playbackHandler.swungTicksTilNextEvent, ticksTilEnd);
							}
						}
					}
				}

				else {
					// See if a instance was already playing
					int32_t i = instances.first_at_or_after(lastProcessedPos) - 1;
					if (i >= 0 && i < instances.size()) {

						const deluge::model::InstanceView clipInstance = instances[i];
						Clip* thisClip = clipInstance.clip;

						if (thisClip) {

							int32_t endPos = clipInstance.pos + clipInstance.length;

							// If it's ended right now...
							if (endPos == lastProcessedPos) {

								if (posIncrement) { // Don't deactivate any Clips on the first, 0-length tick, or else!
									thisClip->expectNoFurtherTicks(currentSong);
									thisClip->activeIfNoSolo = false;

									if (!thisClip->isArrangementOnlyClip()) {
										anyChangeToSessionClipsPlaying = true;
									}
								}
							}

							// Or if it's still going...
							else if (endPos > lastProcessedPos) {

								ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
								    modelStack->addTimelineCounter(thisClip);

								// Tick it forward and process it
								thisClip->incrementPos(modelStackWithTimelineCounter, posIncrement);
								thisClip->processCurrentPos(modelStackWithTimelineCounter, posIncrement);

								// Make sure we come back here when the clipInstance ends
								int32_t ticksTilEnd = endPos - lastProcessedPos;
								playbackHandler.swungTicksTilNextEvent =
								    std::min(playbackHandler.swungTicksTilNextEvent, ticksTilEnd);

								goto justDoArp; // No need to think about the next instance yet
							}
						}
					}

					// Look to the next instance that has a Clip, if there is one...
					deluge::model::InstanceView nextClipInstance;
					Clip* thisClip;

					do {
						i++;
						if (i >= instances.size()) {
							goto justDoArp;
						}
						nextClipInstance = instances[i];
						thisClip = nextClipInstance.clip;
					} while (!thisClip);

					// And just see when it starts
					int32_t ticksTilStart = nextClipInstance.pos - lastProcessedPos;

					// Maybe it starts right now!
					if (!ticksTilStart) {

						AudioEngine::bypassCulling = true;

						ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
						    modelStack->addTimelineCounter(thisClip);

						if (posIncrement) { // If posIncrement is 0, it means this is the very first tick of playback,
							                // in which case this has just been set up already. But otherwise...
							thisClip->activeIfNoSolo = true;
							thisClip->setPos(modelStackWithTimelineCounter, 0);
							// Rohan: used to call assertActiveness(), but that's actually
							// unnecessary - because we're playing in arrangement,
							// setActiveClip() is actually the only relevant bit
							bool activeClipChanged = output->setActiveClip(modelStackWithTimelineCounter);
							if (activeClipChanged) {
								// the play cursor has selected a new active clip for the current output
								// send updated feedback so that midi controller has the latest values for
								// the current clip selected for midi follow control
								view.sendMidiFollowFeedback();
							}
						}

						thisClip->processCurrentPos(modelStackWithTimelineCounter, 0);

						if (!thisClip->isArrangementOnlyClip()) {
							anyChangeToSessionClipsPlaying = true;
						}

						if (arrangerIs(getCurrentUI())) {
							deluge::base::notify::raise(deluge::base::notify::Dirty::OutputChanged);
						}

						// Make sure we come back here when the clipInstance ends
						playbackHandler.swungTicksTilNextEvent =
						    std::min(playbackHandler.swungTicksTilNextEvent, nextClipInstance.length);
					}

					// Or if it starts later...
					else {
						playbackHandler.swungTicksTilNextEvent =
						    std::min(playbackHandler.swungTicksTilNextEvent, ticksTilStart);
					}
				}
			}

justDoArp:
			int32_t posForArp;
			if (output->getActiveClip() && output->getActiveClip()->activeIfNoSolo) {
				posForArp = output->getActiveClip()->lastProcessedPos;
			}
			else {
				posForArp = lastProcessedPos;
			}

			int32_t ticksTilNextArpEvent = output->doTickForwardForArp(modelStack, posForArp);
			nearestArpTickTime = std::min(ticksTilNextArpEvent, nearestArpTickTime);
		});
	}

	if (anyChangeToSessionClipsPlaying) {
		// use root UI in case this is called from performance view
		sessionRequestRendering(getRootUI(), 0, 0xFFFFFFFF);
	}

	// If nothing further in the arrangement, we usually just stop playing
	if (playbackHandler.swungTicksTilNextEvent == 2147483647
	    && playbackHandler.isInternalClockActive()
	    // Only do this if not recording MIDI - but override that and do do it if we're "resampling"
	    && (playbackHandler.recording == RecordingMode::OFF
	        || AudioEngine::foregroundRecordingSource() >= AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION)) {

		if (playbackHandler.stopOutputRecordingAtLoopEnd && deluge::recording::isCurrentlyResampling()) {
			deluge::recording::endRecordingSoon();
		}

		playbackHandler.endPlayback();
	}

	// Make sure we come back at right time for any song-level param automation. Must only do these after checking above
	// for (playbackHandler.swungTicksTilNextEvent == 2147483647)
	playbackHandler.swungTicksTilNextEvent = std::min(playbackHandler.swungTicksTilNextEvent, nearestArpTickTime);
	if (songParamsNext) {
		playbackHandler.swungTicksTilNextEvent = std::min(playbackHandler.swungTicksTilNextEvent, *songParamsNext);
		// Yes we could only do that if songParamManagerMightContainAutomation, which means that we did call
		// processCurrentPos() on that paramManager above. Because otherwise, its ticksTilNextEvent would be an invalid
		// value - often 0, which causes a freeze / infinite loop.
	}
}

void Arrangement::resetPlayPos(int32_t newPos, bool doingComplete, int32_t buttonPressLatency) {
	{
		deluge::playback::MoveSection section{"Arrangement::moveToPos"};
		moveToPos(newPos, doingComplete);
	}
	afterMoveToPos(newPos, doingComplete, buttonPressLatency);
}

/// @return The instance of @p output playing at @p pos, or nullopt.
static std::optional<deluge::model::InstanceView> instance_playing_at(const Output& output, int32_t pos) {
	const deluge::model::InstanceList instances = deluge::model::instances_of(*currentSong, output);
	const std::optional<int32_t> at = instances.playing_at(pos);
	return at ? std::optional{instances[*at]} : std::nullopt;
}

void Arrangement::moveToPos(int32_t newPos, bool doingComplete) {

	AudioEngine::bypassCulling = true;

	playbackStartedAtPos = newPos;
	lastProcessedPos = newPos;
	arrangerPlaybackStartedWithScroll(currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT]);
	// if you were holding a clip pad and doing a reset,
	// it can be easy to accidentally delete or enter the clip
	// setting this to false prevents that
	arrangerKeepPressFromActing();

	if (currentSong->paramManager.mightContainAutomation()) {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* modelStack =
		    currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);

		currentSong->paramManager.setPlayPos(newPos, modelStack, false);
	}

	for (Output* output = currentSong->live.media.first_output; output; output = output->next) {
		if (!currentSong->isOutputActiveInArrangement(output)) {
			continue;
		}
		if (const std::optional<deluge::model::InstanceView> playing = instance_playing_at(*output, newPos)) {
			resumeClipInstancePlayback(*playing, doingComplete);
		}
	}
}

void Arrangement::afterMoveToPos(int32_t newPos, bool doingComplete, [[maybe_unused]] int32_t buttonPressLatency) {
	if (!doingComplete || playbackHandler.recording == RecordingMode::OFF) {
		return;
	}

	// An output with no clip instance here may make one and do a spot of linear recording
	for (Output* output = currentSong->live.media.first_output; output; output = output->next) {
		if (!currentSong->isOutputActiveInArrangement(output) || instance_playing_at(*output, newPos).has_value()
		    || !output->wantsToBeginArrangementRecording()) {
			continue;
		}
		// The take's instance reaches the store at the next commit, which tells the arranger where it went in
		Error error = output->possiblyBeginArrangementRecording(currentSong, newPos);
		if (error != Error::NONE) {
			deluge::base::notify::notice(error);
		}
	}
}

void Arrangement::resume_output(Output& output) {
	if (output.recordingInArrangement) {
		return;
	}
	// Where the render's tick has reached and the clip's move to it, with the render held off between them
	deluge::playback::MoveSection section{"Arrangement::resume_output"};
	const int32_t live_pos = getLivePos();
	const deluge::model::InstanceList instances = deluge::model::instances_of(*currentSong, output);
	const int32_t index = instances.first_at_or_after(live_pos + 1) - 1;
	if (index >= 0 && index < instances.size()) {
		const deluge::model::InstanceView instance = instances[index];
		if (instance.pos + instance.length > live_pos) {
			resumeClipInstancePlayback(instance);
		}
	}
	playbackHandler.expectEvent(); // in case the resume did not ask for it
}

void Arrangement::silence_output(Output& output) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	output.stopAnyAuditioning(setupModelStackWithSong(memory, currentSong));
	if (hasPlaybackActive() && output.getActiveClip() != nullptr && !output.recordingInArrangement) {
		output.getActiveClip()->expectNoFurtherTicks(currentSong);
		output.getActiveClip()->activeIfNoSolo = false;
	}
}

// After unmuting, or creating, lengthening or changing the Clip of a instance
void Arrangement::resumeClipInstancePlayback(const deluge::model::InstanceView& instance, bool doingComplete,
                                             bool mayActuallyResumeClip) {
	Clip* thisClip = instance.clip;

	if (thisClip) {
		int32_t clipPos = lastProcessedPos - instance.pos; // Use just the currentPos, not the "actual" pos, because a
		                                                   // multi-tick-forward is probably coming

		// Must set this before calling setPos, otherwise, ParamManagers won't know to expectEvent()
		thisClip->activeIfNoSolo = true;

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, thisClip);

		thisClip->setPos(modelStack, clipPos, true);
		currentSong->assertActiveness(modelStack); // Why exactly did I do this rather than just setActiveClip()?

		if (doingComplete && mayActuallyResumeClip) {
			// Use thisClip->currentPos, not clipPos, cos it's got wrapped in setPos()
			// Do this even if the current pos is 0, otherwise AudioClips can fail to sound because
			// that non-"actual" pos can remain 0 for the whole thing
			thisClip->resumePlayback(modelStack);
		}
	}
}

// Virtual function. Called after Clip length changed, which could have big effects if Clip repeats multiple times
// within an Instance. Don't have to yet know whether play-head is actually inside an associated instance. Don't
// worry about mustSetPosToSomething - the effects of that are only needed in Session. Check
// playbackHandler.isEitherClockActive() before calling this.
void Arrangement::reSyncClip(ModelStackWithTimelineCounter* modelStack, bool mustSetPosToSomething,
                             bool mayResumeClip) {

	Clip* clip = (Clip*)modelStack->getTimelineCounter();

	Output* output = clip->output;

	if (!modelStack->song->isOutputActiveInArrangement(output)) {
		return;
	}

	// Where the render's tick has reached and the clip's move to it, with the render held off between them
	deluge::playback::MoveSection section{"Arrangement::reSyncClip"};
	int32_t actualPos = getLivePos();

	const deluge::model::InstanceList instances = deluge::model::instances_of(*currentSong, *output);
	const int32_t i = instances.first_at_or_after(actualPos + 1) - 1;
	if (i >= 0) {
		const deluge::model::InstanceView clipInstance = instances[i];
		if (clipInstance.clip == clip && clipInstance.pos + clipInstance.length > actualPos + 1) {
			resumeClipInstancePlayback(clipInstance, true, mayResumeClip);
		}
	}
}

void Arrangement::resyncToSongTicks(Song* song) {
}

// This is a little bit un-ideal, but after an undo or redo, this will be called, and it will tell every active Clip
// to potentially expect a note or automation event - and to re-get all current automation values.
// I wish we could easily just do this to the Clips that need it, but we don't store an easy list of just the Clips
// affected by each Action. Check playbackHandler.isEitherClockActive() before calling this.
void Arrangement::reversionDone() {
	deluge::playback::MoveSection section{"Arrangement::reversionDone"};

	int32_t actualPos = getLivePos();

	for (Output* output = currentSong->live.media.first_output; output; output = output->next) {
		if (!currentSong->isOutputActiveInArrangement(output)) {
			continue;
		}

		const deluge::model::InstanceList instances = deluge::model::instances_of(*currentSong, *output);
		const int32_t i = instances.first_at_or_after(actualPos + 1) - 1;
		if (i >= 0 && instances[i].pos + instances[i].length > actualPos + 1) {
			resumeClipInstancePlayback(instances[i]);
		}
		else {
			output->cutAllSound(); // I'd kinda prefer to "release" all voices...
		}
	}
}

bool Arrangement::isOutputAvailable(Output* output) {
	if (!playbackHandler.playbackState || !output->getActiveClip()) {
		return true;
	}

	if (output->recordingInArrangement) {
		return false;
	}

	if (!currentSong->isOutputActiveInArrangement(output)) {
		return true;
	}

	const deluge::model::InstanceList instances = deluge::model::instances_of(*currentSong, *output);
	const int32_t i = instances.first_at_or_after(lastProcessedPos + 1) - 1;
	return (i < 0 || instances[i].pos + instances[i].length <= lastProcessedPos);
}

// For the purpose of stopping or starting sounds during playback if we edited the stuff
void Arrangement::rowEdited(Output* output, int32_t startPos, int32_t endPos, Clip* clipRemoved,
                            const deluge::model::InstanceView* added) {
	deluge::playback::MoveSection section{"Arrangement::rowEdited"};

	int32_t actualPos = getLivePos();

	if (hasPlaybackActive() && actualPos >= startPos && actualPos < endPos) {
		if (clipRemoved) {
			clipRemoved->expectNoFurtherTicks(currentSong);
		}

		if (added != nullptr) {
			resumeClipInstancePlayback(*added);
		}
	}

	playbackHandler.expectEvent();
}

// First, be sure the instance has a Clip
Error Arrangement::doUniqueCloneOnClipInstance(Output& output, deluge::project::InstanceId id, int32_t newLength,
                                               bool shouldCloneRepeats, Action** step,
                                               std::optional<deluge::edits::StepOpening> opening) {
	const std::optional<deluge::model::InstanceView> instance = deluge::model::instance_view(*currentSong, output, id);
	if (!instance || instance->clip == nullptr) {
		return Error::BUG;
	}
	Clip* oldClip = instance->clip;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithSong(modelStackMemory, currentSong)->addTimelineCounter(oldClip);

	Error error = oldClip->clone(modelStack, true);
	if (error != Error::NONE) {
		return error;
	}

	Clip* newClip = (Clip*)modelStack->getTimelineCounter();

	newClip->setSection(255);
	newClip->activeIfNoSolo = false; // Always need to set arrangement-only Clips like this on create

	if (shouldCloneRepeats && newLength != -1) {
		if (newClip->type == ClipType::INSTRUMENT) {
			((InstrumentClip*)newClip)->repeatOrChopToExactLength(modelStack, newLength);
		}
	}

	// Handed to the model under its id, then the instance plays it: an undo takes the instance back first
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	const std::expected<deluge::project::ClipId, Error> handed =
	    *step == nullptr && opening
	        ? deluge::edits::hand_in(ctx, *newClip, deluge::model::ClipList::ARRANGEMENT_ONLY, 0, *opening, step)
	        : deluge::edits::hand_in(ctx, *newClip, deluge::model::ClipList::ARRANGEMENT_ONLY, 0, *step);
	if (!handed) {
		return handed.error();
	}

	rowEdited(&output, instance->pos, instance->pos + instance->length, oldClip, nullptr);

	deluge::edits::SetInstanceClip set{deluge::project::TrackId{output.id().value_or(0)}, id, *handed,
	                                   newLength != -1 ? newLength : instance->length};
	if (const Error error = deluge::edits::apply(ctx, set, *step); error != Error::NONE) {
		return error;
	}

	if (const std::optional<deluge::model::InstanceView> cloned =
	        deluge::model::instance_view(*currentSong, output, id)) {
		rowEdited(&output, cloned->pos, cloned->pos + cloned->length, nullptr, &*cloned);
	}

	return Error::NONE;
}

int32_t Arrangement::getLivePos(uint32_t* timeRemainder) {
	return lastProcessedPos + playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick(timeRemainder);
}

void Arrangement::stopOutputRecordingAtLoopEnd() {
	playbackHandler.stopOutputRecordingAtLoopEnd = true;
	deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
}

int32_t Arrangement::getPosAtWhichClipWillCut(ModelStackWithTimelineCounter const* modelStack) {

	Clip* clip = (Clip*)modelStack->getTimelineCounter();

	const deluge::model::InstanceList instances = deluge::model::instances_of(*currentSong, *clip->output);
	const int32_t i = instances.first_at_or_after(lastProcessedPos + 1) - 1;
	if (i < 0 || instances[i].clip != clip) {
		return clip->currentlyPlayingReversed ? (-2147483648) : 2147483647; // This shouldn't normally happen right?
	}
	const deluge::model::InstanceView clipInstance = instances[i];

	int32_t cutPos = clipInstance.length - clip->loopLength() * clip->repeatCount;
	if (cutPos == clip->loopLength()) { // If cutting right at the end of the current repeat...

		if (clip->currentlyPlayingReversed) {
			cutPos = 0; // Since we already knew it was loopLength.
		}

		// See if the next instance has the same Clip and begins right as this one ends
		if (i + 1 < instances.size()) {
			const deluge::model::InstanceView nextClipInstance = instances[i + 1];
			if (nextClipInstance.clip == clip && nextClipInstance.pos == clipInstance.pos + clipInstance.length) {
				int32_t toAdd = nextClipInstance.length;
				if (clip->currentlyPlayingReversed) {
					toAdd = -toAdd;
				}
				cutPos += toAdd;
			}
		}
	}
	else {
		if (clip->currentlyPlayingReversed) {
			cutPos = clipInstance.length - cutPos;
			if (cutPos > 0 && cutPos >= clip->getLivePos()) { // Same reasoning as comment below.
				cutPos = -2147483648;
			}
		}

		else {
			if (cutPos < clip->loopLength()
			    && cutPos <= clip->getLivePos()) { // We first check that cutPos is less than the loopLength, so as not
				                                   // to waste time on the calculations in getLivePos if not necessary
				cutPos = 2147483647;
			}
		}
	}

	return cutPos;
}

bool Arrangement::willClipContinuePlayingAtEnd(ModelStackWithTimelineCounter const* modelStack) {

	Clip* clip = (Clip*)modelStack->getTimelineCounter();

	int32_t cutPos = getPosAtWhichClipWillCut(modelStack);

	if (clip->currentlyPlayingReversed) {
		return (cutPos < 0);
	}
	else {
		return (cutPos > clip->loopLength());
	}
}

// This includes it "looping" before the Clip's full length due to that instance ending, and there being another
// instance of the same Clip right after.
// TODO: should this now actually check that it's not pingponging?
bool Arrangement::willClipLoopAtSomePoint(ModelStackWithTimelineCounter const* modelStack) {

	Clip* clip = (Clip*)modelStack->getTimelineCounter();

	const deluge::model::InstanceList instances = deluge::model::instances_of(*currentSong, *clip->output);
	const int32_t i = instances.first_at_or_after(lastProcessedPos + 1) - 1;
	if (i < 0 || instances[i].clip != clip) {
		return false;
	}
	const deluge::model::InstanceView clipInstance = instances[i];

	// If we're still not too near the end of this Instance, it'll loop
	int32_t instanceEndPos = clipInstance.pos + clipInstance.length;
	int32_t distanceFromInstanceEnd = instanceEndPos - lastProcessedPos;
	if (distanceFromInstanceEnd > clip->loopLength()) {
		return true;
	}

	// See if the next instance has the same Clip and begins right as this one ends
	if (i + 1 < instances.size()) {
		const deluge::model::InstanceView nextClipInstance = instances[i + 1];
		if (nextClipInstance.clip == clip && nextClipInstance.pos == instanceEndPos) {
			return true;
		}
	}

	// Ok, we're near the end of the instance, but perhaps the last remaining bit contains a Clip loop-end-point?
	return (clipInstance.length > clip->loopLength() * (clip->repeatCount + 1));
}

void Arrangement::endAnyLinearRecording() {
	for (Output* output = currentSong->live.media.first_output; output; output = output->next) {
		uint32_t timeRemainder;
		int32_t actualPos = getLivePos(&timeRemainder);
		output->endAnyArrangementRecording(currentSong, actualPos, timeRemainder);
	}

	deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
}
