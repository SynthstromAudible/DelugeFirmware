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

#include "model/voice/voice_sample.h"
#include "board_config.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "deluge_storage_sample_source.h"
#include "harness/streaming_underrun.h"
#include "libdeluge/memory.h"
#include "memory/stack_guard.h"
#include "model/sample/sample.h"
#include "model/sample/sample_cache.h"
#include "model/sample/sample_controls.h"
#include "model/sample/sample_log.h"
#include "model/sample/sample_read_lease.h"
#include "model/voice/voice_sample_playback_guide.h"
#include "model/voice/voice_sample_stretch_port.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/render_scratch.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "storage/multi_range/multisample_range.h"
import std.compat;
import deluge.dsp.core;
import deluge.base.contract;
import deluge.dsp.fixed.interpolation;
import deluge.dsp.fixed.sample_format;
import deluge.dsp.fixed.sample_read;
import deluge.dsp.fixed.timestretch;

using deluge::dsp::fixed::sample_read::LoopType;

using deluge::dsp::fixed::kInterpolationMaxNumSamples;
using deluge::dsp::fixed::kMaxSampleValue;

using namespace deluge::site::literals;

using deluge::sample::sample_log;

extern "C" {}

void VoiceSample::beenUnassigned(bool wontBeUsedAgain) {
	unassignAllReasons(wontBeUsedAgain);
	endTimeStretching();
}

// You'll normally want to call setupClustersForInitialPlay() after this
void VoiceSample::noteOn(SamplePlaybackGuide* guide, uint32_t samplesLate, int32_t priorityRating) {

	doneFirstRenderYet = false;
	cache = nullptr;

	pendingSamplesLate = samplesLate; // We store this to deal with later, because in order to deal with this we need to
	                                  // know the pitch-adjustment, and that's not calculated yet
	head().phase = deluge::dsp::UQ<24>{};
	head().width_last = 0;
	stretcher = nullptr; // Just in case
	fudging = false;
	forAudioClip = false;
}

// Returns false if error
bool VoiceSample::noteOffWhenLoopEndPointExists(VoiceSamplePlaybackGuide* guide, int32_t priorityRating) {

	if (cache) {
		cacheLoopEndPointBytes = 2147483647;
		return true;
	}
	else {
		if (stretcher != nullptr) {
			return true;
		}
		else {
			return reassessReassessmentLocation(guide, (Sample*)guide->audioFileHolder->audioFile, priorityRating);
			// That's only going to make the chunk boundary later, so no need to check we haven't shot past it I
			// think...
		}
	}
}

void VoiceSample::endTimeStretching() {
	fudging = false;

	if (stretcher != nullptr) {
		// Its end only lets go, so the port needs no guide
		VoiceSampleStretchPort port(*this, *stretchedSample_, nullptr, StretchReadParams{});
		deluge::dsp::fixed::timestretch::StretchContext context = AudioEngine::stretchContext();
		stretcher->end(port, context);
		// The spare head's lease closes with its cursor and the chunks the cursor pinned, as the legacy stretcher's
		// older head closed when the stretcher was recycled
		leases_[1 - newer_] = SampleReadLease{};
		AudioEngine::stretcherUnassigned(stretcher);
		stretcher = nullptr;
		stretchedSample_ = nullptr;
	}
}

void VoiceSample::setupCacheLoopPoints(SamplePlaybackGuide* guide, Sample* sample, LoopType loopingType) {
	uint8_t bytesPerSample = sample->numChannels * sample->byteDepth;

	uint64_t combinedIncrement = ((uint64_t)(uint32_t)cache->phaseIncrement * (uint32_t)cache->timeStretchRatio) >> 24;

	bool endPointIsRightAtEnd =
	    (guide->playDirection == 1)
	        ? (guide->endPlaybackAtByte == sample->audioDataStartPosBytes + sample->audioDataLengthBytes)
	        : (guide->endPlaybackAtByte == sample->audioDataStartPosBytes - bytesPerSample);

	// End point: if it's right at the actual end of the sample, we can just fill the cache til it's full.
	if (endPointIsRightAtEnd) { // Easy
		cacheEndPointBytes = cache->waveformLengthBytes;
	}

	// Otherwise, have to calculate the exact byte at which we're ending
	else { // Hard
		uint32_t endPointBytes =
		    (guide->playDirection == 1)
		        ? guide->endPlaybackAtByte - sample->audioDataStartPosBytes
		        : sample->audioDataStartPosBytes + sample->audioDataLengthBytes - guide->endPlaybackAtByte - 1;
		uint32_t endPointSamples = endPointBytes / bytesPerSample - cache->skipSamplesAtStart;
		uint64_t endPointSamplesBig = (uint64_t)endPointSamples << 24;
		uint32_t endPointCombinedIncrements = (endPointSamplesBig - 1) / combinedIncrement + 1;

		cacheEndPointBytes = endPointCombinedIncrements * kCacheByteDepth * sample->numChannels;

		if (cacheEndPointBytes > cache->waveformLengthBytes) {
			sample_log::debug("{}"_f, cacheEndPointBytes);
			sample_log::debug("{}"_f, cache->waveformLengthBytes);
			if (ALPHA_OR_BETA_VERSION) {
				deluge::contract::fail("E128"_f);
			}
			// Clamp, or cache writing would run past the end of the cache's Cluster array
			cacheEndPointBytes = cache->waveformLengthBytes;
		}
	}

	// No looping
	if (loopingType == LoopType::None) {
		cacheLoopEndPointBytes = 2147483647;
	}

	// Yes looping
	else {

		// Loop start point
		int32_t loopStartPointBytesRaw = guide->getLoopStartPlaybackAtByte();
		uint32_t loopStartPointBytes =
		    (guide->playDirection == 1)
		        ? loopStartPointBytesRaw - sample->audioDataStartPosBytes
		        : sample->audioDataStartPosBytes + sample->audioDataLengthBytes - loopStartPointBytesRaw - 1;
		int32_t loopStartPointSamples = loopStartPointBytes / bytesPerSample - cache->skipSamplesAtStart;
		// The cache starts at the start marker. A loop start before that (loopStartPos isn't validated against
		// startPos, e.g. when loaded from a file) would make the loop longer than the cached part, and jumping back
		// would land before the start of the cache - so loop back to the start of the cache instead.
		if (loopStartPointSamples < 0) {
			loopStartPointSamples = 0;
		}

		// Loop end point
		int32_t loopEndPointBytesRaw = guide->getLoopEndPlaybackAtByte();

		int32_t loopEndPointBytes =
		    (guide->playDirection == 1)
		        ? loopEndPointBytesRaw - sample->audioDataStartPosBytes
		        : sample->audioDataStartPosBytes + sample->audioDataLengthBytes - loopEndPointBytesRaw - 1;
		int32_t loopEndPointSamples = loopEndPointBytes / bytesPerSample - cache->skipSamplesAtStart;

		// Loop length
		uint32_t loopLengthSamples = loopEndPointSamples - loopStartPointSamples;
		uint64_t loopLengthSamplesBig = (uint64_t)loopLengthSamples << 24;
		uint32_t loopLengthCombinedIncrements =
		    (loopLengthSamplesBig + (combinedIncrement >> 1)) / combinedIncrement; // Rounds
		cacheLoopLengthBytes = loopLengthCombinedIncrements * kCacheByteDepth * sample->numChannels;

		// Loop end point again
		uint64_t loopEndPointSamplesBig = (uint64_t)loopEndPointSamples << 24;
		uint32_t loopEndPointCombinedIncrements =
		    (loopEndPointSamplesBig + (combinedIncrement >> 1)) / combinedIncrement; // Rounds
		cacheLoopEndPointBytes = loopEndPointCombinedIncrements * kCacheByteDepth * sample->numChannels;
	}
}

// Returns a status such as LateStartAttemptStatus::WAIT
LateStartAttemptStatus VoiceSample::attemptLateSampleStart(SamplePlaybackGuide* voiceSource, Sample* sample,
                                                           int64_t rawSamplesSinceStart, int32_t numSamples) {

	int32_t bytesPerSample = sample->numChannels * sample->byteDepth;

	int64_t startAtByte =
	    rawSamplesSinceStart * bytesPerSample * voiceSource->playDirection + voiceSource->startPlaybackAtByte;

	// If we've already passed the end of the sample (how would that occur in the real world, again?)
	if ((int64_t)(startAtByte - voiceSource->endPlaybackAtByte) * voiceSource->playDirection >= 0) {
		return LateStartAttemptStatus::FAILURE;
	}

	// Chasing "E366".
	deluge::contract::check((int64_t)(startAtByte - voiceSource->startPlaybackAtByte) * voiceSource->playDirection >= 0,
	                        "E439"_f);

	uint32_t startAtClusterIndex = startAtByte >> Cluster::size_magnitude;
	// This can occur if some overflowing happened on the previous check due to an
	// insanely high rawSamplesSinceStart being supplied due to some other bug.
	// This was a problem around V3.1.0 release, so currently keeping this check
	// even outside of ALPHA_OR_BETA_VERSION.
	deluge::contract::check(startAtClusterIndex < sample->getFirstClusterIndexWithNoAudioData(), "E366"_f);

	int32_t finalClusterIndex = voiceSource->getFinalClusterIndex(sample, cache); // Think this is right...

	// Release any residency left by a previous (re)start attempt before probing afresh -- releasing
	// before acquiring is what lets the outgoing Cluster be the one reused for the new region under
	// RAM pressure. The lease's region-port cursor (its current, pending and prefetched chunks) carries the
	// leases across a defer.
	unassignAllReasons(false);

	// The lease opens its region-port cursor if this is the first residency op for the sample: late-start can be the
	// very first (before any seat), and a null cursor would answer UNAVAILABLE, a spurious FAILURE.
	SampleReadLease& start_lease = lease(*sample, *voiceSource, static_cast<int32_t>(0xFFFFFFFFU));

	// Residency DECISION through the region port. acquire_ex fetches the start cluster, RETAINS its lease
	// as `pending` while LOADING (so the fill survives the defer/retry), and on READY pins it as `current`
	// and prefetches the neighbour.
	//
	// Priority 0 == MOST urgent (the loader queue serves the lowest value first). This voice is
	// already waiting to start -- the note-on deferred rather than dropped because its first cluster
	// was still loading -- so its cluster is the most urgent load in the system. It previously passed
	// 0xFFFFFFFF, the LOWEST urgency, which queued a waiting voice behind every speculative prefetch.
	DelugeRegionState state0 =
	    start_lease.probe_chunk(static_cast<int32_t>(startAtClusterIndex),
		                        voiceSource->playDirection == 1 ? Direction::FORWARD : Direction::REVERSE, 0u);

	// UNAVAILABLE: neither found nor constructed a chunk (no free RAM, or out of range) -- a FAILURE.
	if (state0 == DELUGE_REGION_UNAVAILABLE) {
		return LateStartAttemptStatus::FAILURE;
	}

	// LOADING falls through to the single WAIT site below; its lease is retained by the port as
	// `pending`. READY means the start cluster is loaded -- decide on the neighbour.
	if (state0 == DELUGE_REGION_READY) {

		uint32_t bytesPosWithinCluster = startAtByte & (Cluster::size - 1);

		// The look-ahead neighbour, unless the start cluster IS the final one -- then there is no
		// neighbour. A pure indexed query: acquire_ex already prefetched the neighbour on the READY path
		// above, so this just reads its state.
		bool hasNeighbour = (static_cast<int32_t>(startAtClusterIndex) != finalClusterIndex);
		DelugeRegionState stateN =
		    hasNeighbour
		        ? start_lease.chunk_state(static_cast<int32_t>(startAtClusterIndex) + voiceSource->playDirection)
		        : DELUGE_REGION_UNAVAILABLE;

		// No neighbour, neighbour READY, or neighbour UNAVAILABLE (out of range / RAM-failed prefetch) is
		// good-to-go -- a missing neighbour from any cause is fine. Only a LOADING neighbour gives pause.
		if (stateN != DELUGE_REGION_LOADING) {
goodToGo:
			// Commit the note-start by seating the head on the start chunk through its lease, which takes the
			// lease's own pin. The decision above already acquired the start chunk through the same cursor
			// (pinned as its current, the neighbour prefetched); this re-acquires the same index, which the port
			// makes idempotent (acquire_ex drops the duplicate lease when the cursor's current already holds the
			// chunk), and the standing prefetch is already the neighbour. The priority differs from the
			// decision's (0, most urgent) and need not match: the re-acquire hits the pinned current and enqueues
			// nothing.
			if (ReadHead::place(head(), start_lease,
			                    static_cast<int32_t>((startAtByte - sample->audioDataStartPosBytes)
			                                         / static_cast<uint32_t>(sample->numChannels * sample->byteDepth)),
			                    voiceSource->playDirection == 1 ? Direction::FORWARD : Direction::REVERSE)
			    != deluge::dsp::fixed::sample_read::Residency::READY) {
				// The start cluster was resident-and-loaded a few statements ago (checked above), so a false
				// here is a shouldn't-happen (reclaimed in the zero-gap, or out of range). Take the same
				// defer-and-retry the not-loaded checks below take — never a drop — and converge on the single
				// WAIT/noteUnderrunWait site so it stays "exactly one place".
				goto waitForResidency;
			}

			pendingSamplesLate = 0;

			return LateStartAttemptStatus::SUCCESS;
		}

		// Or, if we're actually not very far into the first Cluster, that's fine too - the second one should still have
		// time to load
		else {
			int32_t numBytesIn;
			if (voiceSource->playDirection == 1) {
				numBytesIn = bytesPosWithinCluster;
			}
			else {
				numBytesIn = Cluster::size - bytesPosWithinCluster;
			}

			if (numBytesIn < (Cluster::size >> 1)) {
				goto goodToGo;
			}
		}
	}

	// If still here, that didn't work, so we have to wait, and come back later when hopefully some loading has taken
	// place
waitForResidency:
	pendingSamplesLate += numSamples;
#if DELUGE_UNDERRUN_COUNTERS
	// The streaming-underrun harness's primary signal: this is the single convergence point for both
	// residency misses above - the start cluster still LOADING, or its neighbour LOADING and we're too
	// far into the start cluster to spare it the time - so one counter increment here captures either
	// miss as one WAIT-class underrun (voice playback deferred, not dropped).
	deluge::harness::noteUnderrunWait();
#endif
	return LateStartAttemptStatus::WAIT;
}

// Returns false if becoming unassigned now
bool VoiceSample::fudgeTimeStretchingToAvoidClick(Sample* sample, SamplePlaybackGuide* guide, int32_t phaseIncrement,
                                                  int32_t numSamplesTilLoop, int32_t playDirection,
                                                  int32_t priorityRating) {

	sample_log::debug("fudging  {}"_f, numSamplesTilLoop);

	stretcher = AudioEngine::solicitStretcher();
	if (stretcher == nullptr) {
		sample_log::warn("fudging FAIL!!!!"_f);
		return true; // That failed, but no need to unassign
	}
	stretchedSample_ = sample;

	// The play byte may lie before the data's start (as in weShouldBeTimeStretchingNow, after leaving a cache)
	const deluge::dsp::fixed::timestretch::SourcePosition position =
	    deluge::dsp::fixed::timestretch::SourcePosition::from_play_byte(getPlayByteLowLevel(sample, guide),
		                                                                sample->audioDataStartPosBytes,
		                                                                sample->numChannels * sample->byteDepth);
	VoiceSampleStretchPort port(
	    *this, *sample, guide, StretchReadParams{.phase_increment = phaseIncrement, .priority_rating = priorityRating});
	deluge::dsp::fixed::timestretch::StretchContext context = AudioEngine::stretchContext();
	const deluge::dsp::fixed::timestretch::SampleStretcher::Motion motion{
	    .ratio = deluge::dsp::fixed::timestretch::Ratio::from_raw(kMaxSampleValue),
	    .increment = deluge::dsp::fixed::sample_read::Increment::from_raw(static_cast<uint32_t>(phaseIncrement)),
	    .direction = playDirection == 1 ? deluge::dsp::fixed::sample_read::Direction::FORWARD
		                                : deluge::dsp::fixed::sample_read::Direction::REVERSE};
	if (!stretcher->begin(port, context, position, motion, LoopType::None,
	                      deluge::dsp::fixed::timestretch::SampleStretcher::Fudge{numSamplesTilLoop})) {
		sample_log::warn("fudging FAIL!!!!"_f);
		return false; // It's too late to salvage anything - our play pos has probably been mucked around
	}

	bool success = reassessReassessmentLocation(
	    guide, sample,
	    priorityRating); // Got to - because time stretching affects the reader's adherence to markers
	// That's only going to make the chunk boundary later, so no need to check we haven't shot past it I think...
	if (!success) {
		sample_log::warn("fudging FAIL!!!!"_f);
		return false;
	}

	fudging = true;

	return true;
}

// Returns false if becoming unassigned now
bool VoiceSample::weShouldBeTimeStretchingNow(Sample* sample, SamplePlaybackGuide* guide, int32_t numSamples,
                                              int32_t phaseIncrement, int32_t timeStretchRatio, int32_t playDirection,
                                              int32_t priorityRating, LoopType loopingType,
                                              const deluge::dsp::fixed::timestretch::CacheWindow* leavingCache) {
	VoiceSampleStretchPort port(
	    *this, *sample, guide,
	    StretchReadParams{.phase_increment = phaseIncrement, .priority_rating = priorityRating, .loop = loopingType});
	deluge::dsp::fixed::timestretch::StretchContext context = AudioEngine::stretchContext();
	const deluge::dsp::fixed::timestretch::SampleStretcher::Motion motion{
	    .ratio = deluge::dsp::fixed::timestretch::Ratio::from_raw(static_cast<uint32_t>(timeStretchRatio)),
	    .increment = deluge::dsp::fixed::sample_read::Increment::from_raw(static_cast<uint32_t>(phaseIncrement)),
	    .direction = playDirection == 1 ? deluge::dsp::fixed::sample_read::Direction::FORWARD
		                                : deluge::dsp::fixed::sample_read::Direction::REVERSE};

	// If not set up yet, do it
	if (stretcher == nullptr) {
		stretcher = AudioEngine::solicitStretcher();
		if (stretcher == nullptr) {
			return false;
		}
		stretchedSample_ = sample;

		// May be before the data's start, particularly reversed and just after leaving a cache
		const deluge::dsp::fixed::timestretch::SourcePosition position =
		    deluge::dsp::fixed::timestretch::SourcePosition::from_play_byte(getPlayByteLowLevel(sample, guide),
			                                                                sample->audioDataStartPosBytes,
			                                                                sample->numChannels * sample->byteDepth);
		deluge::dsp::fixed::timestretch::SampleStretcher::Opening opening =
		    deluge::dsp::fixed::timestretch::SampleStretcher::Plain{};
		if (leavingCache != nullptr) {
			opening = deluge::dsp::fixed::timestretch::SampleStretcher::FromCacheTail{.window = *leavingCache,
			                                                                          .channels = sample->numChannels};
		}
		(void)stretcher->begin(port, context, position, motion, loopingType, opening);
		bool success = reassessReassessmentLocation(
		    guide, sample,
		    priorityRating); // Got to - because time stretching affects the reader's adherence to markers
		// That's only going to make the chunk boundary later, so no need to check we haven't shot past it I think...
		if (!success) {
			return false;
		}
	}

	// Read some perc cache: a few blocks ahead, more while writing a cache, as P4 says
	stretcher->prepare(port, context, motion, numSamples, cache != nullptr && writingToCache);
	return true;
}

std::optional<deluge::dsp::fixed::timestretch::CacheWindow> VoiceSample::cacheWindow(SampleCache* leaving) const {
	const int32_t clusterIndex = cacheBytePos >> Cluster::size_magnitude;
	const int32_t bytePosWithinCluster = cacheBytePos & (Cluster::size - 1);
	const int32_t bytesAhead = leaving->writeBytePos - cacheBytePos;
	ComputedChunk* cluster = bytesAhead > 0 ? leaving->getCluster(clusterIndex) : nullptr;
	if (cluster == nullptr) {
		// Nothing written ahead, or its chunk gone: C1 copies nothing
		return deluge::dsp::fixed::timestretch::CacheWindow{.frame_origin = nullptr,
		                                                    .chunk_offset = bytePosWithinCluster,
		                                                    .chunk_size = static_cast<int32_t>(Cluster::size),
		                                                    .bytes_written_ahead = bytesAhead > 0 ? 0 : bytesAhead};
	}
	return deluge::dsp::fixed::timestretch::CacheWindow{
	    .frame_origin =
	        reinterpret_cast<const std::byte*>(cluster->frame_read_origin(bytePosWithinCluster, kCacheByteDepth)),
	    .chunk_offset = bytePosWithinCluster,
	    .chunk_size = static_cast<int32_t>(Cluster::size),
	    .bytes_written_ahead = bytesAhead};
}

bool VoiceSample::stopReadingFromCache() {
	// Have to check Cluster is loaded, because we chose not to check this before, cos we didn't know if we'd actually
	// be reading from it.
	// The cache-fallback residency check, expressed against the region port. A lease holds a chunk only after a
	// successful (loaded) acquire (its seat, its move on and the cache resync all keep only a READY one), so a held
	// chunk is by construction a loaded one, and the check reduces exactly to `!hasCurrentRegion()`, matching the
	// drop decision at the lease's move on.
	if (!hasCurrentRegion()) {
#if DELUGE_UNDERRUN_COUNTERS
		// The streaming-underrun harness's UNASSIGN-class signal: the cache-stop path found the
		// Cluster it needs to fall back to isn't loaded (or isn't even held), so the caller
		// (stopUsingCache -> e.g. AudioClip::resumePlayback) is about to do an instant voice
		// unassign rather than merely deferring - a dropped voice, harder than a WAIT.
		deluge::harness::noteUnderrunUnassign();
#endif
		return false; // If it's not loaded we're screwed - do instant unassign
	}

	// .. we have to get reading to read normally, un-cached, so set some stuff up
	head().width_last = 0;
	return true;
}

// Returns false if fail, which can happen if we've actually ended up past the finalClusterIndex cos we were reading
// cache before
bool VoiceSample::stopUsingCache(SamplePlaybackGuide* guide, Sample* sample, int32_t priorityRating,
                                 bool loopingAtLowLevel) {

	// If we were *writing* to the cache, nothing needs to change other than our discarding it. But if we were reading
	// from it...
	if (!writingToCache) {

		if (!stopReadingFromCache()) {
			return false;
		}
		// If time-stretching needs to be started back up, that'll happen below in call to considerTimeStretching()
	}

	cache = nullptr;

	// Now that cache is off, the reader probably needs to obey loop points (if no time stretching),
	// Although, as a side note, if we just abandoned reading cache, we might be just about to set time stretching up.
	// if (shouldObeyMarkers()) {	// Nope, we need to do this always now (fix Dec 2023), otherwise if a user does
	// something like change the tempo causing an AudioClip to change pitch
	// and abandon its cache, well it won't get its chunk boundary set up if we don't do
	// this. Well, this only previously caused problems when shouldObeyMarkers() returned false - so only for
	// AudioClips, and only ones which weren't time-stretching (so had their pitch/speed set to LINKED and the audio was
	// being sped up or down like a record).

	// Now that we'll be reading the raw Sample source, we'll need to re-acquire the head's chunk under
	// the markers it now obeys, so make this call. Also (I think) another reason for this call is that while writing
	// cache, low-level loop points aren't obeyed and we loop at the writing-to-cache level instead?
	bool stillGoing =
	    reassessReassessmentLocation(guide, sample,
		                             priorityRating); // Returns false if fail, which can happen if we've actually ended
		                                              // up past the finalClusterIndex cos we were reading cache before
	if (!stillGoing) {
		return false;
	}

	// This step added Sept 2020 after finding another similar bug which made me fairly sure this needs to be here, to
	// ensure the head's cursor isn't past the new chunk boundary
	stillGoing = changeClusterIfNecessary(guide, sample, loopingAtLowLevel, priorityRating);
	if (!stillGoing) {
		return false;
	}

	return true;
}

SampleReadLease& VoiceSample::lease(Sample& sample, SamplePlaybackGuide& guide, int32_t priority_rating) {
	leases_[newer_].bind(sample, guide, priority_rating, shouldObeyMarkers());
	return leases_[newer_];
}

deluge::dsp::fixed::sample_read::ReadFacts VoiceSample::readFacts(const Sample& sample,
                                                                  const SamplePlaybackGuide& guide) {
	return deluge::dsp::fixed::sample_read::ReadFacts{.data_start_byte =
	                                                      static_cast<int32_t>(sample.audioDataStartPosBytes),
	                                                  .end_byte = static_cast<int32_t>(guide.endPlaybackAtByte),
	                                                  .channels = static_cast<int8_t>(sample.numChannels),
	                                                  .byte_depth = static_cast<int8_t>(sample.byteDepth)};
}

int32_t VoiceSample::loopStartFrame(SamplePlaybackGuide* guide, Sample* sample) {
	return (guide->getBytePosToStartPlayback(true) - static_cast<int32_t>(sample->audioDataStartPosBytes))
	       / (sample->numChannels * sample->byteDepth);
}

RegionOutcome VoiceSample::setupClusersForInitialPlay(SamplePlaybackGuide* guide, Sample* sample,
                                                      int32_t byte_overshoot, bool just_looped,
                                                      int32_t priority_rating) {
	if (sample->unplayable) {
		return RegionOutcome::Unavailable;
	}
	const int32_t byte = guide->getBytePosToStartPlayback(just_looped) + (byte_overshoot * guide->playDirection);
	const int32_t offset = byte - static_cast<int32_t>(sample->audioDataStartPosBytes);
	if (offset < 0 || offset >= static_cast<int32_t>(sample->audioDataLengthBytes)) {
		return RegionOutcome::Unavailable; // out of range: no amount of waiting fixes this
	}
	// The legacy's seat froze on a reader still holding a chunk, so every caller had let go; a lease still holding
	// one lets go here, rather than taking the walk's move for a neighbouring chunk
	SampleReadLease& seat_lease = lease(*sample, *guide, priority_rating);
	seat_lease.let_go();
	const deluge::dsp::fixed::sample_read::Residency residency =
	    ReadHead::place(head(), seat_lease, offset / (sample->numChannels * sample->byteDepth),
		                guide->playDirection == 1 ? Direction::FORWARD : Direction::REVERSE);
	switch (residency) {
	case deluge::dsp::fixed::sample_read::Residency::READY:
		return RegionOutcome::Ready;
	case deluge::dsp::fixed::sample_read::Residency::LOADING:
		return RegionOutcome::Loading;
	default:
		return RegionOutcome::Unavailable;
	}
}

bool VoiceSample::changeClusterIfNecessary(SamplePlaybackGuide* guide, Sample* sample, bool looping_at_low_level,
                                           int32_t priority_rating) {
	if (!hasCurrentRegion()) {
		return true;
	}
	const ReadHead::ReadBounds bounds{
	    .loop_start_frame = looping_at_low_level ? std::optional<int32_t>(loopStartFrame(guide, sample)) : std::nullopt,
	    .endless_silence = false};
	return ReadHead::walk(head(), lease(*sample, *guide, priority_rating), bounds,
	                      guide->playDirection == 1 ? Direction::FORWARD : Direction::REVERSE);
}

bool VoiceSample::reassessReassessmentLocation(SamplePlaybackGuide* guide, Sample* sample, int32_t priority_rating) {
	return lease(*sample, *guide, priority_rating)
	    .reacquire(guide->playDirection == 1 ? Direction::FORWARD : Direction::REVERSE);
}

int32_t VoiceSample::getPlayByteLowLevel(Sample* sample, SamplePlaybackGuide* guide,
                                         bool compensate_for_interpolation_buffer) {
	return ReadHead::play_byte(head(), readFacts(*sample, *guide),
	                           guide->playDirection == 1 ? Direction::FORWARD : Direction::REVERSE,
	                           compensate_for_interpolation_buffer);
}

void VoiceSample::unassignAllReasons([[maybe_unused]] bool wont_be_used_again) {
	leases_[newer_].let_go();
}

static_assert(TimeStretch::kDefaultFirstHopLength >= SSI_TX_BUFFER_NUM_SAMPLES,
              "problems with crossfading out of cache into a new stretcher");

// Returning false means instant unassign
bool VoiceSample::render(SamplePlaybackGuide* guide, deluge::dsp::Q<31>* __restrict__ outputBuffer, int32_t numSamples,
                         Sample* sample, int32_t sampleSourceNumChannels, LoopType loopingType, int32_t phaseIncrement,
                         int32_t timeStretchRatio, int32_t amplitude, int32_t amplitudeIncrement,
                         int32_t interpolationBufferSize, InterpolationMode desiredInterpolationMode,
                         int32_t priorityRating) {
#if DELUGE_UNDERRUN_COUNTERS
	deluge::harness::noteVoiceRender();
#endif

	int32_t playDirection = guide->playDirection;

	// The Sample and its audio data are in SDRAM and always cold by the next render, so get them on their way before
	// the setup below. Assumes 16-bit, which most samples are; the hardware prefetcher picks up any more after that
	__builtin_prefetch(sample);
	__builtin_prefetch((char*)sample + 32);
	__builtin_prefetch((char*)sample + 64);
	int32_t prefetchBytes = std::min<int32_t>(
	    (((uint64_t)(numSamples * sampleSourceNumChannels * 2) * (uint32_t)phaseIncrement) >> 24) + 32, 512);
	{
		const Direction direction = playDirection == 1 ? Direction::FORWARD : Direction::REVERSE;
		for (int32_t h = 0; h < (stretcher != nullptr ? 2 : 1); h++) {
			const auto which = static_cast<uint8_t>(h == 0 ? newer_ : 1 - newer_);
			leases_[which].bind(*sample, *guide, priorityRating, shouldObeyMarkers());
			if (const auto* reading = std::get_if<ReadHead::Reading>(&heads_[which].cursor)) {
				leases_[which].prefetch(reading->frame, prefetchBytes, direction);
			}
		}
	}

	// If there's a cache, check some stuff. Do this first, cos this can cause us to return
	// unlikely - if there is a cache this render will be fast, if not we definitely don't want to waste time looking
	if (cache) [[unlikely]] {

		// If relevant params have changed since before, we have to stop using the cache which those params previously
		// described
		if (phaseIncrement != cache->phaseIncrement || timeStretchRatio != cache->timeStretchRatio
		    || (phaseIncrement != kMaxSampleValue
		        && (desiredInterpolationMode != InterpolationMode::Smooth
		            || (interpolationBufferSize <= 2 && writingToCache)))) {

			bool needToAvoidClick = (!writingToCache && cache->timeStretchRatio != kMaxSampleValue);
			SampleCache* oldCache = cache;
			bool success = stopUsingCache(guide, sample, priorityRating, loopingType == LoopType::LowLevel);
			if (!success) {
				return false;
			}

			// Avoid click if cancelling reading time-stretched cache
			if (needToAvoidClick) {

				// The new stretcher's older head is the cache's tail (C1 to C3)
				const std::optional<deluge::dsp::fixed::timestretch::CacheWindow> leaving = cacheWindow(oldCache);
				success = weShouldBeTimeStretchingNow(sample, guide, numSamples, phaseIncrement, timeStretchRatio,
				                                      playDirection, priorityRating, loopingType,
				                                      leaving ? &*leaving : nullptr);
				if (!success) {
					return false;
				}
				goto timeStretchingConsidered;
			}
		}

		// Or, if a Cluster got stolen, we're in trouble
		else if (cache->writeBytePos < cacheBytePos) {
			bool success = stopUsingCache(guide, sample, priorityRating, loopingType == LoopType::LowLevel);
			if (!success) {
				return false;
			}
		}

		// Or if no Clusters got stolen, check some other stuff
		else {
			if (writingToCache) { // Writing

				if (cache->writeBytePos > cacheBytePos) { // Could this really happen?
					sample_log::debug("cache written to by someone else"_f);
					switchToReadingCacheFromWriting();
				}
			}

			else { // Reading

				// If cache is time-stretched and we're almost at the end of what was written, we'd better switch out of
				// cache-reading mode now so we can use that last little bit of the cache to crossfade smoothly out of
				// it
				if (timeStretchRatio != kMaxSampleValue && cache->writeBytePos < cacheEndPointBytes
				    && cache->writeBytePos < cacheLoopEndPointBytes
				    && cache->writeBytePos
				           < cacheBytePos
				                 + (TimeStretch::kDefaultFirstHopLength * kCacheByteDepth * sampleSourceNumChannels)) {

					bool success = stopReadingFromCache();
					if (!success) {
						return false;
					}

					// Beware - having just stopped reading from cache, the head's cursor might be way out of bounds,
					// potentially delivering even a negative sample / byte number. This needs to be maintained
					// cohesively until it's ultimately dealt with.

					const std::optional<deluge::dsp::fixed::timestretch::CacheWindow> leaving = cacheWindow(cache);
					success = weShouldBeTimeStretchingNow(sample, guide, numSamples, phaseIncrement, timeStretchRatio,
					                                      playDirection, priorityRating, loopingType,
					                                      leaving ? &*leaving : nullptr);
					if (!success) {
						return false;
					}

					// Check that all that setting up didn't steal any of our cache to the left of where we are now - in
					// which case we can't continue to write to it, and there's nothing else we want it for, so forget
					// about it. Also can't continue to write if doing linear interpolation now
					if (cache->writeBytePos < cacheBytePos
					    || (phaseIncrement != kMaxSampleValue
					        && interpolationBufferSize != kInterpolationMaxNumSamples)) {
						cache = nullptr;
					}

					// Or if we're still all good
					else {
						cache->setWriteBytePos(
						    cacheBytePos); // Re-write the last little bit of the cache, from where we are now
						writingToCache = true;
					}

					goto timeStretchingConsidered;
				}
			}
		}
	}

	// If not reading from a cache (but possibly writing to one)...
	if (!cache || writingToCache) {

		// If we should be time stretching now...
		if (timeStretchRatio != kMaxSampleValue) {
			bool stillGoing = weShouldBeTimeStretchingNow(sample, guide, numSamples, phaseIncrement, timeStretchRatio,
			                                              playDirection, priorityRating, loopingType);
			if (!stillGoing) {
				return false;
			}

			// If writing to cache, there's a chance that setting up time stretching and generating perc data could have
			// stolen Clusters, so we might have to stop writing to cache
			if (cache && writingToCache) {
				if (cache->writeBytePos < cacheBytePos) {
					bool success = stopUsingCache(guide, sample, priorityRating, loopingType == LoopType::LowLevel);
					if (!success) {
						return false;
					}
				}
			}
		}

		// If we shouldn't be time stretching now, but if it remains set up from before, stop it. We'd know there's no
		// cache in this case
		else {
			if (stretcher != nullptr && !fudging) [[unlikely]] {

				// We're only allowed to stop once all the play-pos's line up, otherwise there's a big ol' click (E1)
				VoiceSampleStretchPort port(*this, *sample, guide, StretchReadParams{});
				const bool synced = guide->sequenceSyncLengthTicks != 0;
				const bool canExit =
				    stretcher->may_end(port, deluge::dsp::fixed::timestretch::Ratio::from_raw(kMaxSampleValue), synced,
					                   synced ? guide->getNumSamplesLaggingBehindSync(this) : 0);
				if (canExit) {
					sample_log::debug("time stretcher no longer needed"_f);
					endTimeStretching();
					bool stillGoing =
					    reassessReassessmentLocation(guide, sample,
						                             priorityRating); // Got to - because time stretching affects the
						                                              // the reader's adherence to markers
					if (!stillGoing) {
						return false;
					}

					// Bugfix Sept 2020. Could end up beyond chunk boundary otherwise, violating assumptions if
					// playing Sample at non-native rate.
					stillGoing =
					    changeClusterIfNecessary(guide, sample, loopingType == LoopType::LowLevel, priorityRating);
					if (!stillGoing) {
						return false;
					}
					// Or, if changeClusterIfNecessary() returns false, should we continue outputting those zeros
					// through the interpolation buffer for a bit or something?
				}
			}
		}
	}

timeStretchingConsidered:

	int32_t bytesPerSample = sampleSourceNumChannels * sample->byteDepth;
	deluge::dsp::Q<31>* __restrict__ outputBufferWritePos = outputBuffer;
	int32_t numChannelsInOutputBuffer = (sampleSourceNumChannels == 2 && AudioEngine::renderInStereo) ? 2 : 1;
	int32_t whichKernel;
	uint64_t combinedIncrement;

	// X4's set-up: the voice's amplitude moved up for its mix, more when pitched and when stretching. The render's
	// amplitude and step are words (stepped by whole multiples of the step), so they cross to the typed set-up and back
	{
		const deluge::dsp::fixed::timestretch::StretchAmplitude up = deluge::dsp::fixed::timestretch::stretch_amplitude(
		    deluge::dsp::Q<31>::from_raw(amplitude), deluge::dsp::Q<31>::from_raw(amplitudeIncrement),
		    phaseIncrement != kMaxSampleValue, stretcher != nullptr);
		amplitude = up.amplitude.raw();
		amplitudeIncrement = up.step.raw();
	}

	// If pitch adjusting
	if (phaseIncrement != kMaxSampleValue) {
		whichKernel = deluge::dsp::fixed::WindowedSincKernel::variant_for(phaseIncrement);
	}

	if (stretcher != nullptr) {
		combinedIncrement = deluge::dsp::fixed::timestretch::combined_increment(
		    deluge::dsp::fixed::timestretch::Ratio::from_raw(static_cast<uint32_t>(timeStretchRatio)),
		    deluge::dsp::fixed::sample_read::Increment::from_raw(static_cast<uint32_t>(phaseIncrement)));
	}

	// The stretcher's port and motion for this block's parts
	const deluge::dsp::fixed::timestretch::SampleStretcher::Motion stretchMotion{
	    .ratio = deluge::dsp::fixed::timestretch::Ratio::from_raw(static_cast<uint32_t>(timeStretchRatio)),
	    .increment = deluge::dsp::fixed::sample_read::Increment::from_raw(static_cast<uint32_t>(phaseIncrement)),
	    .direction = playDirection == 1 ? deluge::dsp::fixed::sample_read::Direction::FORWARD
		                                : deluge::dsp::fixed::sample_read::Direction::REVERSE};
	auto stretchParams = [&](int32_t channelsAfterCondensing) {
		return StretchReadParams{.phase_increment = phaseIncrement,
		                         .interpolation_width = interpolationBufferSize,
		                         .kernel = phaseIncrement != kMaxSampleValue ? whichKernel : 0,
		                         .channels_after_condensing = channelsAfterCondensing,
		                         .priority_rating = priorityRating,
		                         .loop = loopingType};
	};
	auto stretchPart = [&](int32_t frames, int32_t outChannels) {
		return deluge::dsp::fixed::timestretch::SampleStretcher::Part{.frames = frames,
		                                                              .motion = stretchMotion,
		                                                              .loop = loopingType,
		                                                              .writing_cache = cache != nullptr,
		                                                              .cache_in_use = cache != nullptr,
		                                                              .out_channels = outChannels};
	};
	VoiceSampleStretchPort stretchPort(*this, *sample, guide, stretchParams(numChannelsInOutputBuffer));
	deluge::dsp::fixed::timestretch::StretchContext stretchContext = AudioEngine::stretchContext();

	// Loop over and over until we've read all the samples we want, until numSamples is 0

	// Replaying cached stuff!
	// again unlikely since this is the fast case
	if (cache && !writingToCache) [[unlikely]] {

readCachedWindow:

		int32_t numSamplesThisCacheRead = numSamples;

		// If we've reached the loop end point...
		int32_t bytesTilLoopEndPoint = cacheLoopEndPointBytes - cacheBytePos;
		if (bytesTilLoopEndPoint <= 0) { // Might be less than 0 if it was just changed... although the code that does
		                                 // that is suppose to also detect that we're past it and restart the loop...
			sample_log::debug("Loop endpoint reached, reading cache"_f);
			// Jump back to the loop start point. We'll find out in a moment whether that Cluster still exists (though
			// it will if the one we were just at existed)
			cacheBytePos -= cacheLoopLengthBytes;
			goto readCachedWindow;
		}

		// If we've reached the actual end of the (unlooped) waveform
		int32_t bytesTilWaveformEnd = cacheEndPointBytes - cacheBytePos;
		if (bytesTilWaveformEnd <= 0) { // Probably couldn't actually get below 0?
			return false;
		}

		// If we've reached the exact end of what's been written to the cache...
		int32_t bytesTilCacheEnd = cache->writeBytePos - cacheBytePos;
		if (bytesTilCacheEnd == 0) {

			// If we're here, then timeStretchRatio should be kMaxSampleValue, and phaseIncrement should *not*
			// This should have been caught and dealt with above
			if constexpr (ALPHA_OR_BETA_VERSION) {
				deluge::contract::check(timeStretchRatio == kMaxSampleValue, "E240"_f);
			}
			// If this were the case, there'd be no reason to have a cache
			if constexpr (ALPHA_OR_BETA_VERSION) {
				deluge::contract::check(phaseIncrement != kMaxSampleValue, "E241"_f);
			}

			if (!stopReadingFromCache()) {
				return false;
			}

			// If linear interpolation, no cache writing (or anything) allowed
			if (interpolationBufferSize != kInterpolationMaxNumSamples) {
				cache = nullptr;
			}

			// Otherwise, record more data into the cache
			else {
				writingToCache = true;
			}

			// Now that we'll be reading the raw Sample source, we'll need to re-acquire the head's chunk under
			// the markers it now obeys, so make this call. Also (I think) another reason for this call is that while
			// writing cache, low-level loop points aren't obeyed and we loop at the writing-to-cache level instead?
			bool stillGoing = reassessReassessmentLocation(
			    guide, sample,
			    priorityRating); // Returns false if fail, which can happen if we've actually ended up past the
				                 // finalClusterIndex cos we were reading cache before
			// TODO: need to call changeClusterIfNecessary()? Or are we guaranteed not to have passed that loop point /
			// reassessment location?
			if (!stillGoing) {
				return false;
			}

			// This step added Sept 2020 after finding another similar bug which made me fairly sure this needs to be
			// here, to ensure the head's cursor isn't past the new chunk boundary
			stillGoing = changeClusterIfNecessary(guide, sample, loopingType == LoopType::LowLevel, priorityRating);
			if (!stillGoing) {
				return false;
			}

			// We know there's no time stretching - see above

			goto uncachedPlayback;
		}

		// This shouldn't happen - it gets checked for up at the start
		else if (bytesTilCacheEnd < 0) {
			if (ALPHA_OR_BETA_VERSION) {
				deluge::contract::fail("E164"_f);
			}
			return false; // Would otherwise read past the end of the cache Cluster
		}

		int32_t cachedClusterIndex = cacheBytePos >> Cluster::size_magnitude;
		int32_t bytePosWithinCluster = cacheBytePos & (Cluster::size - 1);

		ComputedChunk* cacheCluster = cache->getCluster(cachedClusterIndex);
		// If it got stolen - but we should have already detected this above
		if constexpr (ALPHA_OR_BETA_VERSION) {
			deluge::contract::check(cacheCluster, "E157"_f);
		}
		int32_t* __restrict__ readPos =
		    (int32_t*)cacheCluster->frame_read_origin(bytePosWithinCluster, kCacheByteDepth);

		int32_t sampleRead[2]; // Somehow works out a tiny bit faster having it as an array

		sampleRead[0] = *readPos; // Do first read up here so there's time for the processor to access the memory

		int32_t bytesTilCacheClusterEnd = Cluster::size - bytePosWithinCluster;

		int32_t bytesTilThisWindowEnd = std::min(bytesTilCacheClusterEnd, bytesTilCacheEnd);
		bytesTilThisWindowEnd = std::min(bytesTilThisWindowEnd, bytesTilLoopEndPoint);
		bytesTilThisWindowEnd = std::min(bytesTilThisWindowEnd, bytesTilWaveformEnd);

		int32_t samplesTilThisWindowEnd;
		if constexpr (kCacheByteDepth == 3) {
			// Divide by a constant for each channel count, so it's a multiply rather than a call to the software divide
			samplesTilThisWindowEnd =
			    ((sampleSourceNumChannels == 2) ? (uint32_t)(bytesTilThisWindowEnd - 1) / (2 * kCacheByteDepth)
				                                : (uint32_t)(bytesTilThisWindowEnd - 1) / kCacheByteDepth)
			    + 1; // Round up
		}
		else {
			samplesTilThisWindowEnd = bytesTilThisWindowEnd >> kCacheByteDepthMagnitude;
			if (sampleSourceNumChannels == 2) {
				samplesTilThisWindowEnd >>= 1;
			}
		}

		if (samplesTilThisWindowEnd < numSamplesThisCacheRead) {
			numSamplesThisCacheRead =
			    samplesTilThisWindowEnd; // Only do this after we're sure we're not cancelling caching
		}

		if constexpr (ALPHA_OR_BETA_VERSION) {
			deluge::contract::check(numSamplesThisCacheRead > 0, "E156"_f);
		}

		// Ok, now we know how many samples we can read from the cache right now. Do it.
		// Note: I tried putting this loop in another function, but it just wasn't quite as fast, even with it set to
		// inline.
		deluge::dsp::Q<31> const* const oscBufferEndNow =
		    outputBufferWritePos + numSamplesThisCacheRead * numChannelsInOutputBuffer;

		while (true) {

			const deluge::dsp::Q<31> existingValueL = *outputBufferWritePos;

			readPos = (int32_t*)((char*)readPos + kCacheByteDepth);

			if (sampleSourceNumChannels == 2) {
				sampleRead[1] = *readPos;
				readPos = (int32_t*)((char*)readPos + kCacheByteDepth);

				// If condensing to mono, do that now
				if (numChannelsInOutputBuffer == 1) {
					sampleRead[0] = ((sampleRead[0] >> 1) + (sampleRead[1] >> 1));
				}
			}

			amplitude += amplitudeIncrement;

			// Mono / left channel (or stereo condensed to mono): the cache's words are Q31 samples. The amplitude is
			// render's word, stepped by integer multiples of its increment.
			const auto level = deluge::dsp::Q<31>::from_raw(amplitude);
			*outputBufferWritePos = deluge::dsp::fixed::sample_read::mixed_in(
			    existingValueL, deluge::dsp::Q<31>::from_raw(sampleRead[0]), level);
			outputBufferWritePos++;

			// Right channel. Surprisingly, putting this as an "else" inside the above "numChannels == 2" was slightly
			// slower
			if (numChannelsInOutputBuffer == 2) {
				const deluge::dsp::Q<31> existingValueR = *outputBufferWritePos;
				*outputBufferWritePos = deluge::dsp::fixed::sample_read::mixed_in(
				    existingValueR, deluge::dsp::Q<31>::from_raw(sampleRead[1]), level);
				outputBufferWritePos++;
			}

			if (outputBufferWritePos == oscBufferEndNow) {
				break;
			}

			sampleRead[0] = *readPos;
		}

		cacheBytePos += numSamplesThisCacheRead * kCacheByteDepth * sampleSourceNumChannels;

		// Need to also keep track of the un-cached play-pos so we can switch back if needed

		uint32_t cacheSamplePos = 0;
		if constexpr (kCacheByteDepth == 3) {
			cacheSamplePos = (uint32_t)cacheBytePos / kCacheByteDepth;
		}
		else {
			cacheSamplePos = cacheBytePos >> kCacheByteDepthMagnitude;
		}

		if (sampleSourceNumChannels == 2) {
			cacheSamplePos >>= 1;
		}
		uint64_t combinedIncrement = ((uint64_t)(uint32_t)phaseIncrement * (uint32_t)timeStretchRatio) >> 24;
		uint64_t uncachedSamplePosBig = (uint64_t)cacheSamplePos * combinedIncrement;
		int32_t uncachedSamplePos = (int32_t)(uncachedSamplePosBig >> 24) + cache->skipSamplesAtStart;
		int32_t uncachedBytePos = (playDirection == 1)
		                              ? sample->audioDataStartPosBytes + uncachedSamplePos * bytesPerSample
		                              : sample->audioDataStartPosBytes + sample->audioDataLengthBytes
		                                    - (uncachedSamplePos + 1) * bytesPerSample;

		int32_t uncachedClusterIndex = uncachedBytePos >> Cluster::size_magnitude;

		// Sometimes our cache will extend a little beyond the end of the waveform (to capture the interpolation or
		// time-stretching ring-out). It's basically ok for our current Cluster index and the head's cursor to sit
		// outside the waveform - this will be dealt with if we do stop using the cache.

		// But, if we're more than 1 cluster outside of the waveform, let's just not be silly.
		if (uncachedClusterIndex < sample->getFirstClusterIndexWithAudioData() - 1
		    || uncachedClusterIndex > sample->getFirstClusterIndexWithNoAudioData()) {
			unassignAllReasons(false); // Remember, this doesn't cut the voice - just clears the current region.
			head().cursor = ReadHead::Ended{0};
		}

		// But if that hasn't happened...
		else {

			// Need to make sure we don't go past finalClusterIndex, or else, if cache is cancelled and loop points
			// obeyed again, we're in a Cluster we're not allowed in! Instead, stay in the Cluster we are allowed in,
			// the cursor will end up outside the bounds of that Cluster, that'll soon be picked up on, and a loop
			// point will get obeyed or something.
			int32_t finalClusterIndex = guide->getFinalClusterIndex(sample, true);
			if ((uncachedClusterIndex - finalClusterIndex) * playDirection > 0) {
				uncachedClusterIndex = finalClusterIndex;
			}

			// If uncached Cluster has changed, the resync takes it through the head's own cursor, so the lease
			// tracks the cache position rather than the pre-cache one; it lets the old chunk go first, which lets
			// that be the one stolen for the new under RAM pressure
			SampleReadLease& resync = lease(*sample, *guide, priorityRating);
			if (!resync.holds_chunk() || resync.chunk_index() != uncachedClusterIndex) {
				resync.resync_to(uncachedClusterIndex, playDirection == 1 ? Direction::FORWARD : Direction::REVERSE);
			}

			if (resync.holds_chunk()) {
				// The cache's position is a 40.24 word; its fraction is the head's phase
				head().phase = deluge::dsp::UQ<24>::from_raw(static_cast<uint32_t>(uncachedSamplePosBig & 16777215));
				head().cursor = ReadHead::Reading{
				    (uncachedBytePos - static_cast<int32_t>(sample->audioDataStartPosBytes)) / bytesPerSample};
			}
			else {
				head().cursor = ReadHead::Ended{0};
			}
		}

		numSamples -= numSamplesThisCacheRead;
		if (numSamples) {
			goto readCachedWindow;
		}
	}

	// Or, not replaying cached stuff (but potentially writing into the cache for next time)
	else [[likely]] {

uncachedPlayback:

		int32_t numSamplesThisUncachedRead = numSamples;

		char* cacheWritePos;

		// If there's a cache, prepare to write to it
		if (cache) {

			// If reached loop end, switch to playing the cached loop back
			int32_t cachingBytesTilLoopEnd = cacheLoopEndPointBytes - cache->writeBytePos;
			if (cachingBytesTilLoopEnd
			    <= 0) { // Might be less than 0 if it was just changed... although the code that does that is suppose to
			            // also detect that we're past it and restart the loop...
				sample_log::debug("Loop endpoint reached, writing cache"_f);
				switchToReadingCacheFromWriting();
				goto readCachedWindow;
			}

			// If reached end of actual sample waveform, we're done! We know we're not looping, cos the above condition
			// would have triggered
			int32_t cachingBytesTilWaveformEnd = cacheEndPointBytes - cache->writeBytePos;
			if (cachingBytesTilWaveformEnd <= 0) { // Probably couldn't actually get below 0?
				return false;
			}

			int32_t cacheClusterIndex = cache->writeBytePos >> Cluster::size_magnitude;
			int32_t bytePosWithinCluster = cache->writeBytePos & (Cluster::size - 1);

			// If just entering brand new Cluster, we need to allocate it first
			const bool condition = kCacheByteDepth == 3
			                           ? bytePosWithinCluster < sampleSourceNumChannels * kCacheByteDepth
			                           : bytePosWithinCluster == 0;
			if (condition) {

				bool setupSuccess = cache->setupNewCluster(cacheClusterIndex);
				if (!setupSuccess) {
					// Cancel cache writing. Everything else is still the same - we weren't *reading* the cache,
					// remember
					bool stopSuccess =
					    stopUsingCache(guide, sample, priorityRating,
						               loopingType == LoopType::LowLevel); // Want to obey loop points now
					if (!stopSuccess) {
						return false;
					}
					goto uncachedPlaybackNotWriting;
				}
			}

			ComputedChunk* cacheCluster = cache->getCluster(cacheClusterIndex);
			// Check that the Cluster hasn't been stolen - but this should have been detected right at the start
			if constexpr (ALPHA_OR_BETA_VERSION) {
				deluge::contract::check(cacheCluster, "E166"_f);
			}
			cacheWritePos = reinterpret_cast<char*>(cacheCluster->payload().data()) + bytePosWithinCluster;

			int32_t cachingBytesTilClusterEnd = Cluster::size - bytePosWithinCluster;
			int32_t cachingBytesTilUncachedReadEnd = std::min(cachingBytesTilClusterEnd, cachingBytesTilLoopEnd);
			cachingBytesTilUncachedReadEnd = std::min(cachingBytesTilUncachedReadEnd, cachingBytesTilWaveformEnd);

			int32_t cachingSamplesTilUncachedReadEnd = 0;

			if constexpr (kCacheByteDepth == 3) {
				cachingSamplesTilUncachedReadEnd = (uint32_t)(cachingBytesTilUncachedReadEnd - 1)
				                                       / (uint8_t)(sampleSourceNumChannels * kCacheByteDepth)
				                                   + 1; // Round up
			}
			else {
				cachingSamplesTilUncachedReadEnd = cachingBytesTilUncachedReadEnd >> kCacheByteDepthMagnitude;
				if (sampleSourceNumChannels == 2) {
					cachingSamplesTilUncachedReadEnd >>= 1;
				}
			}

			if (cachingSamplesTilUncachedReadEnd < numSamplesThisUncachedRead) {
				numSamplesThisUncachedRead =
				    cachingSamplesTilUncachedReadEnd; // Only do this after we're sure we're not cancelling caching
			}

			if constexpr (ALPHA_OR_BETA_VERSION) {
				deluge::contract::check(numSamplesThisUncachedRead > 0, "E155"_f);
			}
		}

		// Or if no cache to write to - so we're neither reading nor writing...
		else {
uncachedPlaybackNotWriting:

			// If time stretching but not synced, now is the time to check loop / end point
			if (stretcher != nullptr && !guide->sequenceSyncLengthTicks) {
				const deluge::dsp::fixed::timestretch::LoopBytes loopBytes{
				    .data_start = static_cast<int32_t>(sample->audioDataStartPosBytes),
				    .bytes_per_frame = bytesPerSample,
				    .loop_end_byte = guide->getBytePosToEndOrLoopPlayback(),
				    .restart_byte = guide->getBytePosToStartPlayback(true),
				    .looping = loopingType != LoopType::None};
				for (int32_t turns = 0;;) {
					const deluge::dsp::fixed::timestretch::LoopStep step = deluge::dsp::fixed::timestretch::loop_step(
					    stretcher->position(), combinedIncrement, numSamplesThisUncachedRead, stretchMotion.direction,
					    loopBytes);
					if (step.kind == deluge::dsp::fixed::timestretch::LoopStep::Kind::End) {
						return false;
					}
					if (step.kind != deluge::dsp::fixed::timestretch::LoopStep::Kind::Restart) {
						// Only ever shorten - lengthening would overrun the output buffer
						numSamplesThisUncachedRead = step.frames;
						break;
					}
					sample_log::debug("loop point reached, timestretching"_f);
					stretcher->wrap_to(stretchPort, stretchContext, step.restart,
					                   stretchPart(numSamplesThisUncachedRead, numChannelsInOutputBuffer));
					// Without this bound, a tiny loop at an extreme stretch could hang the audio routine forever
					deluge::contract::check(turns < deluge::dsp::fixed::timestretch::kMaxLoopTurns, "E169"_f);
					turns++;
				}
			}
		}

		numSamples -= numSamplesThisUncachedRead; // Do it now because we're about to start decrementing
		                                          // numSamplesThisUncachedRead

		// If no time stretching
		// unlikely as it's the fast happy path and we don't struggle with it
		if (stretcher == nullptr) [[unlikely]] {

readNonTimestretched:

			int32_t numSamplesThisNonTimestretchedRead = numSamplesThisUncachedRead;

			// The window check: reading silence for ever while a cache is written, so it fills to its end (R11). The
			// voice renders with its increment and amplitude as words; the head takes them typed
			const deluge::dsp::fixed::sample_read::Increment increment =
			    deluge::dsp::fixed::sample_read::Increment::from_raw(static_cast<uint32_t>(phaseIncrement));
			const Direction direction = playDirection == 1 ? Direction::FORWARD : Direction::REVERSE;
			const ReadHead::ReadBounds bounds{.loop_start_frame =
			                                      loopingType != LoopType::None
			                                          ? std::optional<int32_t>(loopStartFrame(guide, sample))
			                                          : std::nullopt,
			                                  .endless_silence = cache != nullptr};
			const ReadHead::Window window =
			    ReadHead::check(head(), lease(*sample, *guide, priorityRating), bounds,
				                numSamplesThisNonTimestretchedRead, increment, interpolationBufferSize, direction);
			if (window.kind == ReadHead::Window::Kind::STOPPED) {
				return false;
			}
			numSamplesThisNonTimestretchedRead = window.frames;
			ReadHead::Output output{.out = std::span<deluge::dsp::Q<31>>(
			                            outputBufferWritePos, static_cast<size_t>(numSamplesThisNonTimestretchedRead
			                                                                      * numChannelsInOutputBuffer)),
			                        .out_channels = static_cast<int8_t>(numChannelsInOutputBuffer),
			                        .amplitude = deluge::dsp::Q<31>::from_raw(amplitude),
			                        .step = deluge::dsp::Q<31>::from_raw(amplitudeIncrement)};

			// No pitch adjustment - in which case we know we're not writing to cache either
			if (phaseIncrement == kMaxSampleValue) {
				ReadHead::read_native(head(), lease(*sample, *guide, priorityRating), output,
				                      numSamplesThisNonTimestretchedRead, direction);
			}

			// Yes pitch adjustment - meaning we might be wanting to write to a cache, too...
			else {

				// That window check just might have led to our cache having Clusters stolen!
				if (cache && cache->writeBytePos < cacheBytePos) {
					bool success = stopUsingCache(guide, sample, priorityRating, loopingType == LoopType::LowLevel);
					if (!success) {
						return false;
					}
				}

				auto* cache_write = cache != nullptr ? reinterpret_cast<std::byte*>(cacheWritePos) : nullptr;
				ReadHead::read_resampled(head(), lease(*sample, *guide, priorityRating), output,
				                         numSamplesThisNonTimestretchedRead, increment, interpolationBufferSize,
				                         whichKernel, cache_write, AudioEngine::readStaging(), direction);
				if (cache_write != nullptr) {
					cacheWritePos = reinterpret_cast<char*>(cache_write);
				}
			}
			amplitude = output.amplitude.raw(); // back to the word the rest of the render steps
			outputBufferWritePos += numSamplesThisNonTimestretchedRead * numChannelsInOutputBuffer;

			if (cache) {
				cacheBytePos += numSamplesThisNonTimestretchedRead * kCacheByteDepth * sampleSourceNumChannels;
				cache->writeBytePos = cacheBytePos; // These two were and are now still the same
			}

			numSamplesThisUncachedRead -= numSamplesThisNonTimestretchedRead;
			if (numSamplesThisUncachedRead) {
				goto readNonTimestretched;
			}
		}

		// Or, if yes time stretching
		else [[likely]] {
			deluge::dsp::Q<31>* const tempBuffer = deluge::render::stretch_temp().data();
			deluge::dsp::Q<31>* stretchedWritePos = outputBufferWritePos;
			int32_t stretchedChannels = numChannelsInOutputBuffer;

			if (cache) { // If writing cache...

				// Because we're writing cache, and if both play-heads have finished up, clearing that cache is all
				// that's actually required!
				if (!stretcher->sounding()) {
					memset(cacheWritePos, 0, numSamplesThisUncachedRead * kCacheByteDepth * sampleSourceNumChannels);

					cacheBytePos += numSamplesThisUncachedRead * kCacheByteDepth * sampleSourceNumChannels;
					cache->writeBytePos = cacheBytePos; // These two were and are now still the same

					goto finishedTimestretchedRead;
				}

				// The heads mix into a cleared block, which is then copied into the cache and the output
				stretchedWritePos = tempBuffer;
				std::fill_n(stretchedWritePos, numSamplesThisUncachedRead * sampleSourceNumChannels,
				            deluge::dsp::Q<31>{});
				stretchedChannels = sampleSourceNumChannels;
			}

			checkStack("timestretch");
			stretchPort.set_params(stretchParams(stretchedChannels));
			const deluge::dsp::fixed::timestretch::SampleStretcher::PartOutcome outcome = stretcher->render(
			    stretchPort, stretchContext, stretchPart(numSamplesThisUncachedRead, stretchedChannels),
			    std::span<deluge::dsp::Q<31>>(stretchedWritePos,
				                              static_cast<size_t>(numSamplesThisUncachedRead * stretchedChannels)),
			    deluge::dsp::fixed::timestretch::StretchAmplitude{
			        .amplitude = deluge::dsp::Q<31>::from_raw(amplitude),
			        .step = deluge::dsp::Q<31>::from_raw(amplitudeIncrement)});
			if (outcome.note_ended) {
				return false;
			}
			amplitude = outcome.amplitude.amplitude.raw();

			// If we were writing to a temp buffer instead of the output buffer because we need to cache,
			// now we copy from the temp buffer to both the cache and the output buffer (W1)
			if (cache) {
				char* cacheWritePosNow = cacheWritePos;

				// Check that all of our sample-reading above hasn't stolen any of our cache Clusters.
				if (cache->writeBytePos != cacheBytePos) {
					bool success = stopUsingCache(guide, sample, priorityRating, loopingType == LoopType::LowLevel);
					if (!success) {
						return false; // Is this ideal? Didn't give much consideration when I wrote this line
					}
					cacheWritePosNow = (char*)deluge_memory_scratch();
				}

				const auto frames = static_cast<size_t>(numSamplesThisUncachedRead);
				deluge::dsp::Q<31> level = deluge::dsp::Q<31>::from_raw(amplitude);
				deluge::dsp::fixed::timestretch::write_cache_frames(
				    std::span<const deluge::dsp::Q<31>>(tempBuffer, frames * sampleSourceNumChannels),
				    sampleSourceNumChannels,
				    std::span<std::byte>(reinterpret_cast<std::byte*>(cacheWritePosNow),
					                     frames * kCacheByteDepth * sampleSourceNumChannels),
				    std::span<deluge::dsp::Q<31>>(outputBufferWritePos, frames * numChannelsInOutputBuffer),
				    numChannelsInOutputBuffer, level, deluge::dsp::Q<31>::from_raw(amplitudeIncrement));
				amplitude = level.raw();
				outputBufferWritePos += frames * numChannelsInOutputBuffer;

				if (cache) { // Might not be true anymore if we had to abandon the cache just above cos it got Clusters
				             // stolen.
					cacheBytePos += numSamplesThisUncachedRead * kCacheByteDepth * sampleSourceNumChannels;
					cache->writeBytePos = cacheBytePos; // These two were and are now still the same
				}
			}

			// Otherwise, just have to update some stuff
			else {
				outputBufferWritePos += numSamplesThisUncachedRead * numChannelsInOutputBuffer;
			}
		}

finishedTimestretchedRead:
		// numSamples -= numSamplesThisUncachedRead; // No, this was now done above

		// If need to go again, to write to a different cache Cluster...
		if (numSamples) {
			goto uncachedPlayback;
		}
	}

	doneFirstRenderYet = true;
	return true;
}

// Returns false if became inactive
bool VoiceSample::sampleZoneChanged(SamplePlaybackGuide* voiceSource, Sample* sample, bool reversed,
                                    MarkerType markerType, LoopType loopingType, int32_t priorityRating,
                                    bool forAudioClip) {

	if (cache && cache->reversed != reversed) {
		// If the reversing has changed, then the cache is no longer valid
		bool success = stopUsingCache(voiceSource, sample, priorityRating, loopingType == LoopType::LowLevel);
		if (!success) {
			return false;
		}
	}
	// If cache, then update cache loop points - but not if it was the start marker that was moved, cos that means we'll
	// stop using cache altogether
	if (cache && markerType != MarkerType::START) {
		setupCacheLoopPoints(voiceSource, sample, loopingType);
	}

	if (markerType == MarkerType::START) {

		// If cache...
		if (cache) {
			bool success = stopUsingCache(voiceSource, sample, priorityRating, loopingType == LoopType::LowLevel);
			if (!success) {
				return false;
			}
		}

		// If no cache, no action necessary!
	}

	else if (markerType == MarkerType::LOOP_START) {
		// Everything's fine
	}

	else if (markerType == MarkerType::LOOP_END) {

		sample_log::debug("MarkerType::LOOP_END"_f);
		// If cache...
		if (cache) {

			// If we've shot past loop end point...
			if (cacheBytePos >= cacheLoopEndPointBytes) {
loopBackToStartCached:
				// Whether reading or writing, go back and start reading from loop start
				switchToReadingCacheFromWriting();
				cacheBytePos = cacheLoopEndPointBytes - cacheLoopLengthBytes; // This is allowed to be a bit rough
				// In a perfect world we'd check the Clusters are loaded and stuff, but that'll get checked soon enough,
				// and what would we do if they weren't loaded anyway
			}
		}

		// Or if no cache...
		else {

			if (stretcher != nullptr) {
				sample_log::debug("stretching"_f);

				if (((VoiceSamplePlaybackGuide*)voiceSource)->shouldObeyLoopEndPointNow()) {
					int32_t bytePos = stretcher->frame(voiceSource->playDirection == 1
					                                       ? deluge::dsp::fixed::sample_read::Direction::FORWARD
					                                       : deluge::dsp::fixed::sample_read::Direction::REVERSE)
					                      * (sample->byteDepth * sample->numChannels)
					                  + sample->audioDataStartPosBytes;
					int32_t overshootBytes = (bytePos - ((VoiceSamplePlaybackGuide*)voiceSource)->loopEndPlaybackAtByte)
					                         * voiceSource->playDirection;

					if (overshootBytes >= 0) {
						goto loopBackToStartTimeStretched;
					}
				}
			}
			else {
				sample_log::debug("not stretching"_f);

				// If we've shot past the loop end point...
				if (((VoiceSamplePlaybackGuide*)voiceSource)->shouldObeyLoopEndPointNow()
				    && (int32_t)(getPlayByteLowLevel(sample, voiceSource)
				                 - ((VoiceSamplePlaybackGuide*)voiceSource)->loopEndPlaybackAtByte)
				               * voiceSource->playDirection
				           >= 0) {
					sample_log::debug("shot past"_f);
					goto loopBackToStartUncached;
				}
				else {
					goto justDoReassessment;
				}
			}
		}
	}

	else if (markerType == MarkerType::END) {

		// If cache...
		if (cache) {

			// If we've shot past end point...
			if (cacheBytePos >= cacheEndPointBytes) {
				// If we're looping, restart it
				if (loopingType != LoopType::None) {
					goto loopBackToStartCached;
				}
				else {
					return false;
				}
			}
		}

		// Or if no cache...
		else {

			if (stretcher != nullptr) {

				if (voiceSource->endPlaybackAtByte
				    && (forAudioClip
				        || !((VoiceSamplePlaybackGuide*)voiceSource)
				                ->noteOffReceived)) { // Wait, wouldn't there always be a
				                                      // voiceSource->endPlaybackAtByte()?
					int32_t bytePos = stretcher->frame(voiceSource->playDirection == 1
					                                       ? deluge::dsp::fixed::sample_read::Direction::FORWARD
					                                       : deluge::dsp::fixed::sample_read::Direction::REVERSE)
					                      * (sample->byteDepth * sample->numChannels)
					                  + sample->audioDataStartPosBytes;
					int32_t overshootBytes = (bytePos - voiceSource->endPlaybackAtByte) * voiceSource->playDirection;

					if (overshootBytes >= 0) {

						// If we're looping, restart it
						if (loopingType != LoopType::None) {
							goto loopBackToStartTimeStretched;
						}

						// Otherwise, stop it
						else {
							return false;
						}
					}
				}
			}

			else {
				// If we've shot past the end...
				if ((int32_t)(getPlayByteLowLevel(sample, voiceSource) - voiceSource->endPlaybackAtByte)
				        * voiceSource->playDirection
				    >= 0) {

					// If we're looping, restart it
					if (loopingType != LoopType::None) {
loopBackToStartUncached:
						unassignAllReasons(false);
						// A restart with no region to play ends the voice rather than playing on from where it
						// was with its lease let go (main #5377). Loading only waits.
						if (setupClusersForInitialPlay(voiceSource, sample, 0, true, priorityRating)
						    == RegionOutcome::Unavailable) {
							return false;
						}
					}

					// Otherwise, stop it
					else {
						return false;
					}
				}
				// Or if everything's still fine...
				else {
justDoReassessment:
					return reassessReassessmentLocation(voiceSource, sample, priorityRating);
					// I think this function has already taken care of making sure we're not past the new
					// chunk boundary...
				}
			}
		}
	}

	if (false) {
loopBackToStartTimeStretched:
		unassignAllReasons(false);

		endTimeStretching(); // It'll get started again at next render

		// Must call this before ending time stretching, cos the presence of the stretcher causes the
		// reader to ignore markers, which is how we want it (no, wait, that's wrong I think? I've undone
		// that for now anyway)
		if (setupClusersForInitialPlay(voiceSource, sample, 0, true, priorityRating) == RegionOutcome::Unavailable) {
			return false;
		}
	}

	return true;
}

int32_t VoiceSample::getPlaySample(Sample* sample, SamplePlaybackGuide* guide) {
	if (stretcher != nullptr) {
		return stretcher->frame(guide->playDirection == 1 ? deluge::dsp::fixed::sample_read::Direction::FORWARD
		                                                  : deluge::dsp::fixed::sample_read::Direction::REVERSE);
	}

	else {
		int32_t bytePosFromAudioDataStart = getPlayByteLowLevel(sample, guide) - sample->audioDataStartPosBytes;
		return bytePosFromAudioDataStart / (sample->byteDepth * sample->numChannels);
	}
}

void VoiceSample::switchToReadingCacheFromWriting() {
	sample_log::debug("switchToReadingCacheFromWriting"_f);
	writingToCache = false;
	endTimeStretching();
}

// If returns false, means everything's failed badly and must cut whole VoiceSource (instantUnassign)
bool VoiceSample::possiblySetUpCache(InterpolationMode interpolationMode, SamplePlaybackGuide* guide,
                                     int32_t phaseIncrement, int32_t timeStretchRatio, int32_t priorityRating,
                                     LoopType loopingType) {

	if (phaseIncrement == kMaxSampleValue) {
		return true;
	}
	if (guide->sequenceSyncLengthTicks && (playbackHandler.isExternalClockActive())) {
		return true; // No syncing to external clock
	}
	if (interpolationMode != InterpolationMode::Smooth) {
		return true;
	}

	bool mayCreate =
	    (SampleControls::getInterpolationBufferSize(interpolationMode, phaseIncrement) == kInterpolationMaxNumSamples);
	cache = ((Sample*)(guide->audioFileHolder->audioFile))
	            ->getOrCreateCache((SampleHolder*)guide->audioFileHolder, phaseIncrement, timeStretchRatio,
	                               guide->playDirection == -1, mayCreate, &writingToCache);

	if (cache) {
		cacheBytePos = 0;

		setupCacheLoopPoints(guide, (Sample*)guide->audioFileHolder->audioFile, loopingType);
		bool result = reassessReassessmentLocation(guide, (Sample*)guide->audioFileHolder->audioFile, priorityRating);
		// Probably no need to check we haven't shot past the new chunk boundary, since surely that's going to be
		// further into the future now we're not obeying loop points at low level?
		if (!result) {
			return false;
		}
	}

	return true;
}
