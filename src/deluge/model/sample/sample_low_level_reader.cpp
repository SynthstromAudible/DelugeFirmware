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

#include "model/sample/sample_low_level_reader.h"
#include "definitions_cxx.hpp"
#include "dsp/interpolate/interpolate.h"
#include "dsp/sample_reading.h"
#include "dsp/stereo_sample.h"
#include "dsp/timestretch/time_stretcher.h"
#include "hid/display/display.h"
#include "io/debug/log.h"
#include "model/sample/sample.h"
#include "model/voice/voice.h"
#include "model/voice/voice_sample_playback_guide.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"

void SampleLowLevelReader::unassignAllReasons(bool wontBeUsedAgain) {
	for (int32_t l = 0; l < kNumClustersLoadedAhead; l++) {
		if (clusters[l] != nullptr) {
			audioFileManager.removeReasonFromCluster(*clusters[l], "E027", wontBeUsedAgain);
			clusters[l] = nullptr;
		}
	}
}

// Relative to audio file start, including WAV file header.
// May return negative number - I think particularly if we're going in reversed and just cancelled reading from cache
int32_t SampleLowLevelReader::getPlayByteLowLevel(Sample* sample, SamplePlaybackGuide* guide,
                                                  bool compensateForInterpolationBuffer) {
	if (clusters[0] != nullptr) {
		uint32_t withinCluster = (uint32_t)currentPlayPos - (uint32_t)&clusters[0]->data + 4
		                         - sample->byteDepth; // Remove deliberate misalignment

		if (compensateForInterpolationBuffer && interpolationBufferSizeLastTime) {
			int32_t extraSamples = -(interpolationBufferSizeLastTime >> 1);
			// if (oscPos >= 8388608) extraSamples++; // This would be good, but we go one better and just copy this to
			// the new hop, in time stretching
			withinCluster += extraSamples * sample->numChannels * sample->byteDepth * guide->playDirection;
		}
		return (clusters[0]->clusterIndex << Cluster::size_magnitude) + withinCluster;
	}
	// Hopefully this won't go negative, cos we're returning as unsigned...
	return (int32_t)guide->endPlaybackAtByte + (int32_t)(uint32_t)currentPlayPos * guide->playDirection;
}

void SampleLowLevelReader::setupForPlayPosMovedIntoNewCluster(SamplePlaybackGuide* guide, Sample* sample,
                                                              int32_t bytePosWithinNewCluster, int32_t byteDepth) {

#if ALPHA_OR_BETA_VERSION
	if (clusters[0] == nullptr) {
		FREEZE_WITH_ERROR("i022");
	}
#endif

	// Ok, now we've just moved the play-pos into a new Cluster, so do some setting up for that
	currentPlayPos = clusters[0]->data + bytePosWithinNewCluster;

	setupReassessmentLocation(guide, sample);
}

void SampleLowLevelReader::misalignPlaybackParameters(Sample* sample) {
	reassessmentLocation = reassessmentLocation - 4 + sample->byteDepth;
	clusterStartLocation = clusterStartLocation - 4 + sample->byteDepth;
	currentPlayPos = currentPlayPos - 4 + sample->byteDepth;
}

void SampleLowLevelReader::realignPlaybackParameters(Sample* sample) {
	reassessmentLocation = reassessmentLocation + 4 - sample->byteDepth;
	currentPlayPos = currentPlayPos + 4 - sample->byteDepth;
}

// Returns false if fail, which can happen if we've actually ended up past the finalClusterIndex cos we were reading
// cache before. There is no guarantee that this won't put the reassessmentLocation back before the currentPlayPos,
// which is not generally allowed (though it'd be harmless for "natively" playing Samples). Caller must ensure safety
// here.
bool SampleLowLevelReader::reassessReassessmentLocation(SamplePlaybackGuide* guide, Sample* sample,
                                                        int32_t priorityRating) {
	// D_PRINTLN("reassessing");

	if (clusters[0] == nullptr) {
		return true; // Is this for if we've gone past the end of the audio data, while re-pitching / interpolating?
	}

	realignPlaybackParameters(sample);

	int32_t clusterIndex = clusters[0]->clusterIndex;

	// We may have ended up past the finalClusterIndex if we've just switched from using a cache.
	// This needs correcting, so "looping" can occur at next render. Must happen before setupReassessmentLocation() is
	// called.
	int32_t finalClusterIndex = guide->getFinalClusterIndex(sample, shouldObeyMarkers());
	if ((clusterIndex - finalClusterIndex) * guide->playDirection > 0) {
		D_PRINTLN("saving from being past finalCluster");
		Cluster* finalCluster = sample->clusters.getElement(finalClusterIndex)->cluster;
		if (!finalCluster) {
			return false;
		}

		int32_t bytePosWithinCluster = (uint32_t)currentPlayPos - (uint32_t)clusters[0]->data;
		bytePosWithinCluster += (clusterIndex - finalClusterIndex) * Cluster::size;

		currentPlayPos = finalCluster->data + bytePosWithinCluster;
		clusterIndex = finalClusterIndex;
	}

	unassignAllReasons(false); // Can only do this after we've done the above stuff, which references clusters, which
	                           // this will clear
	bool success = assignClusters(guide, sample, clusterIndex, priorityRating);
	if (!success) {
		D_PRINTLN("reassessReassessmentLocation fail");
		return false;
	}
	setupReassessmentLocation(guide, sample);
	return true;
}

// There is no guarantee that this won't put the reassessmentLocation back before the currentPlayPos, which is not
// generally allowed (though it'd be harmless for "natively" playing Samples). Caller must ensure safety here. I only
// discovered this bug / requirement in Sept 2020. Going to assume that only reassessReassessmentLocation() really needs
// to do this...
void SampleLowLevelReader::setupReassessmentLocation(SamplePlaybackGuide* guide, Sample* sample) {

#if ALPHA_OR_BETA_VERSION
	if (clusters[0] == nullptr) {
		FREEZE_WITH_ERROR("i021");
	}
#endif

	int32_t bytesPerSample = (sample->byteDepth * sample->numChannels);

	int32_t currentClusterIndex = clusters[0]->clusterIndex;

	int32_t endPlaybackAtByte;
	int32_t finalClusterIndex = guide->getFinalClusterIndex(sample, shouldObeyMarkers(), &endPlaybackAtByte);

	// Is this the final Cluster?
	if (currentClusterIndex == finalClusterIndex) {
		int32_t bytePosWithinClusterToStopAt = endPlaybackAtByte & (Cluster::size - 1);
		if (guide->playDirection == 1) {
			if (bytePosWithinClusterToStopAt == 0) {
				bytePosWithinClusterToStopAt = Cluster::size;
			}
		}

		else {
			if (bytePosWithinClusterToStopAt > Cluster::size - bytesPerSample) {
				bytePosWithinClusterToStopAt -= Cluster::size;
			}
		}

		reassessmentLocation = &clusters[0]->data[bytePosWithinClusterToStopAt];
		reassessmentAction = REASSESSMENT_ACTION_STOP_OR_LOOP;
	}

	// Or if it's not the final Cluster...
	else {
		reassessmentAction = REASSESSMENT_ACTION_NEXT_CLUSTER;

		// Playing forwards
		if (guide->playDirection == 1) {

			uint32_t bytesBeforeCurrentClusterEnd =
			    (currentClusterIndex + 1) * Cluster::size - sample->audioDataStartPosBytes;
			int32_t excess = bytesBeforeCurrentClusterEnd % (uint8_t)bytesPerSample;
			if (excess == 0) {
				excess = bytesPerSample;
			}
			uint32_t endPosWithinCurrentCluster = Cluster::size + bytesPerSample - excess;

#if ALPHA_OR_BETA_VERSION
			if ((endPosWithinCurrentCluster + currentClusterIndex * Cluster::size - sample->audioDataStartPosBytes)
			    % bytesPerSample) {
				FREEZE_WITH_ERROR("E163");
			}
#endif
			reassessmentLocation = clusters[0]->data + endPosWithinCurrentCluster;
		}

		// Playing backwards
		else {

			uint32_t bytesBeforeCurrentClusterEnd =
			    currentClusterIndex * Cluster::size
			    - sample->audioDataStartPosBytes; // Well, it's really the "start" - the left-most edge
			int32_t excess = bytesBeforeCurrentClusterEnd % (uint8_t)bytesPerSample;
			if (excess == 0) {
				excess = bytesPerSample;
			}

			int32_t endPosWithinCurrentCluster = -excess;
			reassessmentLocation = clusters[0]->data + endPosWithinCurrentCluster;
		}
	}

	// Do the Cluster start location
	// Playing forwards
	if (guide->playDirection == 1) {
		int32_t firstClusterWithData = sample->getFirstClusterIndexWithAudioData();
		if (currentClusterIndex == firstClusterWithData) {
			clusterStartLocation = &clusters[0]->data[sample->audioDataStartPosBytes & (Cluster::size - 1)];
		}
		else {
			clusterStartLocation = clusters[0]->data;
		}
	}

	// Playing backwards
	else {
		int32_t audioDataStopPos = sample->audioDataStartPosBytes + sample->audioDataLengthBytes;

		// There may actually be 1 less Cluster than this if the audio data ends right
		// at the Cluster end, but that won't cause problems
		int32_t highestClusterIndex = audioDataStopPos >> Cluster::size_magnitude;

		if (currentClusterIndex == highestClusterIndex) {
			clusterStartLocation = &clusters[0]->data[(audioDataStopPos - 1) & (Cluster::size - 1)];
		}
		else {
			clusterStartLocation = &clusters[0]->data[Cluster::size - 1];
		}
	}

	misalignPlaybackParameters(sample);
}

// Make sure reasons are unassigned before you call this!
// Call changeClusterIfNecessary() after this if byteOvershoot isn't 0
bool SampleLowLevelReader::setupClusersForInitialPlay(SamplePlaybackGuide* guide, Sample* sample, int32_t byteOvershoot,
                                                      bool justLooped, int32_t priorityRating) {

	if (sample->unplayable) {
		return false; // TODO: this probably shouldn't be here
	}

	// Assign all the upcoming Clusters...
	uint32_t startPlaybackAtByte = guide->getBytePosToStartPlayback(justLooped);
	startPlaybackAtByte += byteOvershoot * guide->playDirection;

	bool success = setupClustersForPlayFromByte(guide, sample, startPlaybackAtByte, priorityRating);

	if (!success) {
		D_PRINTLN("setupClustersForInitialPlay fail");
	}

	return success;
}

// Make sure reasons are unassigned before you call this!
// Call changeClusterIfNecessary() after this if byteOvershoot isn't 0
bool SampleLowLevelReader::setupClustersForPlayFromByte(SamplePlaybackGuide* guide, Sample* sample,
                                                        int32_t startPlaybackAtByte, int32_t priorityRating) {

	// Change in Aug 2019 - we return false if stuff is out of range. Seems right? Previously we were constraining
	// ClusterIndex to the range, but not changing startPlaybackAtByte - didn't seem to make sense. Or, should it maybe
	// do the "outputting zeros" thing instead? Possibly not too important, as this only gets called for an "initial
	// play", and on time-stretch hop, which goes and will try some alternative stuff if this fails
	if (startPlaybackAtByte < sample->audioDataStartPosBytes
	    || startPlaybackAtByte >= sample->audioDataStartPosBytes + sample->audioDataLengthBytes) {
		return false;
	}

	int32_t clusterIndex = startPlaybackAtByte >> Cluster::size_magnitude;

	bool success = assignClusters(guide, sample, clusterIndex, priorityRating);
	if (!success) {
		D_PRINTLN("setupClustersForPlayFromByte fail");
		D_PRINTLN("byte:  %d", startPlaybackAtByte);
		return false;
	}

	int32_t bytePosWithinNewCluster = startPlaybackAtByte - clusterIndex * Cluster::size;

	setupForPlayPosMovedIntoNewCluster(guide, sample, bytePosWithinNewCluster, sample->byteDepth);

	// No check has been made that currentPlayPos is not already later than the new reassessmentLocation.
	// If caller isn't sure about this, call changeClustersIfNecessary().
	// changeClustersIfNecessary() itself calls this function when it changes current Cluster, so we absolutely couldn't
	// call it from here.
	return true;
}

// Unassign the old ones before you call this.
bool SampleLowLevelReader::assignClusters(SamplePlaybackGuide* guide, Sample* sample, int32_t clusterIndex,
                                          int32_t priorityRating) {
	int32_t finalClusterIndex = guide->getFinalClusterIndex(sample, shouldObeyMarkers());

	for (int32_t l = 0; l < kNumClustersLoadedAhead; l++) {

		// The loop only stops early at the final Cluster, which isn't always ahead of the start (e.g. a loop end
		// before the start, or a loop restart past a short loop's end), so don't walk off the Sample's Clusters
		if (clusterIndex < 0 || clusterIndex >= sample->clusters.getNumElements()) {
			if (l == 0) {
				return false;
			}
			break;
		}

		// Grab it.
		clusters[l] = sample->clusters.getElement(clusterIndex)
		                  ->getCluster(sample, clusterIndex, CLUSTER_ENQUEUE, priorityRating);

		// The first one is required to not only have returned an object to us (which it might not have if insufficient
		// RAM or maybe other reasons), but also to be fully loaded.
		if (l == 0) {

			if (!clusters[l] || !clusters[l]->loaded) {
				return false;
			}
		}

		// If that was the final Cluster, that's all we need to do
		if (clusterIndex == finalClusterIndex) {
			break;
		}

		clusterIndex += guide->playDirection;
	}

	return true;
}

bool SampleLowLevelReader::moveOnToNextCluster(SamplePlaybackGuide* guide, Sample* sample, int32_t priorityRating) {

	if (!clusters[0]) {
		FREEZE_WITH_ERROR("i019");
		currentPlayPos = nullptr;
		return false;
	}

	int32_t oldClusterIndex = clusters[0]->clusterIndex;

	int32_t bytePosWithinOldCluster = (uint32_t)currentPlayPos - (uint32_t)&clusters[0]->data;
	audioFileManager.removeReasonFromCluster(*clusters[0], "E035");

	for (int32_t l = 0; l < kNumClustersLoadedAhead - 1; l++) {
		clusters[l] = clusters[l + 1];
	}

	clusters[kNumClustersLoadedAhead - 1] = NULL;

	// First things first - if there is no next Cluster or it's not loaded...
	if (!clusters[0]) {
		D_PRINTLN("reached end of waveform. last Cluster was:  %d", oldClusterIndex);
		currentPlayPos = nullptr;
		return false;
	}

	if (!clusters[0]->loaded) {
		D_PRINTLN("late  %s  p  %d", clusters[0]->sample->filePath.get(), clusters[0]->clusterIndex);

		return false;
	}

	// Remove the compensation we'd done on the play pos relating to the byte depth of samples
	bytePosWithinOldCluster = bytePosWithinOldCluster + 4 - sample->byteDepth;

	// And for the one at the far end, just grab the next one
	Cluster* oldLastCluster = clusters[kNumClustersLoadedAhead - 2];

	if (oldLastCluster) {
		int32_t prevClusterIndex = oldLastCluster->clusterIndex;

		int32_t newClusterIndex = prevClusterIndex + guide->playDirection;

		// Check that there actually is a next Cluster. If not...
		if (newClusterIndex * guide->playDirection
		    > guide->getFinalClusterIndex(sample, shouldObeyMarkers()) * guide->playDirection) {
			clusters[kNumClustersLoadedAhead - 1] = NULL;
		}

		// Or if there is...
		else {

			// Grab it.
			clusters[kNumClustersLoadedAhead - 1] =
			    sample->clusters.getElement(newClusterIndex)
			        ->getCluster(sample, newClusterIndex, CLUSTER_ENQUEUE, priorityRating);

			// If that failed (because no free RAM), no damage gets done.
		}
	}

	setupForPlayPosMovedIntoNewCluster(guide, sample, bytePosWithinOldCluster - Cluster::size * guide->playDirection,
	                                   sample->byteDepth);

	return true;
}

// Returns false if stopping deliberately or clusters weren't loaded in time. In that case, caller may wish to output
// some zeros to work through the interpolation buffer. All reasons (e.g. clusters[0]) will be unassigned / set to NULL
// in this case.
bool SampleLowLevelReader::changeClusterIfNecessary(SamplePlaybackGuide* guide, Sample* sample, bool loopingAtLowLevel,
                                                    int32_t priorityRating) {

	int32_t count = 0;

	while (true) {
		int32_t byteOvershoot =
		    (int32_t)((uint32_t)currentPlayPos - (uint32_t)reassessmentLocation) * guide->playDirection;

		if (byteOvershoot < 0) {
			break;
		}

		if (reassessmentAction == REASSESSMENT_ACTION_NEXT_CLUSTER) {
			bool success = moveOnToNextCluster(guide, sample, priorityRating);
			if (!success) {
				D_PRINTLN("next failed");
				return false;
			}
		}
		else { // LOOP_OR_STOP
			unassignAllReasons(false);
			if (loopingAtLowLevel) {
				// A time stretcher's play-heads ignore the markers and only wrap at the waveform's ends, so leave
				// the ping-pong bounce to the time stretcher itself
				if (shouldObeyMarkers()) {
					guide->onLoopRestart();
				}
				bool success = setupClusersForInitialPlay(guide, sample, byteOvershoot, true, priorityRating);
				if (!success) {
					D_PRINTLN("loop failed");
					// TODO: shouldn't we set currentPlayPos = 0 here too?
					return false;
				}
			}
			else {
				currentPlayPos = nullptr;
				return false;
			}
		}

		count++;
		if (count >= 1024) {
			// This happened one time! When stopping AudioClips from playing back, after recording and mucking around
			// with SD card reaching full. Without this bound the audio routine would hang forever.
			FREEZE_WITH_ERROR("E227");
			unassignAllReasons(false);
			currentPlayPos = nullptr;
			return false;
		}
	}
	return true;
}

void SampleLowLevelReader::fillInterpolationBufferRetrospectively(Sample* sample, int32_t bufferSize, int32_t startI,
                                                                  int32_t playDirection) {

	if (clusters[0] == nullptr) {
		// zero and return ASAP
		for (int32_t i = startI; i < bufferSize; i++) {
			interpolator_.setL(i, 0);
			interpolator_.setR(i, 0);
		}
		return;
	}

	// otherwise...
	// Fill up the furthest-back end of the interpolation buffer
	char* thisPlayPos = currentPlayPos;
	for (int32_t i = startI; i < bufferSize; i++) {
		// At each iteration through this loop, we need to jump one sample backwards in time.
		thisPlayPos = thisPlayPos - playDirection * sample->numChannels * sample->byteDepth;
		int32_t bytesPastClusterStart = ((int32_t)thisPlayPos - (int32_t)clusterStartLocation) * playDirection;

		// If there was valid audio data there...
		if (bytesPastClusterStart >= 0) {
			interpolator_.setL(i, *(int16_t*)(thisPlayPos + 2));

			if (sample->numChannels == 2) {
				interpolator_.setR(i, *(int16_t*)(thisPlayPos + 2 + sample->byteDepth));
			}
		}

		// Or if not, just write zeros
		else {
			interpolator_.setL(i, 0);
			interpolator_.setR(i, 0);
		}
	}
}

bool SampleLowLevelReader::fillInterpolationBufferForward(SamplePlaybackGuide* guide, Sample* sample,
                                                          int32_t interpolationBufferSize, bool loopingAtLowLevel,
                                                          int32_t numSpacesToFill, int32_t priorityRating) {

	for (int32_t i = numSpacesToFill - 1; i >= 0; i--) {
		// The sample can end during this fill. Once it does, fill the remaining taps with silence.
		if (clusters[0] == nullptr || !changeClusterIfNecessary(guide, sample, loopingAtLowLevel, priorityRating)) {
			interpolator_.setL(i, 0);
			interpolator_.setR(i, 0);
			currentPlayPos++;
			if ((uint32_t)currentPlayPos >= interpolationBufferSize) {
				return false;
			}
			continue;
		}

		interpolator_.setL(i, *(int16_t*)(currentPlayPos + 2));
		if (sample->numChannels == 2) {
			interpolator_.setR(i, *(int16_t*)(currentPlayPos + 2 + sample->byteDepth));
		}

		// And move forward one more
		currentPlayPos += sample->numChannels * sample->byteDepth * guide->playDirection;
	}

	return true;
}

void SampleLowLevelReader::jumpBackSamples(Sample* sample, int32_t numToJumpBack, int32_t playDirection) {
	while (numToJumpBack--) { // Could probably be more efficient, but why bother - this whole function is rare

		// Jump back 1 sample
		char* newPlayPos = currentPlayPos - playDirection * sample->numChannels * sample->byteDepth;
		int32_t bytesPastClusterStart = ((int32_t)newPlayPos - (int32_t)clusterStartLocation) * playDirection;

		// If there was no valid audio data there...
		if (bytesPastClusterStart < 0) {
			D_PRINTLN("failed to go back!");
			break;
		}

		// Ok, cool, we can go there
		currentPlayPos = newPlayPos;
	}
}

// This sets up for the reading of some samples. If interpolating, it jumps the play-head forward one output-sample, in
// place of this happening for the first one in the fast rendering routine (it still happens there for all but the
// first). This is because the rendering of the first output-sample may require multiple source-samples to be fed into
// the interpolation buffer, and they might not all be in the same cluster - they might span across a cluster boundary.
// This function is equipped to deal with this, whereas the fast rendering routine is not. This function will be called
// again whenever any such cluster-changing situation arises.
//
// Non-interpolating playback, too, checks in this function (so at the start of the render) whether we need to change to
// the next cluster.
bool SampleLowLevelReader::considerUpcomingWindow(SamplePlaybackGuide* guide, Sample* sample, int32_t* numSamples,
                                                  int32_t phaseIncrement, bool loopingAtLowLevel,
                                                  int32_t interpolationBufferSize, bool allowEndlessSilenceAtEnd,
                                                  int32_t priorityRating) {

	if (ALPHA_OR_BETA_VERSION && phaseIncrement < 0) {
		FREEZE_WITH_ERROR("E228");
	}

	int32_t bytesPerSample = sample->numChannels * sample->byteDepth;

	// Interpolating
	if (phaseIncrement != kMaxSampleValue) {

		// But if we weren't interpolating last time...
		if (!interpolationBufferSizeLastTime) {
			interpolationBufferSizeLastTime = interpolationBufferSize;

			int32_t halfBufferSize = interpolationBufferSize >> 1;

			// Fill up the furthest-back end of the interpolation buffer
			fillInterpolationBufferRetrospectively(sample, interpolationBufferSize, halfBufferSize,
			                                       guide->playDirection);

			// And fill up to end of interpolation buffer
			bool success = fillInterpolationBufferForward(guide, sample, interpolationBufferSize, loopingAtLowLevel,
			                                              halfBufferSize, priorityRating);
			if (!success) {
				return false;
			}

			if (ALPHA_OR_BETA_VERSION && clusters[0]) {
				int32_t bytesLeftWhichMayBeRead =
				    (int32_t)((uint32_t)reassessmentLocation - (uint32_t)currentPlayPos) * guide->playDirection;
				if (bytesLeftWhichMayBeRead < 0) {
					FREEZE_WITH_ERROR("E222");
				}
			}
		}

		// Or, if interpolation buffer size has changed...
		else if (interpolationBufferSizeLastTime != interpolationBufferSize) {

			// Shrink buffer...
			if (interpolationBufferSize < interpolationBufferSizeLastTime) {

				if (ALPHA_OR_BETA_VERSION && clusters[0]) {
					int32_t bytesLeftWhichMayBeRead =
					    (int32_t)((uint32_t)reassessmentLocation - (uint32_t)currentPlayPos) * guide->playDirection;
					if (bytesLeftWhichMayBeRead < 0) {
						FREEZE_WITH_ERROR("E305");
					}
				}

				int32_t difference = interpolationBufferSizeLastTime - interpolationBufferSize;
				int32_t offset = difference >> 1;

				for (int32_t i = 0; i < interpolationBufferSize; i++) {
					interpolator_.setL(i, interpolator_.l(i + offset));
					if (sample->numChannels == 2) {
						interpolator_.setR(i, interpolator_.r(i + offset));
					}
				}

				jumpBackSamples(sample, offset, guide->playDirection);

				if (ALPHA_OR_BETA_VERSION && clusters[0]) {
					int32_t bytesLeftWhichMayBeRead =
					    (int32_t)((uint32_t)reassessmentLocation - (uint32_t)currentPlayPos) * guide->playDirection;
					if (bytesLeftWhichMayBeRead < 0) {
						FREEZE_WITH_ERROR("E306");
					}
				}
			}

			// Expand buffer...
			else {

				if (ALPHA_OR_BETA_VERSION && clusters[0]) {
					int32_t bytesLeftWhichMayBeRead =
					    (int32_t)((uint32_t)reassessmentLocation - (uint32_t)currentPlayPos) * guide->playDirection;
					if (bytesLeftWhichMayBeRead < 0) {
						FREEZE_WITH_ERROR("E308");
					}
				}

				int32_t difference = interpolationBufferSize - interpolationBufferSizeLastTime;
				int32_t offset = difference >> 1;

				for (int32_t i = 0; i < interpolationBufferSizeLastTime; i++) {
					interpolator_.setL(i + offset, interpolator_.l(i));
					if (sample->numChannels == 2) {
						interpolator_.setR(i + offset, interpolator_.r(i));
					}
				}

				// And fill up to end of interpolation buffer
				bool success = fillInterpolationBufferForward(guide, sample, interpolationBufferSize, loopingAtLowLevel,
				                                              offset, priorityRating);
				if (!success) {
					return false;
				}

				// If still here, fill far end with zeros. Not perfect, but it'll do.
				for (int32_t i = (interpolationBufferSize - offset); i < interpolationBufferSize; i++) {
					interpolator_.setL(i, 0);
					if (sample->numChannels == 2) {
						interpolator_.setR(i, 0);
					}
				}

				if (ALPHA_OR_BETA_VERSION && clusters[0]) {
					int32_t bytesLeftWhichMayBeRead =
					    (int32_t)((uint32_t)reassessmentLocation - (uint32_t)currentPlayPos) * guide->playDirection;
					if (bytesLeftWhichMayBeRead < 0) {
						FREEZE_WITH_ERROR("E221");
					}
				}
			}

			interpolationBufferSizeLastTime = interpolationBufferSize;
		}

		oscPos += phaseIncrement;
		int32_t numSamplesToJumpForward = oscPos >> 24;

		// If jumping forward at least 1...
		if (numSamplesToJumpForward) {
			oscPos &= 16777215;

			if (clusters[0]) {
				// If by more than INTERPOLATION_BUFFER_SIZE, we need to do a pre-jump to a buffer's-length before we're
				// jumping forward to, to fill up the buffer
				if (numSamplesToJumpForward > interpolationBufferSize) {
					currentPlayPos +=
					    (numSamplesToJumpForward - interpolationBufferSize) * bytesPerSample * guide->playDirection;
					numSamplesToJumpForward = interpolationBufferSize; // That's how much jumping is left to do
				}
			}

			while (numSamplesToJumpForward--) {

				if (!clusters[0]) {
doZeroes:
					bufferZeroForInterpolation(sample->numChannels);
					if (!allowEndlessSilenceAtEnd && (uint32_t)currentPlayPos >= interpolationBufferSize) {
						return false;
					}
				}
				else {

					bool stillGoing = changeClusterIfNecessary(guide, sample, loopingAtLowLevel, priorityRating);
					if (!stillGoing) {
						// If we actually just reached the end, go do some zeros
						if (!clusters[0]) {
							goto doZeroes;
						}

						// Otherwise, a Cluster wasn't loaded in time. So just cut the sound
						return false;
					}

					if (ALPHA_OR_BETA_VERSION) {
						if (!clusters[0]) {
							FREEZE_WITH_ERROR("E225");
						}

						int32_t bytesLeftWhichMayBeRead =
						    (int32_t)((uint32_t)reassessmentLocation - (uint32_t)currentPlayPos) * guide->playDirection;
						if (bytesLeftWhichMayBeRead <= 0) {
							FREEZE_WITH_ERROR("E226");
						}
					}

					// Grab the value of the sample we're now at, to use for interpolation
					bufferIndividualSampleForInterpolation(sample->numChannels, sample->byteDepth, currentPlayPos);

					// And move forward one more
					currentPlayPos += bytesPerSample * guide->playDirection;

					if (ALPHA_OR_BETA_VERSION) {
						int32_t bytesLeftWhichMayBeRead =
						    (int32_t)((uint32_t)reassessmentLocation - (uint32_t)currentPlayPos) * guide->playDirection;
						if (bytesLeftWhichMayBeRead < 0) {
							FREEZE_WITH_ERROR("E185");
						}
					}
				}
			}
		}

		// Or if not jumping forward any samples...
		else {
			if (ALPHA_OR_BETA_VERSION && clusters[0]) {

				// That should mean we've already read this one, so we definitely shouldn't be beyond the
				// reassessmentLocation...
				int32_t bytesLeftWhichMayBeRead =
				    (int32_t)((uint32_t)reassessmentLocation - (uint32_t)currentPlayPos) * guide->playDirection;
				if (bytesLeftWhichMayBeRead < 0) {
					FREEZE_WITH_ERROR("E223");
				}
			}
		}

		// currentPlayPos may now actually be at or beyond the reassessmentLocation - that's ok
		// Wait, I can see how it could be at it, but surely it couldn't be beyond it anymore?

		// The rest of this window is going to require that we jump forward (*numSamples - 1) times
		if (*numSamples >= 2) {

			int32_t samplesWeWantToReadThisWindow = ((uint64_t)phaseIncrement * (*numSamples - 1) + oscPos) >> 24;

			uint32_t samplesLeftWhichMayBeRead;
			bool shouldShorten;

			// If finished waveform and just reading zeros
			if (!clusters[0]) {
				if (allowEndlessSilenceAtEnd) {
					return true;
				}
				samplesLeftWhichMayBeRead = interpolationBufferSize - (uint32_t)currentPlayPos;
				shouldShorten = (samplesWeWantToReadThisWindow > samplesLeftWhichMayBeRead);
			}

			// Or if still going on waveform
			else {
				int32_t bytesLeftWhichMayBeRead =
				    (int32_t)((uint32_t)reassessmentLocation - (uint32_t)currentPlayPos) * guide->playDirection;
				if (bytesLeftWhichMayBeRead < 0) {
					FREEZE_WITH_ERROR("E148");
					return false; // Would otherwise lengthen numSamples past the output buffer
				}

				int32_t bytesWeWantToRead = samplesWeWantToReadThisWindow * bytesPerSample;
				shouldShorten = (bytesWeWantToRead > bytesLeftWhichMayBeRead);
				if (shouldShorten) {
					samplesLeftWhichMayBeRead =
					    (uint16_t)bytesLeftWhichMayBeRead
					    / (uint8_t)bytesPerSample; // If we're here, we know bytesLeftWhichMayBeRead is quite small
				}
			}

			// If there aren't actually enough samples / bytes left...
			if (shouldShorten) {

				int64_t phaseIncrementingLeftWhichMayBeDone =
				    ((uint64_t)(samplesLeftWhichMayBeRead + 1) << 24) - oscPos - 1;

				// This really really should never happen.
				if (ALPHA_OR_BETA_VERSION && phaseIncrementingLeftWhichMayBeDone < 0) {
					if (!clusters[0]) {
						FREEZE_WITH_ERROR("E143");
					}
					else {
						FREEZE_WITH_ERROR("E000");
					}
				}

				uint32_t numPhaseIncrementsLeftWhichMayBeDone =
				    (uint64_t)phaseIncrementingLeftWhichMayBeDone / (uint32_t)phaseIncrement;

				// We add 1 because remember, we were just considering (numSamples - 1) the whole time - because we've
				// already done a jump-forward for the first sample to read
				*numSamples = numPhaseIncrementsLeftWhichMayBeDone + 1;
			}
		}
	}

	// No interpolating
	else {

		// But if we were interpolating last time...
		if (interpolationBufferSizeLastTime) {

			if (!clusters[0]) {
				return false;
			}

			int32_t numToJumpBack = (interpolationBufferSizeLastTime >> 1) - (oscPos >> 23);
			jumpBackSamples(sample, numToJumpBack, guide->playDirection);
			interpolationBufferSizeLastTime = 0;

			oscPos = 0;
		}

		// Check if we already ended up at the end of the Cluster after the last window
		if (!changeClusterIfNecessary(guide, sample, loopingAtLowLevel, priorityRating)) {
			return false;
		}

		// If the end is coming in this window, deal with it
		int32_t bytesLeftWhichMayBeRead =
		    (int32_t)((uint32_t)reassessmentLocation - (uint32_t)currentPlayPos) * guide->playDirection;

		if (bytesLeftWhichMayBeRead <= 0) {
			FREEZE_WITH_ERROR("E001");
			return false; // Would otherwise give a zero or huge numSamples and overrun the output buffer
		}

		// If there are actually less bytes remaining than we ideally wanted for this window...
		if (*numSamples * bytesPerSample > bytesLeftWhichMayBeRead) {
			*numSamples = (uint32_t)bytesLeftWhichMayBeRead / (uint8_t)bytesPerSample;

			if (*numSamples <= 0) {
				D_PRINTLN("bytesLeftWhichMayBeRead:  %d", bytesLeftWhichMayBeRead);
				FREEZE_WITH_ERROR("E147"); // Crazily, Michael B got in Nov 2022, when "closing" a recorded loop.
				return false;              // Rendering 0 samples would overrun the output buffer
			}
		}
	}

	return true;
}

void SampleLowLevelReader::bufferIndividualSampleForInterpolation(int32_t numChannels, int32_t byteDepth,
                                                                  char* __restrict__ playPosNow) {
	interpolator_.push(*(int16_t*)(playPosNow + 2), (numChannels == 2) ? *(int16_t*)(playPosNow + 2 + byteDepth) : 0);
}

void SampleLowLevelReader::bufferZeroForInterpolation(int32_t numChannels) {
	interpolator_.push(0, 0);
	currentPlayPos++;
}

// This could be optimized, but why bother, it doesn't get called much
void SampleLowLevelReader::jumpForwardZeroes(int32_t bufferSize, int32_t numChannels, int32_t phaseIncrement) {

	oscPos += phaseIncrement;
	int32_t numSamplesToJumpForward = oscPos >> 24;
	if (numSamplesToJumpForward) {
		oscPos &= 16777215;

		while (numSamplesToJumpForward--) {
			// Grab the value of the sample we're now at, to use for interpolation
			bufferZeroForInterpolation(numChannels);
		}
	}
}

void SampleLowLevelReader::jumpForwardLinear(int32_t numChannels, int32_t byteDepth, uint32_t bitMask,
                                             int32_t jumpAmount, int32_t phaseIncrement) {

	oscPos += phaseIncrement;
	int32_t numSamplesToJumpForward = oscPos >> 24;
	if (numSamplesToJumpForward != 0) {
		oscPos &= 16777215;

		// If jumping forward by more than INTERPOLATION_BUFFER_SIZE, we first need to jump to the one before we're
		// jumping forward to, to grab its value
		if (numSamplesToJumpForward > 2) {
			currentPlayPos += (numSamplesToJumpForward - 2) * jumpAmount;
			// numSamplesToJumpForward = 2; // Not necessasry
		}

		if (numChannels == 2) {
			if (numSamplesToJumpForward >= 2) {
				interpolator_.setL(1, *(int16_t*)(currentPlayPos + 2));
				interpolator_.setR(1, *(int16_t*)(currentPlayPos + 2 + byteDepth));
				currentPlayPos += jumpAmount;
			}
			else {
				interpolator_.setL(1, interpolator_.l(0));
				interpolator_.setR(1, interpolator_.r(0));
			}
			interpolator_.setR(0, *(int16_t*)(currentPlayPos + 2 + byteDepth));
		}

		else {
			if (numSamplesToJumpForward >= 2) {
				interpolator_.setL(1, *(int16_t*)(currentPlayPos + 2));
				currentPlayPos += jumpAmount;
			}
			else {
				interpolator_.setL(1, interpolator_.l(0));
			}
		}

		// Putting these down here did speed things up!
		interpolator_.setL(0, *(int16_t*)(currentPlayPos + 2));
		currentPlayPos += jumpAmount;
	}
}

// Largely a copy of jumpForwardLinear() and interpolateLinear()
// Modified to be branchless and not write back until the loop ends
template <int32_t numChannels, int32_t numChannelsAfterCondensing>
[[gnu::always_inline]] inline void
SampleLowLevelReader::readSamplesLinear(int32_t* __restrict__& oscBufferPos, int32_t const* oscBufferEnd,
                                        int32_t jumpAmount, int32_t byteDepth, int32_t phaseIncrement,
                                        int32_t& amplitude, int32_t amplitudeIncrement, bool skipFirstJump) {
	static_assert(numChannelsAfterCondensing <= numChannels);
	constexpr bool stereo = (numChannels == 2);

	int32_t* __restrict__ out = oscBufferPos;
	char const* __restrict__ playPos = currentPlayPos;
	uint32_t phase = oscPos;
	int32_t amplitudeNow = amplitude;

	int16_t newestL = interpolator_.l(0);
	int16_t previousL = interpolator_.l(1);
	int16_t newestR = stereo ? interpolator_.r(0) : 0;
	int16_t previousR = stereo ? interpolator_.r(1) : 0;

	auto output = [&]() __attribute__((always_inline)) {
		int16_t strength2 = phase >> 9;
		int16_t strength1 = std::numeric_limits<int16_t>::max() - strength2;
		int32_t sampleL = (previousL * strength1) + (newestL * strength2);
		int32_t sampleR = 0;
		if constexpr (stereo) {
			sampleR = (previousR * strength1) + (newestR * strength2);
		}
		if constexpr (stereo && numChannelsAfterCondensing == 1) {
			sampleL = (sampleL >> 1) + (sampleR >> 1);
		}

		amplitudeNow += amplitudeIncrement;
		*out = multiply_accumulate_32x32_rshift32_rounded(*out, sampleL, amplitudeNow);
		out++;
		if constexpr (numChannelsAfterCondensing == 2) {
			*out = multiply_accumulate_32x32_rshift32_rounded(*out, sampleR, amplitudeNow);
			out++;
		}
	};

	if (skipFirstJump) {
		output();
		if (out == oscBufferEnd) {
			goto done;
		}
	}

	do {
		phase += phaseIncrement;
		if (int32_t numSamplesToJumpForward = phase >> 24; numSamplesToJumpForward != 0) {
			phase &= 16777215;
			if (numSamplesToJumpForward > 2) {
				playPos += (numSamplesToJumpForward - 2) * jumpAmount;
			}
			if (numSamplesToJumpForward >= 2) {
				previousL = *(int16_t const*)(playPos + 2);
				if constexpr (stereo) {
					previousR = *(int16_t const*)(playPos + 2 + byteDepth);
				}
				playPos += jumpAmount;
			}
			else {
				previousL = newestL;
				previousR = newestR;
			}
			if constexpr (stereo) {
				newestR = *(int16_t const*)(playPos + 2 + byteDepth);
			}
			newestL = *(int16_t const*)(playPos + 2);
			playPos += jumpAmount;
		}
		output();
	} while (out != oscBufferEnd);

done:
	interpolator_.setL(1, previousL);
	interpolator_.setL(0, newestL);
	if constexpr (stereo) {
		interpolator_.setR(1, previousR);
		interpolator_.setR(0, newestR);
	}
	oscPos = phase;
	currentPlayPos = const_cast<char*>(playPos);
	amplitude = amplitudeNow;
	oscBufferPos = out;
}

namespace {
namespace sample_reading = deluge::dsp::sample_reading;

constexpr int32_t kMaxFramesInterpolatedAtOnce = 64;

/// A sample format as constants, to be passed as an argument and used in template parameters
/// Reversed means whether it's playing forwards or reversed
template <int32_t byteDepth_, int32_t channels_, int32_t channelsOut_, bool reversed_>
struct Format {
	static constexpr int32_t byteDepth = byteDepth_;
	static constexpr int32_t channels = channels_;
	static constexpr int32_t channelsOut = channelsOut_;
	static constexpr bool reversed = reversed_;
};

template <int32_t byteDepth, int32_t channels, int32_t channelsOut, typename Body>
[[gnu::always_inline]] inline void withDirection(int32_t jumpAmount, Body& body) {
	if (jumpAmount > 0) {
		body(Format<byteDepth, channels, channelsOut, false>{});
	}
	else {
		body(Format<byteDepth, channels, channelsOut, true>{});
	}
}

template <int32_t byteDepth, typename Body>
[[gnu::always_inline]] inline bool withChannels(int32_t numChannels, int32_t numChannelsOut, int32_t jumpAmount,
                                                Body& body) {
	if (numChannels == 1) {
		if (numChannelsOut != 1) {
			return false; // never currently happens, mono always read as mono and later panned
		}
		withDirection<byteDepth, 1, 1>(jumpAmount, body);
	}
	else if (numChannelsOut == 1) {
		withDirection<byteDepth, 2, 1>(jumpAmount, body);
	}
	else {
		withDirection<byteDepth, 2, 2>(jumpAmount, body);
	}
	return true;
}

/// Calls body with the Format that matches. Returns false and does nothing if there's no fast version (currently never)
/// This produces the correct case for all combinations of depths, layouts, and directions without runtime switching
template <typename Body>
[[gnu::always_inline]] inline bool withFormat(int32_t byteDepth, int32_t numChannels, int32_t numChannelsOut,
                                              int32_t jumpAmount, Body body) {
	switch (byteDepth) {
	case 2:
		return withChannels<2>(numChannels, numChannelsOut, jumpAmount, body);
	case 3:
		return withChannels<3>(numChannels, numChannelsOut, jumpAmount, body);
	case 4:
		return withChannels<4>(numChannels, numChannelsOut, jumpAmount, body);
	default:
		return false;
	}
}
} // namespace

constexpr static size_t numBitsInTableSize = 8;
constexpr static size_t rshiftAmount = ((24 + kInterpolationMaxNumSamplesMagnitude) - 16 - numBitsInTableSize + 1);

/// The usual case for sinc interpolation. Returns false, having done nothing, if it's not that.
[[gnu::noinline]] bool SampleLowLevelReader::readSamplesSinc(int32_t** oscBufferPos, int32_t numSamples,
                                                             int32_t byteDepth, int32_t jumpAmount, int32_t numChannels,
                                                             int32_t numChannelsAfterCondensing, int32_t phaseIncrement,
                                                             int32_t* amplitude, int32_t amplitudeIncrement,
                                                             char** cacheWritePos, bool* doneAnySamplesYet,
                                                             int32_t whichKernel) {
	if (clusters[0] == nullptr || static_cast<uint32_t>(phaseIncrement) >= (kInterpolationMaxNumSamples << 24)) {
		return false;
	}
	bool jumpFirst = *doneAnySamplesYet;
	sample_reading::ResampleState state{currentPlayPos, oscPos};
	bool done = withFormat(
	    byteDepth, numChannels, numChannelsAfterCondensing, jumpAmount,
	    [&](auto format) __attribute__((always_inline)) {
		    while (numSamples > 0) {
			    alignas(16) int32_t results[(kMaxFramesInterpolatedAtOnce + 3) * format.channels];
			    int32_t frames = sample_reading::readSinc<format.byteDepth, format.channels, format.reversed>(
			        state, interpolator_, results, std::min(numSamples, kMaxFramesInterpolatedAtOnce), phaseIncrement,
			        jumpFirst, whichKernel);
			    if (cacheWritePos != nullptr) {
				    *cacheWritePos = sample_reading::writeToCache(*cacheWritePos, results, frames * format.channels);
			    }
			    sample_reading::addResults<format.channels, format.channelsOut>(results, *oscBufferPos, frames,
			                                                                    *amplitude, amplitudeIncrement);
			    *amplitude += amplitudeIncrement * frames;
			    *oscBufferPos += frames * format.channelsOut;
			    numSamples -= frames;
			    jumpFirst = true;
		    }
	    });
	if (done) {
		currentPlayPos = state.pos;
		oscPos = state.phase;
		*doneAnySamplesYet = true;
	}
	return done;
}

// This stuff is in its own function here rather than in Voice because for some reason it's faster
void SampleLowLevelReader::readSamplesResampled(int32_t** __restrict__ oscBufferPos, int32_t numSamplesTotal,
                                                Sample* sample, int32_t jumpAmount, int32_t numChannels,
                                                int32_t numChannelsAfterCondensing, int32_t phaseIncrement,
                                                int32_t* amplitude, int32_t amplitudeIncrement,
                                                int32_t interpolationBufferSize, bool writingCache,
                                                char** __restrict__ cacheWritePos, bool* __restrict__ doneAnySamplesYet,
                                                TimeStretcher* timeStretcher, bool bufferingToTimeStretcher,
                                                int32_t whichKernel) {

	uint32_t const bitMask = sample->bitMask;
	int32_t const byteDepth = sample->byteDepth;

	int32_t* __restrict__ oscBufferPosNow = *oscBufferPos;

	// cacheWritePos is null on the non-caching paths (e.g. time-stretch resampling passes nullptr);
	// cacheWritePosNow is then only touched under `if (writingCache)` below, so don't dereference here.
	char* __restrict__ cacheWritePosNow = cacheWritePos ? (char*)*cacheWritePos : nullptr;

	int32_t const* const oscBufferEnd = oscBufferPosNow + numSamplesTotal * numChannelsAfterCondensing;

	// The rest of this is for linear interpolation, while there's no Cluster to read, and rarer formats
	if (interpolationBufferSize > 2
	    && readSamplesSinc(oscBufferPos, numSamplesTotal, byteDepth, jumpAmount, numChannels,
	                       numChannelsAfterCondensing, phaseIncrement, amplitude, amplitudeIncrement,
	                       writingCache ? cacheWritePos : nullptr, doneAnySamplesYet, whichKernel)) {
		return;
	}

	// Windowed sinc interpolation
	if (interpolationBufferSize > 2) {

		char* __restrict__ currentPlayPosNow = currentPlayPos + 2;

		if (!*doneAnySamplesYet) {
			*doneAnySamplesYet = true;
			goto skipFirstSmooth;
		}

		do {

			if (clusters[0] != nullptr) [[likely]] {

				oscPos += phaseIncrement;
				int32_t numSamplesToJumpForward = oscPos >> 24;
				if (numSamplesToJumpForward) {
					oscPos &= 16777215;

					// If jumping forward by more than kInterpolationMaxNumSamples, we first need to jump to the one
					// before we're jumping forward to, to grab its value
					if (numSamplesToJumpForward > kInterpolationMaxNumSamples) {
						currentPlayPosNow += (numSamplesToJumpForward - kInterpolationMaxNumSamples) * jumpAmount;
						numSamplesToJumpForward = kInterpolationMaxNumSamples;
					}

					int16_t sourceL = *(int16_t*)currentPlayPosNow;

					interpolator_.jumpForward(numSamplesToJumpForward);
					numSamplesToJumpForward--;

					if (numChannels == 2) {
						while (true) {
							interpolator_.setL(numSamplesToJumpForward, sourceL);
							interpolator_.setR(numSamplesToJumpForward, *(int16_t*)(currentPlayPosNow + byteDepth));
							currentPlayPosNow += jumpAmount;
							if (!numSamplesToJumpForward) {
								goto skipFirstSmooth;
							}
							numSamplesToJumpForward--;
							sourceL = *(int16_t*)currentPlayPosNow;
						}
					}

					else {
						while (true) {
							currentPlayPosNow += jumpAmount;
							interpolator_.setL(numSamplesToJumpForward, sourceL);
							if (!numSamplesToJumpForward) {
								goto skipFirstSmooth;
							}
							sourceL = *(int16_t*)currentPlayPosNow;
							numSamplesToJumpForward--;
						}
					}
				}
			}
			else {
				jumpForwardZeroes(interpolationBufferSize, numChannels, phaseIncrement);
			}

skipFirstSmooth:
			auto sampleRead = interpolator_.interpolate(numChannels, whichKernel, oscPos);

			int32_t existingValueL = *oscBufferPosNow;

			// If caching, do that now
			if (writingCache) {
				for (int32_t i = 4 - kCacheByteDepth; i < 4; i++) {
					*cacheWritePosNow = ((char*)&sampleRead.l)[i];
					cacheWritePosNow++;
				}

				if (numChannels == 2) {
					for (int32_t i = 4 - kCacheByteDepth; i < 4; i++) {
						*cacheWritePosNow = ((char*)&sampleRead.r)[i];
						cacheWritePosNow++;
					}
				}
			}

			// If condensing to mono, do that now
			if (numChannels == 2 && numChannelsAfterCondensing == 1) {
				sampleRead.l = ((sampleRead.l / 2) + (sampleRead.r / 2));
			}

			*amplitude += amplitudeIncrement;

			// Mono / left channel (or stereo condensed to mono)
			*oscBufferPosNow = multiply_accumulate_32x32_rshift32_rounded(existingValueL, sampleRead.l, *amplitude);
			oscBufferPosNow++;

			// Right channel
			if (numChannelsAfterCondensing == 2) {
				int32_t existingValueR = *oscBufferPosNow;
				*oscBufferPosNow = multiply_accumulate_32x32_rshift32_rounded(existingValueR, sampleRead.r, *amplitude);
				oscBufferPosNow++;
			}
		} while (oscBufferPosNow != oscBufferEnd);

		currentPlayPos = currentPlayPosNow - 2;
	}

	// Linear interpolation
	else if (clusters[0] != nullptr && numChannelsAfterCondensing <= numChannels) [[likely]] {
		bool skipFirstJump = !*doneAnySamplesYet;
		*doneAnySamplesYet = true;
		if (numChannels == 2) {
			if (numChannelsAfterCondensing == 2) {
				readSamplesLinear<2, 2>(oscBufferPosNow, oscBufferEnd, jumpAmount, byteDepth, phaseIncrement,
				                        *amplitude, amplitudeIncrement, skipFirstJump);
			}
			else {
				readSamplesLinear<2, 1>(oscBufferPosNow, oscBufferEnd, jumpAmount, byteDepth, phaseIncrement,
				                        *amplitude, amplitudeIncrement, skipFirstJump);
			}
		}
		else {
			readSamplesLinear<1, 1>(oscBufferPosNow, oscBufferEnd, jumpAmount, byteDepth, phaseIncrement, *amplitude,
			                        amplitudeIncrement, skipFirstJump);
		}
	}

	// Linear interpolation while there's no Cluster to read (so zeroes)
	else {
		if (!*doneAnySamplesYet) {
			*doneAnySamplesYet = true;
			goto skipFirstLinear;
		}

		do {
			if (clusters[0] != nullptr) {
				jumpForwardLinear(numChannels, byteDepth, bitMask, jumpAmount, phaseIncrement);
			}
			else {
				jumpForwardZeroes(interpolationBufferSize, numChannels, phaseIncrement);
			}

skipFirstLinear:
			auto sampleRead = interpolator_.interpolateLinear(numChannels, oscPos);

			int32_t existingValueL = *oscBufferPosNow;

			// If condensing to mono, do that now
			if (numChannels == 2 && numChannelsAfterCondensing == 1) {
				sampleRead.l = ((sampleRead.l >> 1) + (sampleRead.r >> 1));
			}

			*amplitude += amplitudeIncrement;

			// Mono / left channel (or stereo condensed to mono)
			*oscBufferPosNow = multiply_accumulate_32x32_rshift32_rounded(existingValueL, sampleRead.l, *amplitude);
			oscBufferPosNow++;

			// Right channel
			if (numChannelsAfterCondensing == 2) {
				int32_t existingValueR = *oscBufferPosNow;
				*oscBufferPosNow = multiply_accumulate_32x32_rshift32_rounded(existingValueR, sampleRead.r, *amplitude);
				oscBufferPosNow++;
			}
		} while (oscBufferPosNow != oscBufferEnd);
	}

	*oscBufferPos = oscBufferPosNow;
	if (cacheWritePos) {
		*cacheWritePos = cacheWritePosNow;
	}
}

void SampleLowLevelReader::readSamplesNative(int32_t** __restrict__ bufferPos, int32_t numSamplesTotal, Sample* sample,
                                             int32_t jumpAmount, int32_t numChannels,
                                             int32_t numChannelsAfterCondensing, int32_t* __restrict__ amplitude,
                                             int32_t amplitudeIncrement, TimeStretcher* timeStretcher,
                                             bool bufferingToTimeStretcher) {

	bool done = withFormat(sample->byteDepth, numChannels, numChannelsAfterCondensing, jumpAmount, [&](auto format) {
		currentPlayPos =
		    sample_reading::readNative<format.byteDepth, format.channels, format.channelsOut, format.reversed>(
		        currentPlayPos, *bufferPos, numSamplesTotal, *amplitude, amplitudeIncrement);
	});
	if (done) {
		*amplitude += amplitudeIncrement * numSamplesTotal;
		*bufferPos += numSamplesTotal * numChannelsAfterCondensing;
		return;
	}

	char* __restrict__ currentPlayPosNow = currentPlayPos;
	int32_t* __restrict__ bufferPosNow = *bufferPos;
	int32_t const* const bufferEndNow = bufferPosNow + numSamplesTotal * numChannelsAfterCondensing;

	int32_t const byteDepth = sample->byteDepth;
	uint32_t const bitMask = sample->bitMask;

	do {
		int32_t sampleReadL = *(int32_t*)currentPlayPosNow;

		int32_t existingValueL = *bufferPosNow;
		*amplitude += amplitudeIncrement;
		sampleReadL &= bitMask;

		int32_t sampleReadR;
		if (numChannels == 2) {
			sampleReadR = *(int32_t*)(currentPlayPosNow + byteDepth) & bitMask;

			// If condensing to mono, do that now
			if (numChannelsAfterCondensing == 1) {
				sampleReadL = ((sampleReadL >> 1) + (sampleReadR >> 1));
			}
		}

		currentPlayPosNow += jumpAmount;

		// Mono / left channel (or stereo condensed to mono)
		*bufferPosNow = multiply_accumulate_32x32_rshift32_rounded(
		    existingValueL, sampleReadL,
		    *amplitude); // *amplitude is modified above; using accumulate made no difference
		bufferPosNow++;

		// Right channel
		if (numChannelsAfterCondensing == 2) {
			int32_t existingValueR = *bufferPosNow;
			*bufferPosNow = multiply_accumulate_32x32_rshift32_rounded(existingValueR, sampleReadR, *amplitude);
			bufferPosNow++;
		}
	} while (bufferPosNow != bufferEndNow);

	*bufferPos = bufferPosNow;
	currentPlayPos = currentPlayPosNow;
}

// Returns false if actual error. Not if it just reached the end. In that case it just sets
// timeStretcher->playHeadStillActive[whichPlayHead] to false
bool SampleLowLevelReader::readSamplesForTimeStretching(
    int32_t* outputBuffer, SamplePlaybackGuide* guide, Sample* sample, int32_t numSamples, int32_t numChannels,
    int32_t numChannelsAfterCondensing, int32_t phaseIncrement, int32_t amplitude, int32_t amplitudeIncrement,
    bool loopingAtLowLevel, int32_t jumpAmount, int32_t bufferSize, TimeStretcher* timeStretcher,
    bool bufferingToTimeStretcher, int32_t whichPlayHead, int32_t whichKernel, int32_t priorityRating) {

	do {
		int32_t samplesNow = numSamples;

		timeStretcher->playHeadStillActive[whichPlayHead] = considerUpcomingWindow(
		    guide, sample, &samplesNow, phaseIncrement, loopingAtLowLevel, bufferSize, 0, priorityRating);
		if (!timeStretcher->playHeadStillActive[whichPlayHead]) {

			// If we got false, that can just mean end of waveform. But if clusters[0] has been set to NULL too, that
			// means (SD card) error
			if (clusters[0]) {
				return false;
			}

			// D_PRINTLN("one head no longer active for timeStretcher");
			break;
		}

		// No resampling
		if (phaseIncrement == kMaxSampleValue) {
			readSamplesNative(&outputBuffer, samplesNow, sample, jumpAmount, numChannels, numChannelsAfterCondensing,
			                  &amplitude, amplitudeIncrement, timeStretcher, bufferingToTimeStretcher);
		}

		// Resampling
		else {
			bool doneAnySamplesYet = false;
			readSamplesResampled(&outputBuffer, samplesNow, sample, jumpAmount, numChannels, numChannelsAfterCondensing,
			                     phaseIncrement, &amplitude, amplitudeIncrement, bufferSize, false, nullptr,
			                     &doneAnySamplesYet, timeStretcher, bufferingToTimeStretcher, whichKernel);
		}

		numSamples -= samplesNow;
	} while (numSamples);

	return true;
}

void SampleLowLevelReader::steal_clusters(SampleLowLevelReader& other, bool stealReasons) {
	for (int32_t l = 0; l < kNumClustersLoadedAhead; l++) {
		if (clusters[l] != nullptr) {
			audioFileManager.removeReasonFromCluster(*clusters[l], "E131", false);
		}

		clusters[l] = other.clusters[l];

		if (clusters[l] != nullptr) {
			if (stealReasons) {
				other.clusters[l] = nullptr;
			}
			else {
				clusters[l]->addReason();
			}
		}
	}
}
SampleLowLevelReader::SampleLowLevelReader(SampleLowLevelReader& other, bool stealReasons)
    : oscPos{other.oscPos}, currentPlayPos{other.currentPlayPos}, reassessmentLocation{other.reassessmentLocation},
      clusterStartLocation{other.clusterStartLocation}, reassessmentAction{other.reassessmentAction},
      interpolationBufferSizeLastTime{other.interpolationBufferSizeLastTime}, interpolator_{other.interpolator_} {

	steal_clusters(other, stealReasons);
}
SampleLowLevelReader::SampleLowLevelReader(SampleLowLevelReader&& other) noexcept
    : oscPos{other.oscPos}, currentPlayPos{other.currentPlayPos}, reassessmentLocation{other.reassessmentLocation},
      clusterStartLocation{other.clusterStartLocation}, reassessmentAction{other.reassessmentAction},
      interpolationBufferSizeLastTime{other.interpolationBufferSizeLastTime}, interpolator_{other.interpolator_} {
	steal_clusters(other, true);
}
SampleLowLevelReader& SampleLowLevelReader::operator=(SampleLowLevelReader&& other) noexcept {
	if (this == &other) {
		return *this;
	}
	oscPos = other.oscPos;
	currentPlayPos = other.currentPlayPos;
	reassessmentLocation = other.reassessmentLocation;
	clusterStartLocation = other.clusterStartLocation;
	reassessmentAction = other.reassessmentAction;
	interpolationBufferSizeLastTime = other.interpolationBufferSizeLastTime;
	interpolator_ = other.interpolator_;
	unassignAllReasons(false);
	steal_clusters(other, true);
	return *this;
}
