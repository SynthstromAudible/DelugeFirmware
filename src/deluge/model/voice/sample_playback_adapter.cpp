/*
 * Copyright © 2014-2023 Synthstrom Audible Limited, 2026 Synthstrom Audible Limited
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

#include "model/voice/sample_playback_adapter.h"
#include "definitions_cxx.hpp"
#include "model/sample/sample.h"
#include "model/sample/sample_controls.h"
#include "model/sample/sample_holder_for_voice.h"
#include "model/sample/sample_read_lease.h"
#include "model/voice/voice_sample.h"
#include "model/voice/voice_sample_playback_guide.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.sample_read;

using deluge::dsp::fixed::sample_read::LoopType;

// --- App-side note lifecycle --------------------------------------------------------------------------------

bool SamplePlaybackAdapter::note_on(uint32_t samplesLate, int32_t priorityRating) {
	VoiceSamplePlaybackGuide* guide = guide_;
	if ((guide->audioFileHolder == nullptr) || (guide->audioFileHolder->audioFile == nullptr)
	    || ((Sample*)guide->audioFileHolder->audioFile)->unplayable) {
		return true; // We didn't succeed, but don't want to stop the whole Voice from sounding necessarily
	}

	if (voiceSample_ == nullptr) { // We might actually already have one, and just be restarting this voice
		voiceSample_ = AudioEngine::solicitVoiceSample();
		if (voiceSample_ == nullptr) [[unlikely]] {
			return false;
		}
	}
	else {
		// if we're restarting a voice we need to clear it's reasons,
		// otherwise we'll increase now but only reduce by one at note off
		// not quite thread safe - if the sample is shorter than 64k
		// an allocation before setupClustersForInitialPlay could steal it
		voiceSample_->beenUnassigned(false);
	}
	voiceSample_->noteOn(guide, samplesLate, priorityRating);
	if (samplesLate != 0u) {
		return true; // We're finished in this case
	}
	switch (voiceSample_->setupClusersForInitialPlay(guide, (Sample*)guide->audioFileHolder->audioFile, 0, false, 1)) {
	case RegionOutcome::Ready:
		return true;
	case RegionOutcome::Loading:
		// The chunk is reserved and its fill is in flight; it is not loaded YET. Admit the voice and let the
		// late-start machinery start it as soon as the data lands: a non-zero pendingSamplesLate makes SampleSource's
		// late start fire on the next render, which calls attempt_late_start -> SUCCESS starts the note,
		// Wait retries, Failure unassigns. 1 sample is inaudible, and each Wait advances the position in real time,
		// so the note sounds from where it would have been.
		//
		// Dropping the voice here instead is what made a still-loading first cluster fire a false E199.
		voiceSample_->pendingSamplesLate = 1;
		return true;
	case RegionOutcome::Unavailable:
		return false;
	}
	return false; // Unreachable; keeps the compiler happy about the enum switch.
}

void SamplePlaybackAdapter::unassign(bool deletingSong) {
	if (voiceSample_ != nullptr) {
		voiceSample_->beenUnassigned(deletingSong);
		AudioEngine::voiceSampleUnassigned(voiceSample_);
		voiceSample_ = nullptr;
	}
	settings_ = nullptr;
	guide_ = nullptr;
}

bool SamplePlaybackAdapter::cloneVoiceSampleFrom(const SamplePlaybackAdapter& from) {
	voiceSample_ = AudioEngine::solicitVoiceSample();
	if (voiceSample_ == nullptr) {
		return false;
	}

	VoiceSample& newVoiceSample = *voiceSample_;
	VoiceSample& oldVoiceSample = *from.voiceSample_;

	// The new part's head is a level copy of the neighbour's, with its own lease on the shared chunk and its own
	// region-port cursor, so it plays on past the next chunk boundary (decision 13; the legacy's copy had no cursor and
	// stopped there)
	newVoiceSample.heads_[newVoiceSample.newer_] =
	    deluge::dsp::fixed::sample_read::ReadHead::level_copy(oldVoiceSample.heads_[oldVoiceSample.newer_]);
	newVoiceSample.leases_[newVoiceSample.newer_] = oldVoiceSample.leases_[oldVoiceSample.newer_].copy_with_cursor();
	newVoiceSample.pendingSamplesLate = oldVoiceSample.pendingSamplesLate;
	newVoiceSample.doneFirstRenderYet = true;
	// The new part plays the same note: the render queries read its settings and guide
	settings_ = from.settings_;
	guide_ = from.guide_;
	return true;
}

bool SamplePlaybackAdapter::note_off_at_loop_end(int32_t priorityRating) {
	if (guide_->loopEndPlaybackAtByte == 0) {
		return true; // no loop end: playback ends where it would have anyway
	}
	return voiceSample_->noteOffWhenLoopEndPointExists(guide_, priorityRating);
}

bool SamplePlaybackAdapter::zoneChanged(VoiceSamplePlaybackGuide* guide, Sample* sample, bool reversed,
                                        MarkerType markerType, LoopType loopingType, int32_t priorityRating) {
	return voiceSample_->sampleZoneChanged(guide, sample, reversed, markerType, loopingType, priorityRating);
}

int32_t SamplePlaybackAdapter::bytes_left_to_end() const {
	auto* sample = static_cast<Sample*>(guide_->audioFileHolder->audioFile);
	const int32_t play_byte = voiceSample_->getPlayByteLowLevel(sample, guide_);
	// The end may be behind the play position (reversed), so the distance is taken unsigned and turned by the direction
	return static_cast<int32_t>(static_cast<uint32_t>(guide_->endPlaybackAtByte) - static_cast<uint32_t>(play_byte))
	       * guide_->playDirection;
}

int32_t SamplePlaybackAdapter::bytes_per_frame() const {
	const auto* sample = static_cast<const Sample*>(guide_->audioFileHolder->audioFile);
	return sample->byteDepth * sample->numChannels;
}

// --- deluge::instruments::classic::audio::ports::SamplePlaybackPort --------------------------------------------------

int32_t SamplePlaybackAdapter::num_channels() const {
	return (((Sample*)guide_->audioFileHolder->audioFile)->numChannels == 2) ? 2 : 1;
}

int32_t SamplePlaybackAdapter::sample_rate() const {
	return ((Sample*)guide_->audioFileHolder->audioFile)->sampleRate;
}

int32_t SamplePlaybackAdapter::neutral_phase_increment() const {
	return ((SampleHolder*)guide_->audioFileHolder)->neutralPhaseIncrement;
}

int32_t SamplePlaybackAdapter::sample_length_at_system_sample_rate() const {
	return ((SampleHolder*)guide_->audioFileHolder)->getLengthInSamplesAtSystemSampleRate(true);
}

bool SamplePlaybackAdapter::is_stretch_repeat_mode() const {
	return settings_->repeat_mode == SampleRepeatMode::Stretch;
}

bool SamplePlaybackAdapter::pitch_and_speed_independent() const {
	return settings_->pitch_and_speed_independent;
}

int32_t SamplePlaybackAdapter::time_stretch_amount() const {
	return settings_->time_stretch_amount;
}

uint32_t SamplePlaybackAdapter::sequence_sync_length_ticks() const {
	return guide_->sequenceSyncLengthTicks;
}

LoopType SamplePlaybackAdapter::looping_type() const {
	return guide_->getLoopingType(settings_->repeat_mode);
}

SamplePlaybackAdapter::LoopPoints SamplePlaybackAdapter::loop_points() const {
	auto* holder = (SampleHolderForVoice*)guide_->audioFileHolder;
	int32_t start = holder->loopStartPos ? holder->loopStartPos : holder->startPos;
	int32_t end = holder->loopEndPos ? holder->loopEndPos : holder->endPos;
	return {.start = start, .end = end};
}

uint64_t SamplePlaybackAdapter::time_per_internal_tick_big() const {
	return playbackHandler.getTimePerInternalTickBig();
}

int64_t SamplePlaybackAdapter::synced_num_samples_in() const {
	return guide_->getSyncedNumSamplesIn();
}

int32_t SamplePlaybackAdapter::num_samples_lagging_behind_sync() const {
	return guide_->getNumSamplesLaggingBehindSync(voiceSample_);
}

uint32_t SamplePlaybackAdapter::adjust_pitch_to_correct_drift_from_sync(uint32_t phaseIncrement) const {
	return guide_->adjustPitchToCorrectDriftFromSync(voiceSample_, phaseIncrement);
}

int32_t SamplePlaybackAdapter::interpolation_buffer_size(uint32_t phaseIncrement) const {
	return SampleControls::getInterpolationBufferSize(settings_->interpolation_mode, phaseIncrement);
}

uint32_t SamplePlaybackAdapter::pending_samples_late() const {
	return voiceSample_->pendingSamplesLate;
}

float SamplePlaybackAdapter::play_fraction() const {
	if (voiceSample_ == nullptr || guide_ == nullptr || guide_->audioFileHolder == nullptr
	    || guide_->audioFileHolder->audioFile == nullptr) {
		return std::numeric_limits<float>::quiet_NaN();
	}
	auto* sample = static_cast<Sample*>(guide_->audioFileHolder->audioFile);
	if (!sample->isLengthKnown() || sample->lengthInSamples == 0) {
		return std::numeric_limits<float>::quiet_NaN();
	}
	const int32_t frame = voiceSample_->getPlaySample(sample, guide_);
	return std::clamp(static_cast<float>(frame) / static_cast<float>(sample->lengthInSamples), 0.0F, 1.0F);
}

bool SamplePlaybackAdapter::done_first_render_yet() const {
	return voiceSample_->doneFirstRenderYet;
}

SamplePlaybackAdapter::LateStartOutcome SamplePlaybackAdapter::attempt_late_start(int64_t rawSamplesLate,
                                                                                  int32_t numSamples) {
	Sample* sample = (Sample*)guide_->audioFileHolder->audioFile;
	switch (voiceSample_->attemptLateSampleStart(guide_, sample, rawSamplesLate, numSamples)) {
	case LateStartAttemptStatus::SUCCESS:
		return LateStartOutcome::Ok;
	case LateStartAttemptStatus::WAIT:
		return LateStartOutcome::Wait;
	default:
		return LateStartOutcome::Failure;
	}
}

bool SamplePlaybackAdapter::possibly_set_up_cache(int32_t phaseIncrement, int32_t timeStretchRatio,
                                                  int32_t priorityRating, LoopType loopingType) {
	return voiceSample_->possiblySetUpCache(settings_->interpolation_mode, guide_, phaseIncrement, timeStretchRatio,
	                                        priorityRating, loopingType);
}

bool SamplePlaybackAdapter::render(deluge::dsp::Q<31>* buffer, int32_t numSamples, LoopType loopingType,
                                   int32_t phaseIncrement, int32_t timeStretchRatio, deluge::dsp::Q<31> sourceAmplitude,
                                   deluge::dsp::Q<31> amplitudeIncrement, int32_t interpolationBufferSize,
                                   int32_t priorityRating) {
	Sample* sample = (Sample*)guide_->audioFileHolder->audioFile;
	int32_t numChannels = (sample->numChannels == 2) ? 2 : 1;
	// VoiceSample steps its amplitude as raw words
	return voiceSample_->render(guide_, buffer, numSamples, sample, numChannels, loopingType, phaseIncrement,
	                            timeStretchRatio, sourceAmplitude.raw(), amplitudeIncrement.raw(),
	                            interpolationBufferSize, settings_->interpolation_mode, priorityRating);
}
