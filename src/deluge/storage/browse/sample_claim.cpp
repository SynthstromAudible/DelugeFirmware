/*
 * Copyright © 2026 Synthstrom Audible Limited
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

#include "storage/browse/sample_claim.h"
#include "base/error.h"
#include "base/notify/outcome.h"
#include "model/edits/edit.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "project/clip_address.h"
#include "storage/browse/folder_import.h"
#include "util/outcome.h"

#include "definitions_cxx.hpp"
#include "instruments/classic/pages.h"
#include "instruments/classic/state_access.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/edits/clip_length.h"
#include "model/edits/preview_scope.h"
#include "model/edits/set_mod_knob_mode.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/sound_target.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/sample/pitch_scan.h"
#include "model/sample/sample.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/source_resources.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "project/setting_group.h"
#include "runtime/app_loop.h"
#include "storage/audio/async_sample_load.h"
#include "storage/audio/audio_file_holder.h"
#include "storage/audio/audio_load_context.h"
#include "storage/audio/latest_sample_load.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/multi_range/multisample_range.h"

#include <string.h>

import std.compat;
import deluge.project.transaction;
import deluge.instruments.classic.state;
import deluge.serialization.value;

using deluge::model::SoundTarget;

namespace params = deluge::modulation::params;

namespace deluge::storage::browse {

using base::notify::Document;
using base::notify::DocumentOutcome;
using base::notify::FollowUp;
using base::notify::GateOutcome;
using base::notify::GateOwner;
using base::notify::OutcomeKind;
using base::notify::Refusal;
using base::notify::RefusalOutcome;

SampleClaim sampleClaim{};

namespace {

bool claimingAudioClip() {
	return getCurrentClip()->type == ClipType::AUDIO;
}

/// The holder the claim loads into: the audio clip's, or the target's current range's.
AudioFileHolder* claimHolder(const SoundTarget& target) {
	return audioFileHolderFor(target);
}

/// Cut the sound, unbind its holder, and point it at @p path: the start of every attempt at a type.
AudioFileHolder* prepareHolder(const SoundTarget& target, const std::string& path) {
	cutSound(target);
	AudioFileHolder* holder = claimHolder(target);
	holder->setAudioFile(nullptr);
	holder->filePath = path;
	return holder;
}

void closeGate() {
	outcome::raise(OutcomeKind::GateChanged, GateOutcome{.closed = true, .owner = GateOwner::SampleClaim});
}

/// Set the target source's repeat mode through its setting Edit.
void setClaimRepeatMode(const SoundTarget& target, SampleRepeatMode mode) {
	deluge::edits::settingFor(*target.sound, deluge::edits::oscSettingPath(target.sourceIndex, "loopMode"),
	                          deluge::serialization::Value::make_integer(std::to_underlying(mode)));
}

/// Record the target source's ranges as the claim left them.
void recordClaimRanges(const SoundTarget& target) {
	deluge::edits::recordRanges(*target.sound, target.sourceIndex);
}

void openGate() {
	outcome::raise(OutcomeKind::GateChanged, GateOutcome{.closed = false, .owner = GateOwner::SampleClaim});
}

/// @brief The claim's "Working" over, with @p error to show (none: nothing failed here).
void claimEnded(Error error = Error::NONE) {
	outcome::raise(OutcomeKind::ImportEnded, DocumentOutcome{Document::Samples, static_cast<int16_t>(error)});
}

/// @brief The UI told the knobs' assignments changed under it.
void knobsChanged() {
	outcome::follow_up(FollowUp::RefreshKnobIndicators);
	outcome::follow_up(FollowUp::RewriteViewLeds);
}

} // namespace

void land_audio_clip_sample(AudioClip& clip, int32_t length) {
	clip.originalLength = length;
	// The length first: a later landing's length joins it, so the record versions that follow stay the step's newest
	// and the next landing's fold into them
	if (const std::optional<deluge::edits::StepOpening> step = deluge::edits::PreviewScope::open_step()) {
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::SetClipLength set{deluge::project::ClipAddress{.clip_id = clip.id()},
		                                 static_cast<uint32_t>(length)};
		(void)deluge::edits::apply(ctx, set, *step);
	}
	else {
		const int32_t oldLength = clip.loopLength();
		clip.setLoopLength(length);
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		clip.lengthChanged(modelStack, oldLength);
	}

	// The load derives filePath/startPos/endPos onto the sampleHolder cache without touching the clip's record.
	// Reflect the resolved window into the record, so save (which reads the record) persists the loaded sample rather
	// than a stale/empty record; with the pitch, direction and attack the sample starts with, it is one write of the
	// record, which the open visit's step holds.
	deluge::project::Transaction transaction{currentSong->project};
	{
		const deluge::edits::RecordInto recording = deluge::edits::RecordInto::nested(transaction);
		const deluge::project::LaneWriteScope write{deluge::project::LaneWrite::Edit};
		clip.syncSampleRecordFromEngine();
		// If there's a pre-margin, we want to set an attack-time
		if (clip.sampleHolder.startPos) {
			clip.setAttack(kAudioClipDefaultAttackIfPreMargin);
		}
		clip.setSampleTranspose(0);
		clip.setSampleCents(0);
		clip.setReversed(false);
	}
	deluge::edits::fold_into_newest(*currentSong, transaction.take());
	clip.sampleControls.invertReversed = false;
}

void autoDetectSideChainSending(SoundDrum* drum, int32_t s, char const* fileName) {
	// A one-shot that looks like a kick sends to the sidechain. Otherwise, no change.
	if (deluge::instruments::classic::sample_playback(drum->state(),
	                                                  static_cast<deluge::instruments::classic::SourceId>(s))
	            .repeat_mode
	        == SampleRepeatMode::Once
	    && (strcasestr(fileName, "kick") || strcasestr(fileName, "bd"))) {
		deluge::edits::routingSettingFor(
		    *drum, "sideChainSend",
		    deluge::serialization::Value::make_integer(deluge::project::SoundRouting::kFullSend));
	}
}

bool SampleClaim::explicitInFlight() const {
	return (phase_ != Phase::Idle && current_.origin == ClaimOrigin::Explicit)
	       || (queued_.has_value() && queued_->origin == ClaimOrigin::Explicit);
}

void SampleClaim::request(ClaimRequest request) {
	if (folderImport.inFlight()) {
		// The import is replacing the sound this would claim into; its gate refuses the presses that ask.
		return;
	}
	if (request.origin == ClaimOrigin::AutoLoad && explicitInFlight()) {
		// The explicit claim is already claiming a file; this can only come from a preview that was already loading.
		return;
	}
	if (phase_ != Phase::Idle) {
		// Latest-wins: an auto-load claim replaced by the next, or by an explicit claim. Browser input is refused while
		// an explicit claim is in flight, so no request reaches here past one.
		cancel();
	}
	if (request.origin == ClaimOrigin::Explicit) {
		closeGate();
	}
	queued_ = std::move(request);
	routine();
	// The run above may have been made outside the loop's pass, where a time it asked for wakes nothing.
	deluge::runtime::appLoop.request(jobId);
}

void SampleClaim::cancelAutoLoad() {
	if (queued_.has_value() && queued_->origin == ClaimOrigin::AutoLoad) {
		queued_.reset();
	}
	if (phase_ != Phase::Idle && current_.origin == ClaimOrigin::AutoLoad) {
		cancel();
	}
}

void SampleClaim::cancel() {
	cancels_++;
	load_.cancel();
	// A claim cancelled mid-load has pointed the holder at its file: the record and the slot say what the source holds.
	if (phase_ != Phase::Idle && !claimingAudioClip() && current_.target.sound != nullptr) {
		recordClaimRanges(current_.target);
	}
	pitchScan_.cancel(); // a detection is dropped, never drained: nothing reads the sample after this
	pitchWanted_ = false;
	if (animationShown_) {
		claimEnded();
		animationShown_ = false;
	}
	if (current_.origin == ClaimOrigin::Explicit) {
		openGate();
	}
	phase_ = Phase::Idle;
}

void SampleClaim::routine() {
	for (;;) {
		if (phase_ == Phase::Idle) {
			if (!queued_.has_value()) {
				return;
			}
			current_ = std::move(*queued_);
			queued_.reset();
			phase_ = Phase::Start;
		}
		if (!step()) {
			armNextRun();
			return;
		}
	}
}

void SampleClaim::armNextRun() {
	using deluge::runtime::appLoop;
	switch (phase_) {
	case Phase::LoadSample: {
		const uint64_t next = load_.nextTickUs();
		if (next == 0) {
			appLoop.request(jobId);
		}
		else {
			appLoop.requestAt(jobId, next);
		}
		break;
	}
	case Phase::AwaitPitch:
		appLoop.requestAt(jobId, deluge::runtime::nowUs() + deluge::sample::kScanRecheckUs);
		break;
	default:
		break;
	}
}

bool SampleClaim::step() {
	switch (phase_) {
	case Phase::Idle:
		return true;
	case Phase::Start:
		return stepStart();
	case Phase::PrepareSample:
		return stepPrepareSample();
	case Phase::LoadSample:
		return stepLoadSample();
	case Phase::DecideSample:
		return stepDecideSample();
	case Phase::PrepareWavetable:
		return stepPrepareWavetable();
	case Phase::DecideWavetable:
		return stepDecideWavetable();
	case Phase::DetectPitch:
		return stepDetectPitch();
	case Phase::AwaitPitch:
		return stepAwaitPitch();
	case Phase::Finish:
		return stepFinish();
	}
	return false;
}

bool SampleClaim::stepStart() {

	if (claimingAudioClip() && getCurrentClip()->getCurrentlyRecordingLinearly()) {
		outcome::raise(OutcomeKind::ClaimRefused, RefusalOutcome{static_cast<uint8_t>(Refusal::ClipRecording)});
		end(false, Error::NONE);
		return true;
	}

	outcome::raise(OutcomeKind::ImportBegan, DocumentOutcome{Document::Samples, 0});
	animationShown_ = true;
	numTypesTried_ = 0;
	doingSingleCycle_ = false;

	if (claimingAudioClip()) {
		phase_ = Phase::PrepareSample;
		return true;
	}

	current_.target.sound->killAllVoices(); // We used to only do this if osc type wasn't already SAMPLE...

	makeWaveTable_ = (current_.mayDoWaveTable == 2) || (current_.mayDoSingleCycle == 2)
	                 || (current_.target.sound->getSynthMode() == SynthMode::Ringmod);

	if (makeWaveTable_
	    || (current_.mayDoWaveTable == 1
	        && current_.target.sound->oscType(current_.target.sourceIndex) == OscType::Wavetable)) {
		phase_ = Phase::PrepareWavetable;
	}
	else {
		// A sample first counts as a type tried; a sample reached from a refused wavetable does not.
		numTypesTried_++;
		phase_ = Phase::PrepareSample;
	}
	return true;
}

bool SampleClaim::stepPrepareSample() {
	bool reversed = false;
	if (claimingAudioClip()) {
		reversed = getCurrentAudioClip()->sampleControls.isCurrentlyReversed();
	}
	else {
		setOscTypeFor(current_.target, OscType::Sample);
		reversed = current_.target.sound->playsReversed(current_.target.sourceIndex);
	}
	AudioFileHolder* holder = prepareHolder(current_.target, current_.path);
	load_.request(
	    deluge::storage::SampleDemand{
	        .holder = holder,
	        .reversed = reversed,
	        .manuallySelected = true,
	        .clusterLoadInstruction = CLUSTER_ENQUEUE,
	    },
	    /*context=*/nullptr, 0);
	phase_ = Phase::LoadSample;
	return true;
}

bool SampleClaim::stepLoadSample() {
	using Result = deluge::storage::LatestSampleLoad<uint32_t>::Result;
	using Reason = deluge::storage::AsyncSampleLoad::Reason;

	const auto outcome = load_.tick();
	if (!outcome.has_value()) {
		return false; // still loading
	}
	if (outcome->result == Result::Failed) {
		// Nothing more can arrive for this load: it stopped moving, or the card cannot be read.
		if (outcome->reason == Reason::Stalled) {
			giveUps_++;
		}
		const bool cardError = (outcome->reason == Reason::Stalled || outcome->reason == Reason::CardUnusable);
		end(false, cardError ? Error::SD_CARD : Error::NONE);
		return true;
	}
	if (outcome->result == Result::Empty) {
		end(false, outcome->error);
		return true;
	}
	phase_ = Phase::DecideSample;
	return true;
}

bool SampleClaim::stepDecideSample() {
	if (claimingAudioClip()) {
		AudioClip* audioClip = getCurrentAudioClip();

		// load sample with time stretching
		uint64_t lengthInSamplesAt44 = (uint64_t)audioClip->sampleHolder.getDurationInSamples(true) * kSampleRate
		                               / ((Sample*)audioClip->sampleHolder.audioFile)->sampleRate;
		uint32_t sampleLengthInTicks = (lengthInSamplesAt44 << 32) / currentSong->timing().samples_per_timer_tick_big;

		int32_t newLength = 3;
		while (newLength * 1.41 < sampleLengthInTicks) {
			newLength <<= 1;
		}
		land_audio_clip_sample(*audioClip, newLength);

		phase_ = Phase::Finish;
		return true;
	}

	recordClaimRanges(current_.target);

	Sample* sample = (Sample*)claimHolder(current_.target)->audioFile;

	// If the file was actually clearly a wavetable file, and we're allowed to load one, then go do that instead.
	if (current_.mayDoWaveTable && numTypesTried_ <= 1 && sample->fileExplicitlySpecifiesSelfAsWaveTable) {
		phase_ = Phase::PrepareWavetable;
		return true;
	}

	int32_t mSec = sample->getLengthInMSec();

	// If 20ms or less, and we're not a kit, then we'd like to be a single-cycle waveform.
	if (getCurrentOutputType() != OutputType::KIT
	    && (current_.mayDoSingleCycle == 2 || (current_.mayDoSingleCycle == 1 && mSec <= 20))) {

		// Ideally, we'd like to use the wavetable engine for this single-cycle-ness
		if (current_.mayDoWaveTable && numTypesTried_ <= 1 && sample->numChannels == 1
		    && sample->lengthInSamples >= kWavetableMinCycleSize && sample->lengthInSamples <= kWavetableMaxCycleSize) {
			makeWaveTable_ = true; // So that the loading functions don't just chicken out when it doesn't look all that
			                       // wavetabley.
			phase_ = Phase::PrepareWavetable;
			return true;
		}

		// Otherwise, set play mode to LOOP, and we'll just do single-cycle as a sample. (This is now pretty rare.)
		setClaimRepeatMode(current_.target, SampleRepeatMode::Loop);
		doingSingleCycle_ = true;
	}

	// If time stretching or looping on (or we just decided to do single-cycle, above), leave that the case
	if (const SampleRepeatMode repeatMode =
	        deluge::instruments::classic::sample_playback(
	            current_.target.sound->state(),
	            static_cast<deluge::instruments::classic::SourceId>(current_.target.sourceIndex))
	            .repeat_mode;
	    repeatMode == SampleRepeatMode::Stretch || repeatMode == SampleRepeatMode::Loop) {}

	// Otherwise...
	else {
		// If source file had loop points set...
		if (sample->fileLoopEndSamples) {
			// If this led to an actual loop end pos, with more waveform after it, and the sample's not too long, we can
			// do a ONCE.
			if (((MultisampleRange*)current_.target.range)->sampleHolder.loopEndPos && mSec < 2002) {
				setClaimRepeatMode(current_.target, SampleRepeatMode::Once);
			}
			else {
				setClaimRepeatMode(current_.target, SampleRepeatMode::Loop);
			}
		}
		else {
			// If 2 seconds or less, set play mode to ONCE. Otherwise, CUT.
			setClaimRepeatMode(current_.target, (mSec < 2002) ? SampleRepeatMode::Once : SampleRepeatMode::Cut);
		}
	}

	// If Kit...
	if (getCurrentOutputType() == OutputType::KIT) {
		SoundDrum* drum = (SoundDrum*)current_.target.sound;

		autoDetectSideChainSending(drum, current_.target.sourceIndex, current_.enteredText.c_str());

		// Give Drum no name, momentarily. We don't want it to show up when we're searching for duplicates
		deluge::edits::laneSettingFor(*drum, "name", deluge::serialization::Value::make_text(""));

		std::string newName = current_.enteredText;

		// Ensure Drum name isn't a duplicate, and if need be, make a new name from the fileNamePostPrefix.
		if (getCurrentKit()->getDrumFromName(newName.c_str())) {
			Error error = getCurrentKit()->makeDrumNameUnique(&newName, 2);
			if (error != Error::NONE) {
				end(false, error);
				return true;
			}
		}

		deluge::edits::laneSettingFor(*drum, "name",
		                              deluge::serialization::Value::make_text(std::string{newName.c_str()}));
	}

	// If a synth...
	else {
		if (current_.mayDoPitchDetection) {
			phase_ = Phase::DetectPitch;
			return true;
		}
		// Otherwise, reset pitch. Popular request, late 2022.
		// https://forums.synthstrom.com/discussion/4814/v4-0-1-after-loading-a-non-c-sample-into-synth-reloading-the-sample-as-basic-doesnt-reset-pitch
		(void)deluge::edits::editRange(*current_.target.sound, current_.target.sourceIndex,
		                               static_cast<size_t>(current_.target.rangeIndex),
		                               [](instruments::classic::state::SourceRange& range) {
			                               range.tuning.transpose = 0;
			                               range.tuning.cents = 0;
		                               });
	}

	removeWaveTableKnobs();
	phase_ = Phase::Finish;
	return true;
}

bool SampleClaim::stepPrepareWavetable() {
	numTypesTried_++;
	oldOscType_ = current_.target.sound->oscType(current_.target.sourceIndex);
	setOscTypeFor(current_.target, OscType::Wavetable);
	waveTableHolder_ = prepareHolder(current_.target, current_.path);
	// A wavetable still loads synchronously. Blocking on the storage tier is permitted here, and song load's
	// AsyncSampleLoad makes this same lookup on this tier.
	waveTableError_ = Error::NONE;
	waveTableFile_ = waveTableHolder_->acquire(/*mayActuallyReadFile=*/true, &waveTableError_, makeWaveTable_,
	                                           deluge::storage::AsyncLoadMode::Blocking, /*context=*/nullptr);
	phase_ = Phase::DecideWavetable;
	return true;
}

bool SampleClaim::stepDecideWavetable() {
	Error error = waveTableError_;
	if (error != Error::NONE) {
		// If word has come back that this file isn't wanting to load as a WaveTable...
		if (error == Error::FILE_NOT_LOADABLE_AS_WAVETABLE
		    || error == Error::FILE_NOT_LOADABLE_AS_WAVETABLE_BECAUSE_STEREO) {
			// If that was what the user really specified they wanted, and we couldn't do it, then we have to tell them
			// no. Or if they don't really mind, just load it as a Sample.
			if (current_.mayDoWaveTable == 2 || numTypesTried_ > 1
			    || current_.target.sound->getSynthMode() == SynthMode::Ringmod) {
				end(false, error);
			}
			else {
				phase_ = Phase::PrepareSample;
			}
			return true;
		}
		end(false, error);
		return true;
	}

	if (waveTableFile_ != nullptr) {
		waveTableHolder_->setAudioFile(waveTableFile_,
		                               current_.target.sound->playsReversed(current_.target.sourceIndex),
		                               /*manuallySelected=*/true, CLUSTER_ENQUEUE);
		recordClaimRanges(current_.target);
	}

	// if oscillator wasn't already a wavetable, update custom knob assignments, otherwise leave as is
	if (oldOscType_ != OscType::Wavetable) {
		const auto osc = static_cast<uint8_t>(current_.target.sourceIndex);
		deluge::bridge::writeKnobPairs(*current_.target.sound, *currentSong, [osc](auto knobs) {
			return deluge::instruments::classic::wavetable_claimed(knobs, osc);
		});
		(void)deluge::edits::modKnobModeFor(
		    deluge::project::TrackAddress{currentSong->outputIdFor(*getCurrentOutput())}, 7);
	}
	knobsChanged();

	phase_ = Phase::Finish;
	return true;
}

bool SampleClaim::stepDetectPitch() {
	pitchSample_ = (Sample*)claimHolder(current_.target)->audioFile;
	pitchWanted_ = !pitchSample_->midiNoteWithoutScan(doingSingleCycle_);
	if (pitchWanted_) {
		pitchScan_.arm(*pitchSample_, {});
	}
	phase_ = Phase::AwaitPitch;
	return true;
}

bool SampleClaim::stepAwaitPitch() {
	if (pitchWanted_) {
		if (pitchScan_.tick() == deluge::sample::PitchScan::Progress::Pending) {
			pitchScanTicks_++;
			return false;
		}
		pitchWanted_ = false;
		pitchGiveUps_ += pitchScan_.gaveUp() ? 1 : 0;
		pitchSample_->setMidiNoteFromFrequency(pitchScan_.result());
	}

	auto* range = (MultisampleRange*)current_.target.range;
	const float midiNote = ((Sample*)range->sampleHolder.audioFile)->midiNote;
	// The detection worked the note out. A note it could not find is left as it is: asking again here would scan the
	// sample on this tier, and would leave the transpose alone just the same.
	if (midiNote != MIDI_NOTE_ERROR && midiNote != MIDI_NOTE_UNSET) {
		bool shouldMinimizeOctaves = (std::ssize(current_.target.source->ranges) == 1);
		range->sampleHolder.setTransposeAccordingToSamplePitch(shouldMinimizeOctaves);
		recordClaimRanges(current_.target);
	}

	removeWaveTableKnobs();
	phase_ = Phase::Finish;
	return true;
}

bool SampleClaim::stepFinish() {
	if (!claimingAudioClip()) {
		resetSilentOscVolume(current_.target);
		getCurrentInstrument()->beenEdited();
	}
	claimEnded();
	animationShown_ = false;
	finishes_++;
	end(true, Error::NONE);
	return true;
}

void SampleClaim::end(bool success, Error error) {
	// Whether it landed or not, the holder was pointed at a file: the record and the slot say what the source holds
	// now.
	if (current_.path.size() != 0 && !claimingAudioClip() && current_.target.sound != nullptr) {
		recordClaimRanges(current_.target);
	}
	// The error shows as the animation goes; one with no animation up still shows.
	if (!success && (animationShown_ || error != Error::NONE)) {
		claimEnded(error);
	}
	animationShown_ = false;
	load_.cancel();
	pitchScan_.cancel();
	pitchWanted_ = false;
	if (current_.origin == ClaimOrigin::Explicit
	    && !(queued_.has_value() && queued_->origin == ClaimOrigin::Explicit)) {
		openGate();
	}
	const auto completion = current_.completion;
	phase_ = Phase::Idle;
	current_ = {};
	if (completion != nullptr) {
		completion(success);
	}
}

void SampleClaim::removeWaveTableKnobs() {
	// Anyway, by now we know we've loaded as a Sample, not a Wavetable. So remove WaveTable gold knob assignments.
	const auto osc = static_cast<uint8_t>(current_.target.sourceIndex);
	const bool anyChange = deluge::bridge::writeKnobPairs(*current_.target.sound, *currentSong, [osc](auto knobs) {
		return deluge::instruments::classic::wavetable_released(knobs, osc);
	});
	if (anyChange) {
		(void)deluge::edits::modKnobModeFor(
		    deluge::project::TrackAddress{currentSong->outputIdFor(*getCurrentOutput())}, 1);
		knobsChanged();
	}
}

} // namespace deluge::storage::browse
