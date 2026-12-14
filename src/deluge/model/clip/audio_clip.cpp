/*
 * Copyright © 2019-2023 Synthstrom Audible Limited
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

#include "model/clip/audio_clip.h"
#include "clip.h"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/channel/recording_changes.h"
#include "model/fx/chain_codec.h"
#include "model/fx/chain_params.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_tree.h"
#include "model/sample/clip_increment.h"
#include "modulation/params/staged_repeat.h"
#include "project/doc_audio_clip.h"
#include "project/lane_write_scope.h"
// The one `gui/` include this file still needs after the scan/navigator moved down to
// `model/sample/`: `AudioClip::renderAsSingleRow` below really does call
// `waveformRenderer.renderAsSingleRow`, which writes into an `RGB*` and so stayed on the `gui/`
// side. The inversion is this method, not the include -- a `model/` class that renders. Its
// extracted form is `ui::widgets::grid::waveform_row`, which takes a `GridFrame` that `model/` cannot
// build, so closing this belongs to whoever moves clip-row rendering into the scene layer.
#include "gui/waveform/waveform_renderer.h"
#include "io/debug/log.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/consequence/consequence_output_existence.h"
#include "model/edits/clip_address_for.h"
#include "model/model_stack.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/sample/sample.h"
#include "model/sample/sample_recorder.h"
#include "model/song/song.h"
#include "model/voice/voice_sample.h"
#include "modulation/params/param_set.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "playback/recording_pass.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/player_block.h"
#include "storage/audio/blocking_sample_load.h"
#include "storage/storage_manager.h"
#include "synth/sources/sample/sample_stretcher.h"
#include "util/notify.h"
#include <new>
#include <utility>

// The clip's peak cache has a column for each of the display's main columns.
static_assert(deluge::ui::views::waveform::kColumns == kDisplayWidth);

namespace params = deluge::modulation::params;

namespace {
/// The follower `AudioClip::clone` tells, if one is installed.
deluge::model::AudioClipCloneFollower cloneFollower = nullptr;
} // namespace

void deluge::model::setAudioClipCloneFollower(AudioClipCloneFollower follower) {
	cloneFollower = follower;
}

extern "C" {}

AudioClip::AudioClip(Song& song, uint32_t loadedId) : Clip(ClipType::AUDIO, song, loadedId) {
	// The base Clip ctor has already minted/bound id_ and docClip_. Bind this clip's AudioClip-specific DOM record
	// under the same durable id, as the Clip base ctor does for docClip_.
	docAudioClip_ = &song.project.getOrCreateDocAudioClip({.clip_id = id()});
	voiceSample = nullptr;
	guide.audioFileHolder = &sampleHolder; // It needs to permanently point here

	recorder = nullptr;

	// The DocAudioClip (freshly created with its default descriptor values) is authoritative; derive the engine's
	// runtime cache (sampleHolder / sampleControls / overdubs) from it. The defaults live in DocAudioClip's member
	// initializers.
	deriveEngineFromDoc();
}

AudioClip::~AudioClip() {
	// Drop this clip's DOM descriptor record so the store doesn't accumulate dead entries. Mirrors the
	// docClip_ removal in ~Clip: guarded on the clip being currentSong's (a whole song is torn down with currentSong
	// null or already another song, and its entire project — audio_clip_structure included — goes with it) and on
	// docAudioClip_ being bound.
	if (currentSong && docAudioClip_ != nullptr) {
		std::optional<deluge::project::ClipAddress> addr = deluge::edits::clipAddressFor(*this);
		if (addr && currentSong->project.resolveClip(*addr) == docClip_) {
			currentSong->project.removeDocAudioClip(*addr);
		}
	}

	if (recorder) {
		FREEZE_WITH_ERROR("E278");
	}

	// Sirhc actually got this in a V3.0.5 RC! No idea how. Also Qui got around V3.1.3.
	// I suspect that recorder is somehow still set when this Clip gets "deleted" by being kept for an undo. Somehow
	// neither abortRecording() nor finishLinearRecording() would be being called when
	// some other AudioClip becomes the Output's activeClip. These get called in slightly roundabout ways, so this seems
	// the most likely. I've added some further error code diversification.
}

// Will replace the Clip in the modelStack, if success.
Error AudioClip::clone(ModelStackWithTimelineCounter* modelStack, bool shouldFlattenReversing,
                       uint32_t clone_id) const {

	void* clipMemory = deluge::memory::alloc_fast(sizeof(AudioClip));
	if (!clipMemory) {
		return Error::INSUFFICIENT_RAM;
	}

	auto newClip = new (clipMemory) AudioClip(*modelStack->song, clone_id);

	newClip->copyBasicsFrom(this);
	newClip->copyMainKeysFrom(*this);
	Error error = newClip->paramManager.cloneParamCollectionsFrom(&paramManager, true);
	if (error != Error::NONE) {
		newClip->~AudioClip();
		delugeDealloc(clipMemory);
		return error;
	}

	// The cloned params own their storage (unbound, per the ParamSet copy-ctor); bind them to a fresh DOM store so
	// the clone's automation is DOM-backed like a loaded clip.
	if (newClip->paramManager.containsAnyMainParamCollections()) {
		newClip->paramManager.getUnpatchedParamSet()->bindDomStore();
	}

	modelStack->setTimelineCounter(newClip);

	newClip->activeIfNoSolo = false;
	newClip->soloingInSessionMode = false;
	newClip->output = output;
	deluge::bridge::bind_clip_to_tree(modelStack->song->project, *newClip);

	newClip->setAttack(attack());

	memcpy(&newClip->sampleControls, &sampleControls, sizeof(sampleControls));
	// The memcpy copied the sampleControls render cache (incl. the runtime invertReversed); the DOM-owned descriptor
	// fields still need copying into the clone's record via their setters (save reads the record directly).
	newClip->setInterpolationMode(sampleControls.interpolationMode);
	newClip->setPitchAndSpeedIndependent(sampleControls.pitchAndSpeedAreIndependent);
	newClip->setReversed(sampleControls.reversed);
	newClip->setVoicePriority(voicePriority());

	newClip->sampleHolder.beenClonedFrom(&sampleHolder, sampleControls.isCurrentlyReversed());
	if (cloneFollower != nullptr) {
		cloneFollower(id(), newClip->id());
	}

	return Error::NONE;
}

void AudioClip::copyBasicsFrom(Clip const* otherClip) {
	Clip::copyBasicsFrom(otherClip);
	setOverdubsShouldCloneOutput(((AudioClip*)otherClip)->overdubsShouldCloneOutput);
}

void AudioClip::abortRecording() {

	if (!recorder) {
		return; // This is allowed to happen
	}

	recorder->pointerHeldElsewhere = false; // Must do before calling recorder->abort()

	recorder->abort();

	recorder = nullptr;

	session.justAbortedSomeLinearRecording();

	notify_content_changed();

	actionLogger.notifyClipRecordingAborted(this);
}

bool AudioClip::wantsToBeginLinearRecording(Song* song) {
	return (Clip::wantsToBeginLinearRecording(song) && (!sampleHolder.audioFile || !shouldCloneForOverdubs())
	        && ((AudioOutput*)output)->inputChannel > AudioInputChannel::NONE);
}

bool AudioClip::isAbandonedOverdub() {
	return (isUnfinishedAutoOverdub && !sampleHolder.audioFile);
}

Error AudioClip::beginLinearRecording(ModelStackWithTimelineCounter* modelStack, int32_t buttonPressLatency) {

	AudioInputChannel inputChannel;
	Output* outputRecordingFrom;
	int32_t numChannels;
	bool shouldNormalize{false};
	if (isEmpty()) {

		inputChannel = ((AudioOutput*)output)->inputChannel;
		outputRecordingFrom = ((AudioOutput*)output)->getOutputRecordingFrom();
		numChannels = (inputChannel >= AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION
		               || inputChannel == AudioInputChannel::STEREO || inputChannel == AudioInputChannel::USB)
		                  ? 2
		                  : 1;
		// if reading from the codec input we need this. USB audio arrives at whatever level the host meant it to be
		shouldNormalize = AudioEngine::isCodecInput(inputChannel);
	}
	// if we already have an input then we're going to record an overdub instead. This won't be called if the clip is
	// doing the classic deluge clip cloning loops (will be called on the clone instead)
	else {
		inputChannel = AudioInputChannel::SPECIFIC_OUTPUT;
		outputRecordingFrom = output;
		numChannels = 2;
	}
	bool shouldRecordMarginsNow =
	    FlashStorage::audioClipRecordMargins && inputChannel < AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION;
	// unless we're doing a tempoless recording we want to ignore the threshold setting
	bool tempoless_recording =
	    currentPlaybackMode->wantsToDoTempolessRecord(modelStack->getTimelineCounter()->getLastProcessedPos());

	// recorder needs more config settings
	recorder = AudioEngine::getNewRecorder(numChannels, AudioRecordingFolder::CLIPS, inputChannel, true,
	                                       shouldRecordMarginsNow, buttonPressLatency, false, outputRecordingFrom,
	                                       {.neverUseThreshold = not tempoless_recording});
	if (!recorder) {
		return Error::INSUFFICIENT_RAM;
	}
	recorder->autoDeleteWhenDone = true;
	recorder->allowNormalization = shouldNormalize;
	recorder->recordingOwnClip = (outputRecordingFrom == output);
	return Clip::beginLinearRecording(modelStack, buttonPressLatency);
}

void AudioClip::finishLinearRecording(ModelStackWithTimelineCounter* modelStack, Clip* nextPendingOverdub,
                                      int32_t buttonLatencyForTempolessRecord) {
	if (!recorder) {
		return; // Shouldn't ever happen?
	}

	// Got to check reachedMaxFileSize here, cos that'll go true a bit before cardRoutine() sets status to ERROR
	// also check if we haven't captured any samples (which can happen with threshold recording)
	if (recorder->status == RecorderStatus::ABORTED || recorder->reachedMaxFileSize || !recorder->numSamplesCaptured) {
		abortRecording();
		return;
	}

	// The sample record before the take, for its undo: before sampleHolder.filePath is set. The render notes it for
	// the commit; the interaction tier records it at once, before the take's length (the tempoless finish)
	if (deluge::memory::onRenderTier()) {
		if (!isUnfinishedAutoOverdub) {
			deluge::channel::note_audio_take_finished(*this);
		}
	}
	else {
		// Have to do this before setting currentlyRecordingLinearly to false, for vertical scroll reasons
		Action* action = actionLogger.step_for(ActionType::RECORD, deluge::playback::current_pass());
		if (action != nullptr && !isUnfinishedAutoOverdub) {
			action->recordAudioClipSampleChange(this);
		}
	}

	recorder->pointerHeldElsewhere = false;

	recorder->endSyncedRecording(buttonLatencyForTempolessRecord); // Must call before setSample(), cos it sets up
	                                                               // important stuff like the sample length

	// SampleRecorder will also call sampleNeedsReRendering() when "capturing" is finished, but in plenty of cases, that
	// will have happened in the above call to endSyncedRecording(), and our sample hasn't been set yet, so that won't
	// have been effective. So, we have to call this here too, to cover our bases.
	notify_content_changed();

	if (!isEmpty()) {
		// Not our own clear(), which aborts the recorder we're about to take the sample from if no clock is running
		Clip::clear(nullptr, modelStack, true, true);
		clearSample(nullptr);
	}
	auto ao = (AudioOutput*)output;
	// if we're a sampler then turn off monitoring
	// if (ao->mode == AudioOutputMode::sampler) {
	// 	ao->mode = AudioOutputMode::player;
	// }
	originalLength = loopLength();
	setSampleFilePath(recorder->sample->filePath.c_str());
	sampleHolder.setAudioFile(recorder->sample, sampleControls.isCurrentlyReversed(), true,
	                          CLUSTER_ENQUEUE); // Enqueues a fetch of the first Cluster(s) - the recorder's private
	                                            // capture buffers aren't shared residency, so cluster 0 is cold at
	                                            // finalize and needs an active fetch, not just a reason claim. Must
	                                            // call this after endSyncedRecording(), which puts some final values
	                                            // in the Sample

	// setAudioFile (manuallySelected) just set startPos/endPos on the sampleHolder cache but not the
	// record; reflect the resolved window into docAudioClip_ so save persists the recorded length, not a stale zone.
	syncSampleRecordFromEngine();

	if (recorder->recordingExtraMargins) {
		setAttack(kAudioClipDefaultAttackIfPreMargin); // TODO: make these undoable?
	}

	isUnfinishedAutoOverdub = false;

	recorder = nullptr;

	setName(sampleHolder.filePath.c_str());
}

Clip* AudioClip::cloneAsNewOverdub(ModelStackWithTimelineCounter* modelStackOldClip, OverDubType newOverdubNature) {
	// Allocate memory for audio clip
	void* clipMemory = deluge::memory::alloc_fast(sizeof(AudioClip));
	if (!clipMemory) {
ramError:
		deluge::base::notify::notice(Error::INSUFFICIENT_RAM);
		return nullptr;
	}

	AudioClip* newClip = new (clipMemory) AudioClip(*modelStackOldClip->song);

	newClip->setupForRecordingAsAutoOverdub(this, modelStackOldClip->song, newOverdubNature);

	alignas(ModelStackWithAutoParam) char modelStackMemoryNewClip[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStackNewClip =
	    setupModelStackWithTimelineCounter(modelStackMemoryNewClip, modelStackOldClip->song, newClip);

	Error error = newClip->setOutput(modelStackNewClip, output, this);

	if (error != Error::NONE) {
		newClip->~AudioClip();
		delugeDealloc(clipMemory);
		goto ramError;
	}

	// A Clip without param collections would crash as soon as its params are accessed, so treat it like the failure
	// above in all builds.
	if (!newClip->paramManager.summaries[0].paramCollection) {
		if constexpr (ALPHA_OR_BETA_VERSION) {
			FREEZE_WITH_ERROR("E421"); // Trying to diversify Leo's E410
		}
		newClip->~AudioClip();
		delugeDealloc(clipMemory);
		goto ramError;
	}

	return newClip;
}

bool AudioClip::cloneOutput(ModelStackWithTimelineCounter* modelStack) {
	// don't clone for loop commands in red mode
	if (!overdubsShouldCloneOutput) {
		return false;
	}

	AudioOutput* newOutput = modelStack->song->createNewAudioOutput();
	if (!newOutput) {
		return false;
	}

	newOutput->cloneFrom((AudioOutput*)output);
	// The learned knobs it cloned: from the song's tick, the table takes them on the app loop; from the app loop (the
	// record or play button beginning linear recording), at once.
	deluge::bridge::cloneOutputMappings(*output, *newOutput, *modelStack->song);

	newOutput->wasCreatedForAutoOverdub = true;
	changeOutput(modelStack, newOutput);

	return true;
}

void AudioClip::processCurrentPos(ModelStackWithTimelineCounter* modelStack, uint32_t ticksSinceLast) {

	Clip::processCurrentPos(modelStack, ticksSinceLast);
	if (modelStack->getTimelineCounter() != this) {
		return;
	}

	// If we have a recorder that's gotten into error/aborted state, but we haven't registered that here yet, do that
	// now. This isn't really the ideal place for this...
	if (recorder && recorder->status == RecorderStatus::ABORTED) {
		abortRecording();
	}

	// If at pos 0, that's the only place where anything really important happens: play the Sample
	// also play it if we're auto extending and we just did that
	if (!lastProcessedPos || (getCurrentlyRecordingLinearly() && lastProcessedPos == nextSampleRestartPos)) {
		// original length is only 0 when recording into arranger, in which case we don't want to loop
		if (getCurrentlyRecordingLinearly() && originalLength != 0) {
			nextSampleRestartPos = lastProcessedPos + originalLength;
			// make sure we come back here later
			if (originalLength < playbackHandler.swungTicksTilNextEvent) {
				playbackHandler.swungTicksTilNextEvent = originalLength;
			}
		}
		// If there is a sample, play it
		if (sampleHolder.audioFile && !((Sample*)sampleHolder.audioFile)->unplayable) {

			guide.sequenceSyncStartedAtTick =
			    playbackHandler.lastSwungTickActioned; // Must do this even if we're going to return due to time
			                                           // stretching being active

			// Obviously if no voiceSample yet, need to reset envelope for first usage. Otherwise,
			// If the envelope's now releasing (e.g. from playback just being stopped and then restarted, e.g. by
			// pressing <> + play), and if not doing a late start (which would cause more sound to start happening after
			// the envelope finishes releasing), then we'd absolutely better reset that envelope because there's no
			// other way any sound's going to come out!
			bool shouldResetEnvelope = !voiceSample
			                           || (((AudioOutput*)output)->envelope.stage() >= Envelope::Stage::Release
			                               && !doingLateStart); // Come to think of it, would doingLateStart ever (or
			                                                    // normally) be true if we're at play pos 0?

			// If already had a VoiceSample, everything's probably all fine...
			if (voiceSample) {

				// But, if it's reading from (or writing to) a cache, we have to manually cut it out right now and tell
				// it to restart, so the new play-through will remain perfectly synced up to this start-tick we're at
				// now.
				if (voiceSample->cache

				    // Or, if no time-stretcher, which also means we're not "fudging" - probably because there was no
				    // pre-margin - then yup we'll wanna force restart now too - because AudioClip VoiceSamples don't
				    // obey their loop points, so it won't have happened otherwise.
				    || !voiceSample->stretching()

				    // Or, if time stretching is on but the "newer" play-head is no longer active - because it's shot
				    // past the end of the waveform, and this waveform didn't have an extra "margin" at the end, then we
				    // want to just cut everything and start from scratch again.
				    || !voiceSample->stretcher->newer_reading()) {

					// Yup, do that unassignment
doUnassignment:
					voiceSample->beenUnassigned(false);
				}

				// Or if none of those several conditions were met...
				else {
					// If here, we know time stretching is on.

					// If no pre-margin, then still do go and do the unassignment and start afresh - cos we'll wanna
					// hear that sharp start-point perfectly rather than just fading into it after a play-head reaches
					// its end
					uint32_t waveformStartByte = ((Sample*)sampleHolder.audioFile)->audioDataStartPosBytes;
					if (sampleControls.isCurrentlyReversed()) {
						waveformStartByte +=
						    ((Sample*)sampleHolder.audioFile)->audioDataLengthBytes
						    - sampleHolder.audioFile->numChannels
						          * ((Sample*)sampleHolder.audioFile)
						                ->byteDepth; // The actual first sample of the waveform in our given direction,
						                             // regardless of our elected start-point
					}
					int32_t numBytesOfPreMarginAvailable =
					    (int32_t)(guide.getBytePosToStartPlayback(true) - waveformStartByte);
					if (sampleControls.isCurrentlyReversed()) {
						numBytesOfPreMarginAvailable = -numBytesOfPreMarginAvailable;
					}
					if (numBytesOfPreMarginAvailable <= 0) {
						goto doUnassignment;
					}

					// If we were "fudging" a time-stretch just to get a free crossfade, then we can now stop doing all
					// of that. (It should automatically stop eventually anyway, but let's be clean and efficient and
					// just kill it now.)
					if (voiceSample->fudging) {
						voiceSample->endTimeStretching();
					}
					// Otherwise, if we're just regular time-stretching (not for mere "fudging" reasons), don't do
					// anything and just get out. The regular time-stretching algorithm takes care of causing playback
					// to jump back to the start of the Sample.

					goto possiblyResetEnvelopeAndGetOut;
				}
			}

			// Otherwise, get a new VoiceSample
			else {
				voiceSample = AudioEngine::solicitVoiceSample();
				if (!voiceSample) {
					return;
				}
			}

			// Ok, get playback all set up
			doingLateStart = false;
			maySetupCache = true;

			setupPlaybackBounds();

			voiceSample->noteOn(&guide, 0, getClusterPriority());
			voiceSample->forAudioClip = true;
			{
				RegionOutcome outcome = voiceSample->setupClusersForInitialPlay(
				    &guide, ((Sample*)sampleHolder.audioFile), 0, false, getClusterPriority());
				// Anything but Ready arms the late-start retry, which covers both remaining outcomes:
				// Loading is a present-but-not-yet-loaded cold cluster (e.g. a just-finalized recording's
				// cluster 0, freshly enqueued but not yet fetched), and Unavailable would otherwise fall
				// through with no valid region. AudioClips do not use VoiceSample::pendingSamplesLate, so
				// this -- not the unison-source deferral -- is their retry path; render()'s
				// attemptLateSampleStart waits for the data either way.
				if (outcome != RegionOutcome::Ready) {
					doingLateStart = true;
				}
			}

possiblyResetEnvelopeAndGetOut:
			if (shouldResetEnvelope) {
				((AudioOutput*)output)->resetEnvelope();
			}
		}
	}
}

// This must only be called if playback is on and this Clip is active!
void AudioClip::resumePlayback(ModelStackWithTimelineCounter* modelStack, bool mayMakeSound) {

#if ALPHA_OR_BETA_VERSION
	if (!playbackHandler.isEitherClockActive() || !modelStack->song->isClipActive(this)) {
		FREEZE_WITH_ERROR("E430");
	}
#endif

	if (!sampleHolder.audioFile || ((Sample*)sampleHolder.audioFile)->unplayable) {
		return;
	}

	// If reading or writing cache, that's not gonna be valid now that we've moved our play position, so gotta stop
	// that.
	if (voiceSample && voiceSample->cache) {
		int32_t priorityRating = getClusterPriority();
		bool success = voiceSample->stopUsingCache(&guide, ((Sample*)sampleHolder.audioFile), priorityRating,
		                                           getLoopingType(modelStack) == LoopType::LowLevel);
		if (!success) {
			unassignVoiceSample(false);
		}
	}

	// For synced time-stretching, that syncing is done by noting what the internal tick count "was" at the start of the
	// Clip, so we work that out here. However, due to the efficient ticking system and the fact that the clip length
	// may have just been reduced, it's possible that this would then give us a result which would indicate that our
	// current play position is actually beyond the length of the Clip. So, we do some wrapping here to ensure that
	// guide.sequenceSyncStartedAtTickTrivialValue is not longer ago (from the "actual" current internal ticket time)
	// than the length of the Clip. Despite the fact that we generally here deal with the positions / counts of the last
	// swung tick, which is why this problem exists in the first place. To be clear, where wrapping occurs,
	// guide.sequenceSyncStartedAtTickTrivialValue will be after the last actioned swung tick.
	int32_t sequenceSyncStartedAtTickTrivialValue = playbackHandler.lastSwungTickActioned - lastProcessedPos;
	int32_t currentInternalTickCount = playbackHandler.getCurrentInternalTickCount();
	int32_t sequenceSyncStartedNumTicksAgo = currentInternalTickCount - sequenceSyncStartedAtTickTrivialValue;
	if (sequenceSyncStartedNumTicksAgo < 0) { // Shouldn't happen
		if (ALPHA_OR_BETA_VERSION) {
			FREEZE_WITH_ERROR("nofg"); // Ron got, Nov 2021. Wait no, he didn't have playback on!
		}
		sequenceSyncStartedNumTicksAgo = 0; // The show must go on
	}
	sequenceSyncStartedNumTicksAgo = (uint32_t)sequenceSyncStartedNumTicksAgo % (uint32_t)loopLength(); // Wrapping
	guide.sequenceSyncStartedAtTick =
	    currentInternalTickCount - sequenceSyncStartedNumTicksAgo; // Finally, we've got our value

	setupPlaybackBounds();
	sampleZoneChanged(modelStack); // Will only do any thing if there is in fact a voiceSample - which is what we want

	if (!mayMakeSound) {
		return;
	}

	// If already time stretching, no need to do anything - that'll take care of the new play-position.
	// Also can only do this if envelope not releasing, which (possibly not anymore since I fixed other bug) it can
	// still be if this is our second quick successive <>+play starting playback partway through Clip
	if (voiceSample && voiceSample->stretching()
	    && ((AudioOutput*)output)->envelope.stage() < Envelope::Stage::Release) {
		return;
	}

	// Ok, get playback all set up
	doingLateStart = true;
	maySetupCache = false;

	// If already had a VoiceSample, we can reuse it
	if (voiceSample) {

		// But we're gonna do a nice quick fade-out first.
		// TODO: probably not super necessary now we've got time-stretching taking care of sorta doing a crossfade,
		// above. We'd only actually need to do any such fade manually if we weren't time-stretching before, and we're
		// also not going to be after (though it'd be hard to predict whether we're going to be after)
		((AudioOutput*)output)->envelope.unconditional_release(Envelope::Stage::FastRelease);
	}

	// Otherwise, get a new VoiceSample
	else {
		voiceSample = AudioEngine::solicitVoiceSample();
		if (!voiceSample) {
			return;
		}

		voiceSample->noteOn(&guide, 0, getClusterPriority());
		voiceSample->forAudioClip = true;
		((AudioOutput*)output)->resetEnvelope();
	}
}

void AudioClip::setupPlaybackBounds() {
	if (sampleHolder.audioFile) {
		int32_t length = getCurrentlyRecordingLinearly() ? originalLength : loopLength();
		guide.sequenceSyncLengthTicks = length;
		guide.setupPlaybackBounds(sampleControls.isCurrentlyReversed());
	}
}

void AudioClip::sampleZoneChanged(ModelStackWithTimelineCounter const* modelStack) {
	if (voiceSample) {

		int32_t priorityRating = getClusterPriority();

		voiceSample->sampleZoneChanged(&guide, ((Sample*)sampleHolder.audioFile), sampleControls.isCurrentlyReversed(),
		                               MarkerType::END, getLoopingType(modelStack), priorityRating, true);
	}
}

int64_t AudioClip::getNumSamplesTilLoop(ModelStackWithTimelineCounter* modelStack) {

	ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(0, nullptr);

	int32_t cutPos = modelStackWithNoteRow->getPosAtWhichPlaybackWillCut();
	int32_t loopPosWithinClip = std::min(cutPos, loopLength());

	int32_t ticksTilLoop = loopPosWithinClip - lastProcessedPos;
	uint32_t loopTime = playbackHandler.getInternalTickTime(playbackHandler.lastSwungTickActioned + ticksTilLoop);
	return loopTime - AudioEngine::audioSampleTimer;
}

void AudioClip::render(ModelStackWithTimelineCounter* modelStack, std::span<deluge::dsp::Q<31>> outputBuffer,
                       int32_t amplitude, int32_t amplitudeIncrement, deluge::dsp::Q<24> pitchAdjust) {

	if (!voiceSample) {
		return;
	}

	Sample* sample = ((Sample*)sampleHolder.audioFile);
	if (sample == nullptr) {
		// A voice sample whose file is gone has nothing to render from. unassignVoiceSampleAndFile() lets both go
		// together; this is the backstop for any path that doesn't
		unassignVoiceSample(false);
		return;
	}

	// The Sample is in SDRAM and always cold by the next render, so start fetching the parts of it that rendering uses
	// before the setup below
	__builtin_prefetch(sample);
	__builtin_prefetch((char*)sample + 32);
	__builtin_prefetch((char*)sample + 64);

	// First, if we're still attempting to do a "late start", see if we can do that (perhaps not if relevant audio data
	// hasn't loaded yet)
	if (doingLateStart && static_cast<AudioOutput*>(this->output)->envelope.stage() < Envelope::Stage::FastRelease) {
		uint64_t numSamplesIn = guide.getSyncedNumSamplesIn();

		LateStartAttemptStatus result = voiceSample->attemptLateSampleStart(&guide, sample, numSamplesIn);
		if (result != LateStartAttemptStatus::SUCCESS) {
			if (result == LateStartAttemptStatus::FAILURE) {
				unassignVoiceSample(false);
			}
			return;
		}

		doingLateStart = false;
	}

	int32_t timeStretchRatio = kMaxSampleValue;
	int32_t phaseIncrement = sampleHolder.neutralPhaseIncrement;

	if (pitchAdjust != deluge::dsp::Q<24>::one()) {
		// The pitch adjust's word is the Q24 ratio the increment scales by
		phaseIncrement = scaled_increment(phaseIncrement, pitchAdjust.raw());
	}

	uint32_t sampleLengthInSamples = sampleHolder.getDurationInSamples(true); // In the sample rate of the file!
	uint32_t clipLengthInSamples =
	    (playbackHandler.getTimePerInternalTickBig() * loopLength()) >> 32; // We haven't rounded... should we?

	// To stop things getting insane, limit to 32x speed
	// if ((sampleLengthInSamples >> 5) > clipLengthInSamples) return false;

	uint64_t requiredSpeedAdjustment =
	    (uint64_t)(((double)((uint64_t)sampleLengthInSamples << 24)) / (double)clipLengthInSamples);

	// If we're squishing time...
	if (sampleControls.pitchAndSpeedAreIndependent) {
		timeStretchRatio = requiredSpeedAdjustment;

		// And if pitch was manually adjusted too (or file's sample rate wasn't 44100kHz, that's fine - counteract that
		// by adjusting the time-stretch amount more
		if (phaseIncrement != kMaxSampleValue) {
			timeStretchRatio = ((uint64_t)timeStretchRatio << 24) / (uint32_t)phaseIncrement;
		}

		// If only the file's sample rate is changing phaseIncrement, playing it back at that speed already keeps it in
		// time, so like an unadjusted 44100kHz file, it doesn't need time-stretching unless it's drifted out of sync.
		// Otherwise every non-44100kHz file would always be time-stretched, even at its original tempo.
		bool pitchManuallyAdjusted =
		    pitchAdjust != deluge::dsp::Q<24>::one() || sampleHolder.transpose || sampleHolder.cents;

		// Or if no manual pitch adjustment...
		if (phaseIncrement == kMaxSampleValue || !pitchManuallyAdjusted) {

			// If we'd only be time-stretching a tiiiny bit (+/- 1 cent)...
			if (timeStretchRatio >= 16661327 && timeStretchRatio < 16893911) {

				// And if playback has stopped or the envelope is doing a fast release before we begin another "late
				// start"...
				if (!playbackHandler.isEitherClockActive() || doingLateStart) {
justDontTimeStretch:
					// We can just not time-stretch... for now, until we end up more out-of-sync later
					timeStretchRatio = kMaxSampleValue;
				}

				// Or...
				else {

					// If we're less than 7.8mS out of sync, then that's another (even more common) reason not to
					// time-stretch
					int32_t numSamplesLaggingBehindSync = guide.getNumSamplesLaggingBehindSync(voiceSample);
					int32_t numSamplesDrift = std::abs(numSamplesLaggingBehindSync);

					if (numSamplesDrift < (sample->sampleRate >> 7)) {
						goto justDontTimeStretch;
					}
					else {
						D_PRINTLN("sync:  %d", numSamplesDrift);
					}
				}
			}
		}
	}

	// Or if we're squishing pitch...
	else {

		// If no prior pitch adjustment, we play back 100% natively, with no pitch shifting / time stretching. Just with
		// pitch / speed changed like speeding/slowing a record
		if (!sampleHolder.transpose && !sampleHolder.cents) {
			phaseIncrement = scaled_increment(phaseIncrement, requiredSpeedAdjustment);

			if (playbackHandler.isEitherClockActive() && !doingLateStart) {
				phaseIncrement = guide.adjustPitchToCorrectDriftFromSync(voiceSample, phaseIncrement);
			}
		}

		// Or if yes prior pitch adjustment, then we'll be pitch shifting / time stretching
		else {
			timeStretchRatio = ((uint64_t)1 << 48) / (uint32_t)phaseIncrement;
			phaseIncrement = scaled_increment(phaseIncrement, requiredSpeedAdjustment);
		}
	}

	int32_t priorityRating = getClusterPriority();

	bool clipWillLoopAtEnd = playbackHandler.playbackState && currentPlaybackMode->willClipLoopAtSomePoint(modelStack);
	// I don't love that this is being called for every AudioClip at every render. This is to determine the "looping"
	// parameter for the call to VoiceSample::render() below. It'd be better to maybe have that just query the
	// currentPlaybackMode when it needs to actually use this info, cos it only occasionally needs it

	bool stillActive;

	// If Clip will loop at end...
	if (clipWillLoopAtEnd) {

		// If no time-stretcher, and not reading cache, we might want to "fudge" to eliminate the click at the loop
		// point (if it's gonna loop)
		if (timeStretchRatio == kMaxSampleValue && !voiceSample->stretching()
		    && (!voiceSample->cache || voiceSample->writingToCache)) {

			// First, see if there is actually any pre-margin at all for us to crossfade to

			int32_t bytesPerSample = sample->byteDepth * sample->numChannels;

			int32_t startByte = sample->audioDataStartPosBytes;
			if (guide.playDirection != 1) {
				startByte += sample->audioDataLengthBytes
				             - bytesPerSample; // The actual first sample of the waveform in our given direction,
				                               // regardless of our elected start-point
			}

			int32_t numBytesOfPreMarginAvailable =
			    (int32_t)(guide.getBytePosToStartPlayback(true) - startByte) * guide.playDirection;

			if (numBytesOfPreMarginAvailable > 0) {

				int64_t numSamplesTilLoop = getNumSamplesTilLoop(modelStack);

				if (numSamplesTilLoop <= kAntiClickCrossfadeLength) {

					int32_t numSamplesOfPreMarginAvailable =
					    (uint32_t)numBytesOfPreMarginAvailable / (uint8_t)bytesPerSample;
					if (phaseIncrement != kMaxSampleValue) {
						numSamplesOfPreMarginAvailable =
						    ((uint64_t)numSamplesOfPreMarginAvailable << 24) / (uint32_t)phaseIncrement;
					}

					if (numSamplesOfPreMarginAvailable > 2) {
						// D_PRINTLN("");
						// D_PRINTLN("might attempt fudge");

						int32_t crossfadeLength = std::min(numSamplesOfPreMarginAvailable, kAntiClickCrossfadeLength);

						// If we're right at the end and it's time to crossfade...
						if (numSamplesTilLoop <= crossfadeLength) {

							// Fudge some time-stretching
							bool success = voiceSample->fudgeTimeStretchingToAvoidClick(
							    sample, &guide, phaseIncrement, numSamplesTilLoop, guide.playDirection, priorityRating);
							if (!success) {
								goto doUnassign;
							}
						}
					}
				}
			}
		}
	}

	// Or if Clip won't loop at any point...
	else {

		// We want to do a fast release *before* the end, to finish right as the end is reached. So that any waveform
		// after the end isn't heard.
		// NOTE: only do this if there actually is some waveform "margin" after the end or before the beginning (if
		// reversed) that we want to avoid hearing. Otherwise just do the release right at the start/end
		if (static_cast<AudioOutput*>(this->output)->envelope.stage() < Envelope::Stage::FastRelease
		    && ((guide.playDirection == 1) ? (sampleHolder.endPos < sample->lengthInSamples)
		                                   : (sampleHolder.startPos != 0))) {

			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(0, nullptr);

			int32_t cutPos = modelStackWithNoteRow->getPosAtWhichPlaybackWillCut();
			if (cutPos < 2147483647) {

				int32_t ticksTilCut = cutPos - lastProcessedPos;
				uint32_t loopTime =
				    playbackHandler.getInternalTickTime(playbackHandler.lastSwungTickActioned + ticksTilCut);
				int32_t timeTilLoop = loopTime - AudioEngine::audioSampleTimer;

				if (timeTilLoop < 1024) {
					static_cast<AudioOutput*>(this->output)
					    ->envelope.unconditional_release(Envelope::Stage::FastRelease,
					                                     8192); // Let's make it extra fast?
				}
			}
		}
	}

	if (maySetupCache) {
		maySetupCache = false;
		// We tell the cache setup that we're *not* looping.
		// We want it to think this, otherwise problems if we've put the end point after the actual waveform end.
		bool everythingOk = voiceSample->possiblySetUpCache(sampleControls.interpolationMode, &guide, phaseIncrement,
		                                                    timeStretchRatio, priorityRating, LoopType::None);
		if (!everythingOk) {
			goto doUnassign;
		}
	}

	{
		LoopType loopingType = getLoopingType(modelStack);

		stillActive = voiceSample->render(&guide, outputBuffer.data(), outputBuffer.size(), sample, sample->numChannels,
		                                  loopingType, phaseIncrement, timeStretchRatio, amplitude, amplitudeIncrement,
		                                  sampleControls.getInterpolationBufferSize(phaseIncrement),
		                                  sampleControls.interpolationMode, priorityRating);
	}

	if (!stillActive) {
doUnassign:
		unassignVoiceSample(false);
	}
}

// Returns the "looping" parameter that gets passed into a lot of functions.
LoopType AudioClip::getLoopingType(ModelStackWithTimelineCounter const* modelStack) {

	// We won't loop at the low level. We may want to loop at time-stretcher level, in the following case (not if the
	// end-point is set to beyond the waveform's length).

	bool shouldLoop = (sampleControls.isCurrentlyReversed()
	                   || sampleHolder.endPos <= ((Sample*)sampleHolder.audioFile)->lengthInSamples)
	                  && currentPlaybackMode->willClipContinuePlayingAtEnd(modelStack);

	return shouldLoop ? LoopType::TimeStretcherLevelIfActive : LoopType::None;

	// ---- This is the old comment / logic we previously had, here
	// Normally we'll loop at the lowest level - but not if user has inserted silence at the end
	// (put the end-pos beyond the end of the Sample)

	// return (sampleControls.isCurrentlyReversed() || sampleHolder.endPos <=
	// ((Sample*)sampleHolder.audioFile)->lengthInSamples);

	// Note that the actual "loop points" don't get obeyed for AudioClips - if any looping happens at the low level,
	// it'll only be at the very end of the waveform if we happen to reach it.
	// But, looping may still happen as normally expected at the stretcher's level...
}

void AudioClip::unassignVoiceSample(bool wontBeUsedAgain) {
	if (voiceSample) {
		// Forget it first. This also runs on the interaction tier, where a render block can come in between any two of
		// these steps: it must find no voice sample, not one that is half torn down or already back in the pool (which
		// it would render through, and then hand back a second time). The section orders the clear before the teardown:
		// a plain store could be sunk past the inlined teardown below.
		VoiceSample* departing = nullptr;
		{
			AudioExcludedSection section;
			departing = std::exchange(voiceSample, nullptr);
		}
		// The render gives up a voice sample whose clip has lost its file: it may have taken this one first.
		if (departing == nullptr) {
			return;
		}
		departing->beenUnassigned(wontBeUsedAgain);
		AudioEngine::voiceSampleUnassigned(departing);
	}
}

void AudioClip::unassignVoiceSampleAndFile(bool wontBeUsedAgain) {
	// Both go under one tick hold. Between them a render block at the loop start would find the file still set and
	// start a new voice sample from it, then render that voice through the null file. A hold, not an exclusion:
	// letting the file go releases its clusters.
	AudioEngine::AudioTickHold hold;
	unassignVoiceSample(wontBeUsedAgain);
	sampleHolder.setAudioFile(nullptr);
}

void AudioClip::expectNoFurtherTicks(Song* song, bool actuallySoundChange) {

	// If it's actually another Clip, that we're recording into the arranger...
	if (output->getActiveClip() && output->getActiveClip()->beingRecordedFromClip == this) {
		output->getActiveClip()->expectNoFurtherTicks(song, actuallySoundChange);
		return;
	}

	if (voiceSample) {
		if (actuallySoundChange) {

			// Fix only added for bug / crash discovered in Feb 2021!
			if (doingLateStart) {
				// If waiting to do a late start, and we're not waiting for a past bit to fade out, well there's no
				// sound right now, so just cut out.
				if (((AudioOutput*)output)->envelope.stage() < Envelope::Stage::FastRelease) {
					unassignVoiceSample(false);
				}

				// Or if we were planning to do a late start as soon as the current sound fades out, then just abandon
				// the late start, but keep doing the fade
				else {
					doingLateStart = false;
				}
			}
			else {
				// Or normal case - do a fade when we weren't going to before. And no late start is or was happening.
				((AudioOutput*)output)->envelope.unconditional_release(Envelope::Stage::FastRelease);
			}
		}
	}

	if (recorder) {
		abortRecording();
	}
}

// May change the TimelineCounter in the modelStack if new Clip got created
void AudioClip::posReachedEnd(ModelStackWithTimelineCounter* modelStack) {

	if (!isEmpty()) {}

	Clip::posReachedEnd(modelStack);

	// If recording from session to arranger...
	if (playbackHandler.recording == RecordingMode::ARRANGEMENT && isArrangementOnlyClip()) {

		D_PRINTLN("");
		D_PRINTLN("AudioClip::posReachedEnd, at pos:  %d", playbackHandler.getActualArrangementRecordPos());

		if (!deluge::channel::has_made_clip_room()) {
			return;
		}
		if (!deluge::channel::has_take_room(*output)) {
			return; // the take's working copy is full: this take plays on, its instance open (counted)
		}

		// The next take is the spare the interaction tier cloned from the source, its lanes published: the render
		// makes no clip and no param collection
		AudioClip* newClip = spare.exchange(nullptr, std::memory_order_acq_rel);
		if (newClip == nullptr) {
			// This take plays on, its instance still open: the next loop end closes it at the length it played to
			deluge::modulation::noteAudioSpareMissed();
			return;
		}
		modelStack->setTimelineCounter(newClip);

		int32_t arrangementRecordPos = playbackHandler.getActualArrangementRecordPos();

		newClip->beingRecordedFromClip = beingRecordedFromClip;
		beingRecordedFromClip = nullptr;

		newClip->setSection(255);

		// Pending until the next commit hands it to the model (room checked above)
		(void)deluge::channel::note_made_clip(*newClip, deluge::model::ClipList::ARRANGEMENT_ONLY, 0,
		                                      deluge::channel::MadeKind::TAKE);

		// The next take's instance begins here, closing the one being recorded to (room checked above)
		(void)deluge::channel::begin_take_instance(*output, *newClip, arrangementRecordPos, loopLength());

		newClip->activeIfNoSolo = false; // And now, we want it to actually be false
		// The next take plays on as this one played: every played value, not only the overrides
		deluge::players::TrackPlayer& player = static_cast<AudioOutput*>(output)->track_player();
		const deluge::players::TrackPlayer::Kept played = player.kept();
		output->setActiveClip(modelStack, PgmChangeSend::NEVER);

		newClip->setPos(modelStack, 0, false); // Tell it to *not* use "live pos"

		const int32_t lost = player.keep(played);
#if ALPHA_OR_BETA_VERSION
		deluge::players::playerTakeLoops++;
		deluge::players::playerTakeLoopChanges += static_cast<uint32_t>(lost);
#else
		(void)lost;
#endif
	}
}

// Can assume there always was an old Output to begin with
// Does not dispose of the old Output - the caller has to do this
void AudioClip::detachFromOutput(ModelStackWithTimelineCounter* modelStack, bool shouldRememberDrumNames,
                                 bool shouldDeleteEmptyNoteRowsAtEitherEnd, bool shouldRetainLinksToOutput,
                                 bool keepNoteRowsWithMIDIInput, bool shouldGrabMidiCommands,
                                 bool shouldBackUpExpressionParamsToo) {
	detachAudioClipFromOutput(modelStack->song, shouldRetainLinksToOutput);
}

void AudioClip::detachAudioClipFromOutput(Song* song, bool shouldRetainLinksToOutput, bool shouldTakeParamManagerWith) {
	// detaching from output, so don't need it anymore
	unassignVoiceSample(true);

	if (isActiveOnOutput()) {
		output->detachActiveClip(song);
	}

	// Normal case, where we're leaving ParamManager behind with old Output
	if (!shouldTakeParamManagerWith) {
doNormal:
		deluge::bridge::park_params(*song, output, *this, paramManager); // its lanes stay in the model, by the clip
	}

	// Or, special case where we're keeping the ParamManager
	else {

		// If our ParamManager was the only one that the old Output had, we have to clone it
		if (output->clipless_params() == nullptr && !song->getClipWithOutput(output, false, this)) {

			ParamManagerForTimeline newParamManager;
			Error error = newParamManager.cloneParamCollectionsFrom(&paramManager, true);
			if (error != Error::NONE) {
				goto doNormal; // If out of RAM, leave ParamManager behind
			}

			output->clipless_slot().receive(newParamManager); // the old track's clipless set, its own copy
			deluge::bridge::bind_clipless(*song, output);
			// Obscure bug fixed, Oct 2022. Previously, we filed it away under not just the AudioOutput, but also
			// this Clip. Perhaps that's still theoretically what we'd like to do? But, it caused an E170 because when
			// we do a song swap and call Song::deleteSoundsWhichWontSound(), that calls
			// deleteAllBackedUpParamManagersWithClips(), which would then delete this ParamManager here, because we
			// gave it a Clip. But it's actually still needed by the associated AudioOutput.
		}
	}

	if (!shouldRetainLinksToOutput) {
		output = nullptr;
		deluge::bridge::mark_topology_dirty();
	}
}

int64_t AudioClip::getSamplesFromTicks(int32_t ticks) {
	if (recorder) {
		return playbackHandler.getTimePerInternalTickFloat() * ticks;
	}
	else {
		int32_t length = getCurrentlyRecordingLinearly() ? originalLength : loopLength();
		return (int64_t)ticks * sampleHolder.getDurationInSamples(true)
		       / length; // Yup, ticks could be negative, and so could the result
	}
}

// Only call this if you know there's a Sample
void AudioClip::getScrollAndZoomInSamples(int32_t xScroll, int32_t xZoom, int64_t* xScrollSamples,
                                          int64_t* xZoomSamples) {

	// Tempoless or arranger recording
	if (recorder && (!playbackHandler.isEitherClockActive() || currentPlaybackMode == &arrangement)) {
		*xScrollSamples = recorder->sample->fileLoopStartSamples;
		int32_t numSamplesCapturedPastLoopStart = recorder->numSamplesCaptured - *xScrollSamples;
		*xZoomSamples = (numSamplesCapturedPastLoopStart < kDisplayWidth)
		                    ? 1
		                    : numSamplesCapturedPastLoopStart >> kDisplayWidthMagnitude;
	}

	// Or, normal...
	else {
		*xZoomSamples = getSamplesFromTicks(xZoom);

		int64_t xScrollSamplesWithinZone = getSamplesFromTicks(xScroll);

		if (sampleControls.isCurrentlyReversed()) {
			*xScrollSamples =
			    sampleHolder.getEndPos(true) - xScrollSamplesWithinZone - (*xZoomSamples << kDisplayWidthMagnitude);
		}
		else {
			int64_t sampleStartPos = recorder ? recorder->sample->fileLoopStartSamples : sampleHolder.startPos;
			*xScrollSamples = xScrollSamplesWithinZone + sampleStartPos;
		}
	}
}

// Returns false if some of the waveform is still waiting on the card, so the row should be rendered again later
bool AudioClip::renderAsSingleRow(ModelStackWithTimelineCounter* modelStack, TimelineView* editorScreen,
                                  int32_t xScroll, uint32_t xZoom, RGB* image, uint8_t occupancyMask[],
                                  bool addUndefinedArea, int32_t noteRowIndexStart, int32_t noteRowIndexEnd,
                                  int32_t xStart, int32_t xEnd, bool allowBlur, bool drawRepeats) {

	// D_PRINTLN("AudioClip::renderAsSingleRow");

	Sample* sample;
	if (recorder) {
		sample = ((recorder->status == RecorderStatus::ABORTED || recorder->reachedMaxFileSize) ? nullptr
		                                                                                        : recorder->sample);
	}
	else {
		sample = ((Sample*)sampleHolder.audioFile);
	}

	bool success = true;

	if (sample) {

		int64_t xScrollSamples;
		int64_t xZoomSamples;

		getScrollAndZoomInSamples(xScroll, xZoom, &xScrollSamples, &xZoomSamples);

		RGB rgb = getColour();

		success = waveformRenderer.renderAsSingleRow(sample, xScrollSamples, xZoomSamples, image, recorder, rgb,
		                                             sampleControls.isCurrentlyReversed(), xStart, xEnd);
	}

	else {
		Clip::renderAsSingleRow(modelStack, editorScreen, xScroll, xZoom, image, occupancyMask, addUndefinedArea,
		                        noteRowIndexStart, noteRowIndexEnd, xStart, xEnd, allowBlur, drawRepeats);
	}

	if (addUndefinedArea) {
		drawUndefinedArea(xScroll, xZoom, loopLength(), image, occupancyMask, kDisplayWidth, editorScreen, false);
	}

	return success;
}

// Attack is DOM-owned: the accessor reads/writes docAudioClip_ directly (no engine copy).
// Bound for the whole clip lifetime (ctor→dtor), so an unbound record here is a logic error, not a runtime state.
int32_t AudioClip::attack() const {
	if (docAudioClip_ == nullptr) {
		FREEZE_WITH_ERROR("AC4A");
	}
	return docAudioClip_->attack;
}
void AudioClip::setAttack(int32_t value) {
	if (docAudioClip_ == nullptr) {
		FREEZE_WITH_ERROR("AC4A");
	}
	docAudioClip_->attack = value;
}

// Voice priority is DOM-owned: the accessor reads/writes docAudioClip_ directly (no engine copy).
// Bound for the whole clip lifetime (ctor→dtor), so an unbound record here is a logic error, not a runtime state.
VoicePriority AudioClip::voicePriority() const {
	if (docAudioClip_ == nullptr) {
		FREEZE_WITH_ERROR("AC4P");
	}
	return docAudioClip_->voice_priority;
}
// Voice::priority_rating() puts the VoicePriority in the top two bits, with at least one active Voice counted below
// them, so leaving the rest zero loads our Clusters ahead of every Voice of the same VoicePriority, but behind Voices
// of a higher one.
int32_t AudioClip::getClusterPriority() const {
	return static_cast<int32_t>(static_cast<uint32_t>(3 - util::to_underlying(voicePriority())) << 30);
}

void AudioClip::setVoicePriority(VoicePriority value) {
	if (docAudioClip_ == nullptr) {
		FREEZE_WITH_ERROR("AC4P");
	}
	docAudioClip_->voice_priority = value;
}

// SampleControls descriptor fields are DOM-owned with `sampleControls` kept as a derived render cache.
// Each setter writes the authoritative record AND re-seeds the cache; render keeps reading the cache directly.
void AudioClip::setInterpolationMode(InterpolationMode mode) {
	if (docAudioClip_ == nullptr) {
		FREEZE_WITH_ERROR("AC4S");
	}
	docAudioClip_->interpolation_mode = mode;
	sampleControls.interpolationMode = mode;
}
void AudioClip::setPitchAndSpeedIndependent(bool independent) {
	if (docAudioClip_ == nullptr) {
		FREEZE_WITH_ERROR("AC4S");
	}
	docAudioClip_->pitch_and_speed_independent = independent;
	sampleControls.pitchAndSpeedAreIndependent = independent;
}
void AudioClip::setReversed(bool reversed) {
	if (docAudioClip_ == nullptr) {
		FREEZE_WITH_ERROR("AC4S");
	}
	docAudioClip_->reversed = reversed;
	sampleControls.reversed = reversed;
}

// sampleHolder/overdubs model setters. Each writes the authoritative record AND the engine cache; no reload here
// (callers that need a reload do it themselves).
void AudioClip::claimFromPlaybackStart() {
	if (sampleHolder.audioFile != nullptr) {
		// Never block the UI on a card read: enqueue, as a clip shift does
		sampleHolder.claimClusterReasons(sampleControls.isCurrentlyReversed(), CLUSTER_ENQUEUE);
	}
}

void AudioClip::setSampleStartPos(uint64_t value) {
	if (docAudioClip_ == nullptr) {
		FREEZE_WITH_ERROR("AC4H");
	}
	docAudioClip_->start_pos = value;
	sampleHolder.startPos = value;
}
void AudioClip::setSampleEndPos(uint64_t value) {
	if (docAudioClip_ == nullptr) {
		FREEZE_WITH_ERROR("AC4H");
	}
	docAudioClip_->end_pos = value;
	sampleHolder.endPos = value;
}
void AudioClip::setSampleFilePath(const char* value) {
	if (docAudioClip_ == nullptr) {
		FREEZE_WITH_ERROR("AC4H");
	}
	docAudioClip_->file_path = value;
	sampleHolder.filePath = value;
}
void AudioClip::setSampleTranspose(int32_t value) {
	if (docAudioClip_ == nullptr) {
		FREEZE_WITH_ERROR("AC4H");
	}
	docAudioClip_->transpose = value;
	sampleHolder.transpose = value;
}
void AudioClip::setSampleCents(int32_t value) {
	if (docAudioClip_ == nullptr) {
		FREEZE_WITH_ERROR("AC4H");
	}
	docAudioClip_->cents = value;
	sampleHolder.cents = value;
}
void AudioClip::setOverdubsShouldCloneOutput(bool value) {
	if (docAudioClip_ == nullptr) {
		FREEZE_WITH_ERROR("AC4H");
	}
	docAudioClip_->overdubs_should_clone = value;
	overdubsShouldCloneOutput = value;
}

// Reflect the resolved sample window from the engine cache into the record at the end of a sample-load gesture.
// `loadFile`/`setAudioFile` derive filePath/startPos/endPos onto the sampleHolder cache but never touch
// docAudioClip_; save reads the record, so without this reflection a browse-load or recording-finish would persist a
// stale/empty sample. file_path is resolved as audioFile ? audioFile->filePath : filePath.
void AudioClip::syncSampleRecordFromEngine() {
	if (docAudioClip_ == nullptr) {
		return;
	}
	docAudioClip_->file_path = sampleHolder.audioFile ? sampleHolder.audioFile->filePath : sampleHolder.filePath;
	docAudioClip_->start_pos = sampleHolder.startPos;
	docAudioClip_->end_pos = sampleHolder.endPos;
}

// Seed the engine's runtime caches from the authoritative DocAudioClip.
// Called at construction (from the model defaults) and after the DOM-first load parse. Seeds the sampleHolder +
// SampleControls render caches; the DOM-owned cold scalars (attack, voice_priority) have no cache and read the record
// directly via their accessors. All AudioClip persistent fields are DOM-authoritative and save reads the record
// directly.
void AudioClip::deriveEngineFromDoc() {
	if (docAudioClip_ == nullptr) {
		return;
	}
	const deluge::project::DocAudioClip& d = *docAudioClip_;
	sampleHolder.filePath = d.file_path;
	sampleHolder.startPos = d.start_pos;
	sampleHolder.endPos = d.end_pos;
	sampleHolder.transpose = d.transpose;
	sampleHolder.cents = d.cents;
	sampleControls.interpolationMode = d.interpolation_mode;
	sampleControls.pitchAndSpeedAreIndependent = d.pitch_and_speed_independent;
	sampleControls.reversed = d.reversed;
	// attack + voice_priority are DOM-owned: read directly via attack()/voicePriority(), no engine cache to seed.
	overdubsShouldCloneOutput = d.overdubs_should_clone;
}

void AudioClip::writeDataToFile(Serializer& writer, Song* song) {

	// Every persistent AudioClip field is DOM-authoritative and read straight from docAudioClip_ below.
	writer.writeAttribute("clipName", docClip_->name.c_str());
	writer.writeAttribute("trackName", output->name.c_str());

	writer.writeAttribute("filePath", docAudioClip_->file_path.c_str());
	writer.writeAttribute("startSamplePos", docAudioClip_->start_pos);
	writer.writeAttribute("endSamplePos", docAudioClip_->end_pos);
	// The SampleControls descriptor fields read from the authoritative record, not the engine cache. `reversed` here
	// is the stored value (docAudioClip_->reversed); for an AudioClip invertReversed is only ever false
	// (Voice/Sound/arp toggle it for sound sources, never clips), so this equals isCurrentlyReversed().
	writer.writeAttribute("pitchSpeedIndependent", docAudioClip_->pitch_and_speed_independent);
	if (docAudioClip_->interpolation_mode == InterpolationMode::Linear) {
		writer.writeAttribute("linearInterpolation", 1);
	}
	if (docAudioClip_->reversed) {
		writer.writeAttribute("reversed", 1);
	}
	writer.writeAttribute("attack", attack());
	writer.writeAttribute("priority", util::to_underlying(voicePriority()));

	if (docAudioClip_->transpose) {
		writer.writeAttribute("transpose", docAudioClip_->transpose);
	}
	if (docAudioClip_->cents) {
		writer.writeAttribute("cents", docAudioClip_->cents);
	}

	writer.writeAttribute("overdubsShouldCloneAudioTrack", docAudioClip_->overdubs_should_clone);

	if (onAutomationClipView) {
		writer.writeAttribute("onAutomationInstrumentClipView", 1);
	}
	if (const std::optional<deluge::bridge::RuntimeParam> selected = deluge::bridge::selectionPairOf(selectedParam)) {
		writer.writeAttribute(deluge::bridge::kSelectionIdAttribute, selected->index);
		writer.writeAttribute(deluge::bridge::kSelectionKindAttribute, util::to_underlying(selected->kind));
		writer.writeAttribute("lastSelectedParamShortcutX", lastSelectedParamShortcutX);
		writer.writeAttribute("lastSelectedParamShortcutY", lastSelectedParamShortcutY);
		writer.writeAttribute("lastSelectedParamArrayPosition", lastSelectedParamArrayPosition);
	}

	Clip::writeDataToFile(writer, song);

	writer.writeOpeningTagEnd();

	Clip::writeMidiCommandsToFile(writer, song);

	writer.writeOpeningTagBeginning("params");
	forgetStaleTimedMainKeys();
	deluge::model::writeMainKeys(writer, docClip_->extras, deluge::project::MainKeyHome::Params, kClipParamsKey);
	deluge::model::writeGlobalParamAttributes(writer, &paramManager, true);
	writer.writeOpeningTagEnd();
	deluge::model::writeGlobalParamTags(writer, &paramManager, true);
	writer.writeClosingTag("params");
}

Error AudioClip::readFromFile(Deserializer& reader, Song* song) {
	const deluge::project::LaneWriteScope load_scope{deluge::project::LaneWrite::Load}; // a read: no history holds it

	Error error;

	if (false) {
ramError:
		error = Error::INSUFFICIENT_RAM;

someError:
		return error;
	}

	char const* tagName;

	// loopLength is read (readClipsFromFile) before this runs; bound automation reads by it (length is always
	// written before any automation). 0 (absent) -> the max.
	int32_t readAutomationUpToPos = loopLength() > 0 ? loopLength() : kMaxSequenceLength;

	reader.match('{'); // descend into the clip object -- required for JSON (a no-op in XML, where the
	                   // element is entered implicitly); mirrors InstrumentClip::readFromFile.
	while (*(tagName = reader.readNextTagOrAttributeName())) {

		if (!strcmp(tagName, "clipName")) {
			reader.readTagOrAttributeValueString(name);
			setName(name);
		}

		else if (!strcmp(tagName, "trackName")) {
			reader.readTagOrAttributeValueString(outputNameWhileLoading);
		}

		// The descriptor is read DOM-first into the DocAudioClip; the engine runtime cache is derived from
		// it after the parse loop (deriveEngineFromDoc, below). trackName stays an engine-side load local.
		else if (!strcmp(tagName, "filePath")) {
			reader.readTagOrAttributeValueString(docAudioClip_->file_path);
		}

		else if (!strcmp(tagName, "overdubsShouldCloneAudioTrack")) {
			docAudioClip_->overdubs_should_clone = reader.readTagOrAttributeValueInt();
		}

		else if (!strcmp(tagName, "startSamplePos")) {
			docAudioClip_->start_pos = reader.readTagOrAttributeValueInt();
		}

		else if (!strcmp(tagName, "endSamplePos")) {
			docAudioClip_->end_pos = reader.readTagOrAttributeValueInt();
		}

		else if (!strcmp(tagName, "pitchSpeedIndependent")) {
			docAudioClip_->pitch_and_speed_independent = reader.readTagOrAttributeValueInt();
		}

		else if (!strcmp(tagName, "linearInterpolation")) {
			if (reader.readTagOrAttributeValueInt()) {
				docAudioClip_->interpolation_mode = InterpolationMode::Linear;
			}
		}

		else if (!strcmp(tagName, "attack")) {
			docAudioClip_->attack = reader.readTagOrAttributeValueInt();
		}

		else if (!strcmp(tagName, "priority")) {
			docAudioClip_->voice_priority = static_cast<VoicePriority>(reader.readTagOrAttributeValueInt());
		}

		else if (!strcmp(tagName, "reversed")) {
			docAudioClip_->reversed = reader.readTagOrAttributeValueInt();
		}

		else if (!strcmp(tagName, "transpose")) {
			docAudioClip_->transpose = reader.readTagOrAttributeValueInt();
		}

		else if (!strcmp(tagName, "cents")) {
			docAudioClip_->cents = reader.readTagOrAttributeValueInt();
		}

		else if (!strcmp(tagName, "params")) {
			deluge::model::keepParamSetKeys(reader, docClip_->extras, kClipParamsKey);
			mainKeysRead();
			paramManager.setupUnpatched();
			deluge::model::initGlobalParams(&paramManager);
			// Read the <params> block DOM-first so the store holds the authoritative base, not just the
			// nodes (initGlobalParams wrote the defaults straight into the store).
			reader.match('{'); // descend into the params object (needed for JSON; no-op in XML), as InstrumentClip does
			deluge::model::readGlobalParamsDomFirst(reader, &paramManager, readAutomationUpToPos);
			reader.match('}');
		}

		// The shared view-state (onAutomationInstrumentClipView, lastSelectedParam*) is read in
		// Clip::readShellFromTree; base-clip tags in Song::readClipsFromFile.
		// Anything not handled above falls through to the reader.exitTag() below.

		reader.exitTag();
	}

	reader.match('}'); // close the clip object (balances the match('{') above; a no-op in XML).

	deriveEngineFromDoc(); // the descriptor was read DOM-first; seed the engine runtime cache from it.
	return Error::NONE;
}

Error AudioClip::claimOutput(ModelStackWithTimelineCounter* modelStack) {

	output = modelStack->song->getAudioOutputFromName(outputNameWhileLoading.c_str());

	if (!output) {
		return Error::FILE_CORRUPTED;
	}

	return Error::NONE;
}

void AudioClip::loadSample(bool mayActuallyReadFile, deluge::storage::AudioLoadContext* context) {
	deluge::storage::BlockingSampleLoad load{mayActuallyReadFile, context};
	(void)walkSampleDemands(load);
}

deluge::storage::Walk AudioClip::walkSampleDemands(deluge::storage::SampleLoadVisitor& visitor) {
	visitor.demand({.holder = &sampleHolder,
	                .reversed = sampleControls.isCurrentlyReversed(),
	                .clusterLoadInstruction = CLUSTER_ENQUEUE,
	                .makeWaveTableWorkAtAllCosts = false,
	                .clipToName = this});
	return deluge::storage::Walk::Continue;
}

// Keeps same ParamManager
Error AudioClip::changeOutput(ModelStackWithTimelineCounter* modelStack, Output* newOutput) {
	detachAudioClipFromOutput(modelStack->song, false, true);

	return setOutput(modelStack, newOutput);
}

Error AudioClip::setOutput(ModelStackWithTimelineCounter* modelStack, Output* newOutput,
                           AudioClip* favourClipForCloningParamManager) {
	output = newOutput;
	deluge::bridge::mark_topology_dirty();
	Error error = solicitParamManager(modelStack->song, nullptr, favourClipForCloningParamManager);
	if (error != Error::NONE) {
		return error;
	}

	// Bind the (freshly set up / cloned-from-favour) unpatched params to a DOM store. bindDomStore is
	// idempotent, so a manager built from the model (already bound to its lanes)
	// is left untouched.
	if (paramManager.containsAnyMainParamCollections()) {
		paramManager.getUnpatchedParamSet()->bindDomStore();
	}

	outputChanged(modelStack, newOutput);
	deluge::bridge::bind_clip_to_tree(modelStack->song->project, *this);

	return Error::NONE;
}

RGB AudioClip::getColour() {
	return RGB::fromHuePastel(colourOffset() * -8 / 3);
}

void AudioClip::quantizeLengthForArrangementRecording(ModelStackWithTimelineCounter* modelStack,
                                                      int32_t lengthSoFarInternalTicks, uint32_t timeRemainder,
                                                      int32_t suggestedLength, int32_t alternativeLongerLength) {

	double numTicksDone =
	    (double)lengthSoFarInternalTicks + (double)timeRemainder / playbackHandler.getTimePerInternalTickFloat();

	double samplesPerTick = (double)sampleHolder.getDurationInSamples(true) / numTicksDone;

	setSampleEndPos(sampleHolder.startPos + samplesPerTick * suggestedLength + 0.5); // Rounds it

	int32_t oldLength = loopLength();
	setLoopLength(suggestedLength);
	originalLength = loopLength();
	lengthChanged(modelStack, oldLength, nullptr);
}

bool AudioClip::currentlyScrollableAndZoomable() {
	bool shouldLock = (getCurrentlyRecordingLinearly()
	                   && (!playbackHandler.isEitherClockActive() || currentPlaybackMode == &arrangement));
	return !shouldLock;
}

void AudioClip::clear(Action* action, ModelStackWithTimelineCounter* modelStack, bool clearAutomation,
                      bool clearSequenceAndMPE) {
	Clip::clear(action, modelStack, clearAutomation, clearSequenceAndMPE);

	// if clearSequenceAndMPE is true, clear sample
	if (clearSequenceAndMPE) {
		// If recording, stop that - but only if we're not doing tempoless recording
		if (recorder) {
			if (!playbackHandler.isEitherClockActive()) {
				abortRecording();
			}
		}
		// with overdubs these could both be true
		clearSample(action);
	}
}

void AudioClip::clearSample(Action* action) {
	if (!sampleHolder.audioFile) {
		return;
	}

	// we're not actually deleting the song, but we don't want to keep this sample cached since we can't get it
	// back anyway
	if (action) {
		// Must happen first: it records the path and end the clip has now
		action->recordAudioClipSampleChange(this);
	}

	unassignVoiceSampleAndFile(true);
	setSampleFilePath("");
	setName("");

	// Now that the clip is empty, deactivate it so a looper doesn't sit active-but-empty (which never re-arms
	// to record, since Song::getClipWithOutputAboutToBeginLinearRecording requires the clip to be inactive). A
	// fresh empty clip is inactive, so this matches "should be the same as an empty clip". Mirrors the
	// undo-revert behaviour in ConsequenceAudioClipSetSample::revert. Guarded on `action` to skip the call from
	// finishLinearRecording, which is about to set a new sample.
	if (action && playbackHandler.playbackState && playbackHandler.recording == RecordingMode::NORMAL) {
		activeIfNoSolo = false;
	}
}

bool AudioClip::getCurrentlyRecordingLinearly() {
	return recorder;
}

void AudioClip::setPos(ModelStackWithTimelineCounter* modelStack, int32_t newPos, bool useActualPosForParamManagers) {

	Clip::setPos(modelStack, newPos, useActualPosForParamManagers);

	setPosForParamManagers(modelStack, useActualPosForParamManagers);
}

bool AudioClip::shiftHorizontally(ModelStackWithTimelineCounter* modelStack, int32_t amount, bool shiftAutomation,
                                  bool shiftSequenceAndMPE) {
	// the following code iterates through all param collections and shifts automation and MPE separately
	// automation only gets shifted if shiftAutomation is true
	// MPE only gets shifted if shiftSequenceAndMPE is true
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);

	if (paramManager.containsAnyParamCollectionsIncludingExpression()) {
		ParamCollectionSummary* summary = paramManager.summaries;

		int32_t i = 0;

		while (summary->paramCollection) {

			ModelStackWithParamCollection* modelStackWithParamCollection =
			    modelStackWithThreeMainThings->addParamCollection(summary->paramCollection, summary);

			// Special case for MPE only - not even "mono" / Clip-level expression.
			if (i == paramManager.getExpressionParamSetOffset()) {
				if (shiftSequenceAndMPE) {
					((ExpressionParamSet*)summary->paramCollection)
					    ->shiftHorizontally(modelStackWithParamCollection, amount, loopLength());
				}
			}

			// Normal case (non MPE automation)
			else {
				if (shiftAutomation) {
					summary->paramCollection->shiftHorizontally(modelStackWithParamCollection, amount, loopLength());
				}
			}
			summary++;
			i++;
		}
	}

	// if shiftSequenceAndMPE is true, shift sample
	if (shiftSequenceAndMPE) {
		// No horizontal shift when recording
		if (recorder) {
			return false;
		}

		// No horizontal shift when no sample is loaded
		if (!sampleHolder.audioFile) {
			return false;
		}

		int64_t newStartPos = int64_t(sampleHolder.startPos) - getSamplesFromTicks(amount);
		uint64_t sampleLength = ((Sample*)sampleHolder.audioFile)->lengthInSamples;

		if (newStartPos < 0 || newStartPos > sampleLength) {
			return false;
		}

		uint64_t length = sampleHolder.endPos - sampleHolder.startPos;

		// Stop the clip if it is playing
		bool active = (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(this) && voiceSample);
		unassignVoiceSample(false);

		setSampleStartPos(newStartPos);
		setSampleEndPos(newStartPos + length);

		// Clip-shift prefetch must never block the UI on a card read — enqueue and let the loader
		// fill it. Playback tolerates a not-yet-loaded cluster (same as the realtime path).
		sampleHolder.claimClusterReasons(sampleControls.isCurrentlyReversed(), CLUSTER_ENQUEUE);

		if (active) {
			deluge::playback::MoveSection section{"AudioClip::shiftHorizontally"};
			expectEvent();
			reGetParameterAutomation(modelStack);

			// Resume the clip if it was playing before
			getCurrentClip()->resumePlayback(modelStack, true);
		}
		return true;
	}
	return false;
}

uint64_t AudioClip::getCullImmunity() {
	uint32_t distanceFromEnd = loopLength() - getLivePos();
	// We're gonna cull time-stretching ones first
	bool doingTimeStretching = (voiceSample && voiceSample->stretching());
	return ((uint64_t)voicePriority() << 33) + ((uint64_t)!doingTimeStretching << 32) + distanceFromEnd;
}

ParamManagerForTimeline* AudioClip::getCurrentParamManager() {
	return &paramManager;
}

bool AudioClip::isEmpty(bool displayPopup) {
	if (sampleHolder.audioFile) {
		return false;
	}
	return true;
}
