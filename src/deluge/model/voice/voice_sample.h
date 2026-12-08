/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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
#include "model/sample/sample_low_level_reader.h"

enum class LateStartAttemptStatus {
	SUCCESS = 0,
	FAILURE = 1,
	WAIT = 2,
};
class TimeStretcher;
class SampleCache;
class Sample;
class Voice;
class VoiceSamplePlaybackGuide;
class Source;
class SampleControls;

class VoiceSample final : public SampleLowLevelReader {
public:
	VoiceSample() = default;
	explicit VoiceSample(VoiceSample& other) = default;
	// explicit: an implicit conversion here is a footgun. `*voiceSample = SampleLowLevelReader(...)` would silently
	// build a temporary VoiceSample (with default-null timeStretcher/cache) and memberwise-move it over the live one,
	// nulling timeStretcher mid-flight and orphaning it (leaking its reasons -> E078, see TimeStretcher::hopEnd).
	// Assign through the SampleLowLevelReader base subobject instead when you only mean to replace the reader state.
	explicit VoiceSample(SampleLowLevelReader&& other) : SampleLowLevelReader{std::move(other)} {}
	~VoiceSample() override {
		endTimeStretching();
		freeLoopIncoming();
	}
	VoiceSample& operator=(const VoiceSample& other) = delete;
	// Deleted: the defaulted memberwise move-assign would overwrite timeStretcher/cache without endTimeStretching(),
	// leaking whatever the destination currently owns. VoiceSamples are pool-managed and referenced by pointer, so no
	// object-level move-assign is needed; if one ever is, give it a body that releases resources first.
	VoiceSample& operator=(VoiceSample&& other) = delete;

	void noteOn(SamplePlaybackGuide* guide, uint32_t samplesLate, int32_t priorityRating);
	bool noteOffWhenLoopEndPointExists(Voice* voice, VoiceSamplePlaybackGuide* voiceSource);

	void setupCacheLoopPoints(SamplePlaybackGuide* voiceSource, Sample* sample, LoopType loopingType);
	LateStartAttemptStatus attemptLateSampleStart(SamplePlaybackGuide* voiceSource, Sample* sample,
	                                              int64_t rawSamplesLate, int32_t priorityRating,
	                                              int32_t numSamples = 0);
	void endTimeStretching();
	bool render(SamplePlaybackGuide* guide, int32_t* oscBuffer, int32_t numSamples, Sample* sample, int32_t numChannels,
	            LoopType loopingType, int32_t phaseIncrement, int32_t timeStretchRatio, int32_t amplitude,
	            int32_t amplitudeIncrement, int32_t bufferSize, InterpolationMode desiredInterpolationMode,
	            int32_t priorityRating, int32_t loopCrossfadeSamples = 0);
	void beenUnassigned(bool wontBeUsedAgain);

	// AudioClips don't obey markers because they "fudge" instead.
	// Or if fudging can't happen cos no pre-margin, then
	// AudioClip::doTickForward() manually forces restart.
	[[nodiscard]] bool shouldObeyMarkers() const override {
		return (cache == nullptr && timeStretcher == nullptr && !forAudioClip);
	}

	void readSamplesResampledPossiblyCaching(int32_t** oscBufferPos, int32_t** oscBufferRPos, int32_t numSamples,
	                                         Sample* sample, int32_t jumpAmount, int32_t numChannels,
	                                         int32_t numChannelsAfterCondensing, int32_t phaseIncrement,
	                                         int32_t* sourceAmplitudeNow, int32_t amplitudeIncrement,
	                                         int32_t bufferSize, int32_t reduceMagnitudeBy = 1);

	bool sampleZoneChanged(SamplePlaybackGuide* voiceSource, Sample* sample, bool reversed, MarkerType markerType,
	                       LoopType loopingType, int32_t priorityRating, bool forAudioClip = false);
	int32_t getPlaySample(Sample* sample, SamplePlaybackGuide* guide);
	int32_t getLoopCrossfadeIncomingPlaySample(Sample* sample, SamplePlaybackGuide* guide);
	bool stopUsingCache(SamplePlaybackGuide* guide, Sample* sample, int32_t priorityRating, bool loopingAtLowLevel);
	bool possiblySetUpCache(SampleControls* sampleControls, SamplePlaybackGuide* guide, int32_t phaseIncrement,
	                        int32_t timeStretchRatio, int32_t priorityRating, LoopType loopingType);
	bool fudgeTimeStretchingToAvoidClick(Sample* sample, SamplePlaybackGuide* guide, int32_t phaseIncrement,
	                                     int32_t numSamplesTilLoop, int32_t playDirection, int32_t priorityRating);

	uint32_t pendingSamplesLate = 0; // This isn't used for AudioClips. And for samples in STRETCH mode, the exact
	                                 // number isn't relevant - it gets recalculated
	TimeStretcher* timeStretcher = nullptr;

	SampleCache* cache = nullptr;
	bool doneFirstRenderYet = false;
	bool fudging = false;
	bool writingToCache = false; // Value is only valid if cache assigned
	// These three share one byte, so VoiceSample stays the same size with ping-pong (each new bool would otherwise
	// push the members after them along by 4 bytes, and the whole object up to the next 16)
	bool forAudioClip : 1 = false;     // This is a wee bit of a hack - but we need to be able to know this
	bool pingpongReversed : 1 = false; // Each unison part bounces on its own, but they share one guide

private:
	bool loopIncomingTurned : 1 = false; // The loop crossfade's incoming pass runs the other way (ping-pong)

	// Out of line so it doesn't bloat render() and push its hot path out of the instruction cache
	[[gnu::noinline]] void considerStartingLoopCrossfade(SamplePlaybackGuide* guide, Sample* sample,
	                                                     int32_t wantedLength, int32_t priorityRating);
	[[nodiscard]] bool isLoopCrossfading() const { return loopCrossfadeLength != 0; }
	bool finishLoopCrossfade(SamplePlaybackGuide* guide, Sample* sample, LoopType loopingType, int32_t priorityRating);
	void cancelLoopCrossfade();
	void freeLoopIncoming();
	bool readLoopCrossfadeIncoming(SamplePlaybackGuide* guide, Sample* sample, int32_t* outputBuffer,
	                               int32_t numSamples, int32_t numChannels, int32_t numChannelsInOutputBuffer,
	                               int32_t phaseIncrement, int32_t amplitude, int32_t amplitudeIncrement,
	                               int32_t interpolationBufferSize, int32_t whichKernel, int32_t priorityRating);

	struct LoopCrossfadeGains {
		int32_t outgoingAmplitude;
		int32_t outgoingAmplitudeIncrement;
		int32_t incomingAmplitude;
		int32_t incomingAmplitudeIncrement;
		bool done; // The crossfade finishes within this window
	};
	// These are out of line so they don't bloat render() and push its hot path out of the instruction cache
	[[gnu::noinline]] LoopCrossfadeGains getLoopCrossfadeGains(SamplePlaybackGuide* guide, Sample* sample,
	                                                           int32_t numSamples, int32_t phaseIncrement,
	                                                           int32_t amplitude, int32_t amplitudeIncrement);
	[[gnu::noinline]] bool mixInLoopCrossfadeIncoming(SamplePlaybackGuide* guide, Sample* sample, int32_t* outputBuffer,
	                                                  int32_t numSamples, int32_t numChannels,
	                                                  int32_t numChannelsInOutputBuffer, int32_t phaseIncrement,
	                                                  const LoopCrossfadeGains& gains, int32_t interpolationBufferSize,
	                                                  int32_t whichKernel, LoopType loopingType,
	                                                  int32_t priorityRating);

	// Loop crossfade: the next pass through the loop, started early so it can fade in while we fade out. Taken from
	// AudioEngine's LoopCrossfadeReaderPool when the note first crossfades, and given back when the voice ends
	SampleLowLevelReader* loopIncoming = nullptr;
	int32_t loopCrossfadeLength = 0; // In source samples, for the crossfade in progress. 0 when not crossfading

	bool weShouldBeTimeStretchingNow(Sample* sample, SamplePlaybackGuide* guide, int32_t numSamples,
	                                 int32_t phaseIncrement, int32_t timeStretchRatio, int32_t playDirection,
	                                 int32_t priorityRating, LoopType loopingType);
	void switchToReadingCacheFromWriting();
	bool stopReadingFromCache();

	int32_t cacheBytePos = 0;
	uint32_t cacheLoopLengthBytes = 0;
	int32_t cacheLoopEndPointBytes = 0; // 2147483647 means no looping. Will be set to sample end-point if looping
	                                    // there. Gets re-set to 2147483647 when note "released"
	int32_t cacheEndPointBytes = 0; // Will sometimes be the whole length of the sample. Wherever the red marker is. Or
	                                // a little further if it's the full length of the sample, to allow for timestretch
	                                // / interpolation ring-out
};
