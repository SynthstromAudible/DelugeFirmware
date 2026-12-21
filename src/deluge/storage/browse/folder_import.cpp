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

#include "storage/browse/folder_import.h"
#include "base/error.h"
#include "base/notify/outcome.h"
#include "definitions.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/preview_scope.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_held.h"
#include "modulation/action/action_type.h"
#include "project/topology/ids.h"
#include "util/outcome.h"

#include "libdeluge/clock.h" // deluge_clock_now

#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h" // IWYU pragma: keep — it names String enumerators; notify.h declares the enum opaquely
#include "io/file.hpp"
#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/param_address_for.h"
#include "model/edits/set_param_value.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/sound_target.h"
#include "model/model_stack.h"
#include "model/sample/pitch_scan.h"
#include "model/sample/recorder_write_policy.h"
#include "model/sample/sample.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/source_resources.h"
#include "project/param_address.h"
#include "runtime/app_loop.h"
#include "serialization/value.h"
#include "storage/audio/async_sample_load.h"
#include "storage/audio/latest_sample_load.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/browse/sample_claim.h"
#include "storage/multi_range/multisample_range.h"
#include "storage/storage_log.h"
#include "util/functions.h"

import std.compat;

import deluge.music.core;
import deluge.base.contract;

using namespace deluge::site::literals;

using deluge::storage::storage_log;

using deluge::model::SoundTarget;

extern bool shouldInterpretNoteNames;
extern bool octaveStartsFromA;

namespace params = deluge::modulation::params;

namespace deluge::storage::browse {

using base::notify::Document;
using base::notify::DocumentOutcome;
using base::notify::FollowUp;
using base::notify::GateOutcome;
using base::notify::GateOwner;
using base::notify::OutcomeKind;
using base::notify::Where;

FolderImport folderImport{};

namespace {

/// Set the import target's source's repeat mode through its setting Edit.
void setImportRepeatMode(const SoundTarget& target, SampleRepeatMode mode) {
	deluge::edits::settingFor(*target.sound, deluge::edits::oscSettingPath(target.sourceIndex, "loopMode"),
	                          deluge::serialization::Value::make_integer(std::to_underlying(mode)));
}

/// Make range @p index of the import's source the one it works on, and tell an opener that asked.
void chooseRange(FolderImportRequest& request, int32_t index) {
	request.target.rangeIndex = static_cast<int16_t>(index);
	request.target.range = request.target.source->ranges.getElement(index);
	if (request.rangeChosen != nullptr) {
		request.rangeChosen(index);
	}
}

#define NOTE_CHECK_ERROR_MARGIN 0.75

void closeGate() {
	outcome::raise(OutcomeKind::GateChanged, GateOutcome{.closed = true, .owner = GateOwner::FolderImport});
}

void openGate() {
	outcome::raise(OutcomeKind::GateChanged, GateOutcome{.closed = false, .owner = GateOwner::FolderImport});
}

/// @brief The import over, with @p error to show (none: nothing failed here).
void importEnded(Error error = Error::NONE) {
	outcome::raise(OutcomeKind::ImportEnded, DocumentOutcome{Document::Folder, static_cast<int16_t>(error)});
}

bool pitchGreaterOrEqual(Sample* a, Sample* b) {
	return (a->midiNote >= b->midiNote);
}

bool filenameGreaterOrEqual(Sample* a, Sample* b) {
	shouldInterpretNoteNames = true;
	octaveStartsFromA = false;
	return (strcmpspecial(a->filePath.c_str(), b->filePath.c_str()) >= 0);
}

void sortSamples(bool (*sortFunction)(Sample*, Sample*), int32_t numSamples, Sample*** sortAreas, int32_t* readArea,
                 int32_t* writeArea) {
	int32_t numComparing = 1;

	// Go through various iterations of numComparing
	while (numComparing < numSamples) {

		// And now, for this selected comparison size, do a number of comparisions
		for (int32_t whichComparison = 0; whichComparison * numComparing * 2 < numSamples; whichComparison++) {

			int32_t a = numComparing * (whichComparison * 2);
			int32_t b = numComparing * (whichComparison * 2 + 1);

			for (int32_t writeI = numComparing * whichComparison * 2;
			     writeI < numComparing * (whichComparison + 1) * 2 && writeI < numSamples; writeI++) {
				Sample* sampleA = sortAreas[*readArea][a];
				Sample* sampleB = sortAreas[*readArea][b];

				Sample** sampleWrite = &sortAreas[*writeArea][writeI];

				if (b < numComparing * (whichComparison + 1) * 2 && b < numSamples
				    && (a >= numComparing * (whichComparison * 2 + 1) || sortFunction(sampleA, sampleB))) {
					*sampleWrite = sampleB;
					b++;
				}
				else {
					*sampleWrite = sampleA;
					a++;
				}
			}
		}

		*readArea = 1 - *readArea;
		*writeArea = 1 - *writeArea;
		numComparing *= 2;
	}
}

int32_t getNumTimesIncorrectSampleOrderSeen(int32_t numSamples, Sample** samples) {

	int32_t timesIncorrectOrderSeen = 0;

	for (int32_t s = 1; s < numSamples; s++) {
		Sample* sampleA = samples[s - 1];
		Sample* sampleB = samples[s];

		if (sampleB->midiNote < sampleA->midiNote) {
			timesIncorrectOrderSeen++;
		}
	}

	storage_log::debug("timesIncorrectOrderSeen: {}"_f, timesIncorrectOrderSeen);

	return timesIncorrectOrderSeen;
}

} // namespace

void FolderImport::request(FolderImportRequest request) {
	requestsReceived_++;
	if (phase_ != Phase::Idle) {
		return;
	}
	request_ = std::move(request);
	names_.clear();
	samples_.clear();
	listError_ = Error::NONE;
	cursor_ = 0;
	numCharsInPrefix_ = 65535;
	doingSingleCycle_ = true; // Until we find a sample too long
	commonMIDINote_ = -2;
	sortArea_ = nullptr;
	numSamples_ = 0;

	AudioEngine::stopAnyPreviewing();
	outcome::raise(OutcomeKind::ImportBegan, DocumentOutcome{Document::Folder, 0});
	closeGate();
	phase_ = Phase::List;
	routine();
	// The run above may have been made outside the loop's pass, where a time it asked for wakes nothing.
	deluge::runtime::appLoop.request(jobId);
}

void FolderImport::cancel() {
	if (phase_ == Phase::Idle) {
		return;
	}
	load_.cancel();
	pitchScan_.cancel(); // before the samples it reads are released
	pitchWanted_ = false;
	scratch_.setAudioFile(nullptr);
	importEnded();
	openGate();
	releaseSamples();
	phase_ = Phase::Idle;
}

void FolderImport::routine() {
	while (step()) {}
	armNextRun();
}

void FolderImport::armNextRun() {
	using deluge::runtime::appLoop;
	switch (phase_) {
	case Phase::AwaitList:
		if (listSpan_.sinceUs == deluge::storage::UnproductiveSpan::kNone) {
			// The open has not been asked for yet: the next run asks.
			appLoop.request(jobId);
		}
		else {
			// The directory channel's answer raises WAKE_STORAGE; this is the run that finds the bound over.
			const uint64_t left = static_cast<uint64_t>(deluge::storage::kMaxUnproductiveUs - listSpan_.elapsedUs) + 1;
			appLoop.requestAt(jobId, deluge::runtime::nowUs() + left);
		}
		break;
	case Phase::AwaitLoad: {
		const uint64_t next = load_.nextTickUs();
		if (next == 0) {
			appLoop.request(jobId);
		}
		else {
			appLoop.requestAt(jobId, next);
		}
		break;
	}
	case Phase::AwaitDetect:
	case Phase::AwaitRedetect:
	case Phase::AwaitOctaveUp:
		appLoop.requestAt(jobId, deluge::runtime::nowUs() + deluge::sample::kScanRecheckUs);
		break;
	default:
		break;
	}
}

bool FolderImport::step() {
	switch (phase_) {
	case Phase::Idle:
		return false;
	case Phase::List:
		// Nothing is dispatched: the folder's open goes through the directory channel, and
		// collectOrRequestDir issues the first request itself when it reports UNKNOWN.
		listCollected_ = false;
		listSpan_.reset();
		phase_ = Phase::AwaitList;
		return false;
	case Phase::AwaitList:
		return stepAwaitList();
	case Phase::LoadFile:
		return stepLoadFile();
	case Phase::AwaitLoad:
		return stepAwaitLoad();
	case Phase::Prepare:
		return stepPrepare();
	case Phase::Detect:
		if (cursor_ >= numSamples_) {
			phase_ = Phase::Sort;
			return true;
		}
		startPitch(*sortArea_[cursor_], {});
		phase_ = Phase::AwaitDetect;
		return true;
	case Phase::AwaitDetect:
		if (!pitchReported()) {
			return false;
		}
		cursor_++;
		phase_ = Phase::Detect;
		return true;
	case Phase::Sort:
		return stepSort();
	case Phase::Redetect:
		return stepRedetect();
	case Phase::AwaitRedetect:
		if (!pitchReported()) {
			return false;
		}
		// If didn't work, see if we can pretend we're looking for 1 octave higher, where there'd probably be a
		// harmonic too. This can help if the fundamental isn't visible - it worked on Leo's piano samples before I
		// realised that those harmonics had just been deleted by my aggressive use of a threshold
		if (pitchSample_->midiNote == MIDI_NOTE_ERROR) {
			pitchLimits_.minFreqHz *= 2;
			pitchLimits_.maxFreqHz *= 2;
			storage_log::debug("pretending an octave up..."_f);
			startPitch(*pitchSample_, pitchLimits_);
			phase_ = Phase::AwaitOctaveUp;
			return true;
		}
		prevNote_ = pitchSample_->midiNote;
		cursor_++;
		phase_ = Phase::Redetect;
		return true;
	case Phase::AwaitOctaveUp:
		if (!pitchReported()) {
			return false;
		}
		if (pitchSample_->midiNote != MIDI_NOTE_ERROR) {
			pitchSample_->midiNote = deluge::music::shift_octaves(pitchSample_->midiNote, -1);
			prevNote_ = pitchSample_->midiNote;
		}
		cursor_++;
		phase_ = Phase::Redetect;
		return true;
	case Phase::FinishKit:
	case Phase::FinishMulti: {
		const bool kit = phase_ == Phase::FinishKit;
		openGate();
		const bool success = kit ? finishKit() : finishMulti();
		sortArea_ = nullptr; // freed by the finish, as the importers always have
		importEnded();
		samples_.clear();
		names_.clear();
		phase_ = Phase::Idle;
		if (request_.completion != nullptr) {
			request_.completion(success);
		}
		return false;
	}
	}
	return false;
}

bool FolderImport::stepAwaitList() {
	if (!listCollected_) {
		std::optional<deluge::io::Directory> dir;
		deluge::io::Status status = deluge::io::Status::OK;
		switch (deluge::io::collectOrRequestDir(request_.folder.c_str(), &dir, &status)) {
		case deluge::io::DirOpen::Pending:
			listSpan_.note(deluge_clock_now());
			if (listSpan_.elapsedUs > deluge::storage::kMaxUnproductiveUs) {
				// The open never answered. Giving up beats an import that waits for ever.
				listError_ = Error::SD_CARD;
				break;
			}
			return false;
		case deluge::io::DirOpen::Failed:
			listError_ = Error::SD_CARD;
			break;
		case deluge::io::DirOpen::Ready:
			// FS-free from here: the whole snapshot is drained in this tick.
			drainListing(*dir);
			break;
		}
		listCollected_ = true;
	}
	if (listError_ != Error::NONE) {
		abort(Error::SD_CARD);
		return false;
	}
	dirWithSlash_ = request_.folder;
	if (!dirWithSlash_.empty()) {
		dirWithSlash_.append("/");
	}
	cursor_ = 0;
	phase_ = Phase::LoadFile;
	return true;
}

bool FolderImport::stepLoadFile() {
	if (cursor_ >= std::ssize(names_)) {
		// Ok, the samples are now all in memory.
		storage_log::debug("loaded from folder: {}"_f, static_cast<int32_t>(samples_.size()));
		phase_ = Phase::Prepare;
		return true;
	}
	scratch_.setAudioFile(nullptr);
	scratch_.filePath = dirWithSlash_;
	scratch_.filePath.append(names_[cursor_]);
	load_.request(
	    deluge::storage::SampleDemand{
	        .holder = &scratch_,
	        .clusterLoadInstruction = CLUSTER_DONT_LOAD,
	    },
	    /*context=*/nullptr, 0);
	phase_ = Phase::AwaitLoad;
	return true;
}

bool FolderImport::stepAwaitLoad() {
	using Result = deluge::storage::LatestSampleLoad<uint32_t>::Result;
	using Reason = deluge::storage::AsyncSampleLoad::Reason;

	const auto outcome = load_.tick();
	if (!outcome.has_value()) {
		return false; // still loading
	}
	if (outcome->result == Result::Failed) {
		if (outcome->reason == Reason::Stalled) {
			giveUps_++;
		}
		abort(Error::SD_CARD);
		return false;
	}
	if (outcome->result == Result::Empty) {
		abort(outcome->error != Error::NONE ? outcome->error : Error::SD_CARD);
		return false;
	}

	auto* newSample = static_cast<Sample*>(scratch_.audioFile);
	const char* name = names_[cursor_].c_str();

	// Keep investigating if there's a common prefix to all files in this folder, against the file the browser was on.
	if (!samples_.empty()) {
		const char* previouslyViewedFilename = request_.previouslyViewedFilename.c_str();
		for (int32_t i = 0; i < numCharsInPrefix_; i++) {
			if (!name[i] || name[i] != previouslyViewedFilename[i]) {
				numCharsInPrefix_ = i;
				break;
			}
		}
	}

	// The import's own reason, taken before the scratch holder lets its go.
	newSample->addReason();
	scratch_.setAudioFile(nullptr);
	samples_.push_back(newSample);

	if (newSample->getLengthInMSec() > 20) {
		doingSingleCycle_ = false;
	}

	if (commonMIDINote_ == -2) {
		commonMIDINote_ = newSample->midiNoteFromFile;
	}
	else if (commonMIDINote_ >= -1) {
		if (commonMIDINote_ != newSample->midiNoteFromFile) {
			commonMIDINote_ = -3;
		}
	}

	cursor_++;
	phase_ = Phase::LoadFile;
	return true;
}

bool FolderImport::stepPrepare() {
	numSamples_ = std::ssize(samples_);

	// If just one file, there's no prefix.
	if (numSamples_ <= 1) {
		numCharsInPrefix_ = 0;
	}
	prefixAndDirLength_ = std::ssize(dirWithSlash_) + numCharsInPrefix_;

	// If all samples were tagged with the same MIDI note, we get suspicious and delete them.
	const bool discardingMIDINoteFromFile = (numSamples_ > 1 && commonMIDINote_ >= 0);

	// At least one slot: a folder with no audio file of its own imports nothing, and our allocator answers null for
	// zero bytes, which would read as INSUFFICIENT_RAM where main's answers a block.
	sortArea_ = (Sample**)deluge::memory::alloc_fast(std::max<int32_t>(numSamples_, 1) * sizeof(Sample*) * 2);
	if (!sortArea_) {
		abort(Error::INSUFFICIENT_RAM);
		return false;
	}
	for (int32_t s = 0; s < numSamples_; s++) {
		if (discardingMIDINoteFromFile) {
			samples_[s]->midiNoteFromFile = -1;
		}
		sortArea_[s] = samples_[s];
	}

	cursor_ = 0;
	phase_ = (request_.kind == FolderImportKind::Multisamples) ? Phase::Detect : Phase::Sort;
	return true;
}

bool FolderImport::stepSort() {
	sortAreas_[0] = sortArea_;
	sortAreas_[1] = &sortArea_[numSamples_];
	readArea_ = 0;
	writeArea_ = 1;

	// Sort by filename
	sortSamples(filenameGreaterOrEqual, numSamples_, sortAreas_, &readArea_, &writeArea_);

	if (request_.kind == FolderImportKind::Kit) {
		settleSortArea();
		phase_ = Phase::FinishKit;
		return true;
	}

	int32_t badnessRatingFromC = getNumTimesIncorrectSampleOrderSeen(numSamples_, sortAreas_[readArea_]);
	if (!badnessRatingFromC) {
		settleSortArea(); // If that's all fine, we're done
		phase_ = Phase::FinishMulti;
		return true;
	}

	// If the Samples are in precisely the wrong order, something's happened like we've been interpretting a dash (-) in
	// the filenames as a minus sign. Just reverse the order.
	if (badnessRatingFromC == numSamples_ - 1) {
		for (int32_t s = 0; s < (numSamples_ >> 1); s++) {
			Sample* temp = sortAreas_[readArea_][s];
			sortAreas_[readArea_][s] = sortAreas_[readArea_][numSamples_ - 1 - s];
			sortAreas_[readArea_][numSamples_ - 1 - s] = temp;
		}
		settleSortArea();
		phase_ = Phase::FinishMulti;
		return true;
	}

	// Ok, we're here, the samples are optimally ordered by file, but, the pitch is out.
	storage_log::debug("sample order by file finalized"_f);

	float prevNote = sortAreas_[readArea_][0]->midiNote; // May be MIDI_NOTE_ERROR

	for (int32_t s = 1; s < numSamples_; s++) {

		prevNote += 1;

		Sample* thisSample = sortAreas_[readArea_][s];

		float noteHere = thisSample->midiNote;
		if (noteHere == MIDI_NOTE_ERROR) {
			continue;
		}

		if (noteHere < prevNote - NOTE_CHECK_ERROR_MARGIN) {

			// Ok, this one's lower than the last. Who's wrong?

			// If we correct backwards, how many would we have to redo?
			int32_t numIncorrectBackwards = 0;

			for (int32_t t = s - 1; t >= 0; t--) {
				Sample* thatSample = sortAreas_[readArea_][t];
				if (thatSample->midiNote == MIDI_NOTE_ERROR) {
					continue;
				}
				if (thatSample->midiNote < noteHere + t - s + NOTE_CHECK_ERROR_MARGIN) {
					break;
				}

				numIncorrectBackwards++; // If we're here, this note would have to be marked as incorrect
			}

			// Ok, and if we corrected forwards, how many?
			int32_t numIncorrectForwards = 1;

			for (int32_t t = s + 1; t < numSamples_; t++) {
				Sample* thatSample = sortAreas_[readArea_][t];
				if (thatSample->midiNote == MIDI_NOTE_ERROR) {
					continue;
				}
				if (thatSample->midiNote >= prevNote + t - s - NOTE_CHECK_ERROR_MARGIN) {
					break;
				}

				numIncorrectForwards++;
			}

			// If we decide to correct backwards...
			if (numIncorrectBackwards < numIncorrectForwards) {
				for (int32_t t = s - 1; t >= 0; t--) {
					Sample* thatSample = sortAreas_[readArea_][t];
					if (thatSample->midiNote == MIDI_NOTE_ERROR) {
						continue;
					}
					if (thatSample->midiNote < noteHere + t - s + NOTE_CHECK_ERROR_MARGIN) {
						break;
					}

					thatSample->midiNote = MIDI_NOTE_ERROR;
				}
			}

			// Or if we decide to correct forwards...
			else {
				thisSample->midiNote = MIDI_NOTE_ERROR;
				for (int32_t t = s + 1; t < numSamples_; t++) {
					Sample* thatSample = sortAreas_[readArea_][t];
					if (thatSample->midiNote == MIDI_NOTE_ERROR) {
						continue;
					}
					if (thatSample->midiNote >= prevNote + t - s - NOTE_CHECK_ERROR_MARGIN) {
						break;
					}

					thatSample->midiNote = MIDI_NOTE_ERROR;
				}
				continue; // Keep the old prevNote
			}
		}

		prevNote = noteHere;
	}

	// Ok, we've now marked a bunch of samples as having the incorrect pitch, which we know because it doesn't match the
	// filename order. So go through and correct them, one step each, now that we've got a better idea of the range they
	// should fit in.
	prevNote_ = MIDI_NOTE_ERROR;
	cursor_ = 0;
	phase_ = Phase::Redetect;
	return true;
}

bool FolderImport::stepRedetect() {
	if (cursor_ >= numSamples_) {
		// We've done all the correcting we can. Now re-sort by pitch
		sortSamples(pitchGreaterOrEqual, numSamples_, sortAreas_, &readArea_, &writeArea_);
		settleSortArea();
		phase_ = Phase::FinishMulti;
		return true;
	}

	const int32_t s = cursor_;
	Sample* thisSample = sortAreas_[readArea_][s];

	if (thisSample->midiNote != MIDI_NOTE_ERROR) {
		prevNote_ = thisSample->midiNote;
		cursor_++;
		return true;
	}

	float nextNote = 999;
	for (int32_t t = s + 1; t < numSamples_; t++) {
		Sample* thatSample = sortAreas_[readArea_][t];
		if (thatSample->midiNote != MIDI_NOTE_ERROR) {
			nextNote = thatSample->midiNote - t + s;
			break;
		}
	}

	prevNote_ += 1;

	// Ok, we got a range to search within
	float minFreqHz;
	if (prevNote_ < 0) {
		minFreqHz = 20;
	}
	else {
		minFreqHz = powf(2, ((prevNote_ - NOTE_CHECK_ERROR_MARGIN) - 69) / 12) * 440;
	}

	float maxFreqHz;
	if (nextNote == 999) {
		maxFreqHz = 10000;
	}
	else {
		maxFreqHz = powf(2, ((nextNote + NOTE_CHECK_ERROR_MARGIN) - 69) / 12) * 440;
	}

	// If maxFreqHz is too low, it's likely no use to us, and the whole mission's probably messed up, so just call this
	// one an error. Hopefully I can improve this one day. See Michael B's Mellotron samples
	if (maxFreqHz < minFreqHz) {
		thisSample->midiNote = MIDI_NOTE_ERROR;
		cursor_++;
		return true;
	}

	storage_log::debug("redoing, limited to {} to {}"_f, minFreqHz, maxFreqHz);

	startPitch(*thisSample, {.minFreqHz = minFreqHz, .maxFreqHz = maxFreqHz, .doPrimeTest = false});
	phase_ = Phase::AwaitRedetect;
	return true;
}

void FolderImport::settleSortArea() {
	// All sorted! If the sorted values have ended up in the secondary area, move them back to the first
	if (readArea_ == 1) {
		memcpy(sortArea_, &sortArea_[numSamples_], numSamples_ * sizeof(Sample*));
	}
}

bool FolderImport::finishMulti() {
	const int32_t numSamplesLoaded = numSamples_;
	int32_t numSamples = numSamples_;
	Sample** sortArea = sortArea_;
	const bool doingSingleCycle = doingSingleCycle_;

	storage_log::debug("loaded and sorted samples"_f);

	// Delete all but first pre-existing range
	int32_t oldNumRanges = std::ssize(request_.target.source->ranges);
	for (int32_t i = oldNumRanges - 1; i >= 1; i--) {
		request_.target.sound->deleteMultiRange(request_.target.sourceIndex, i);
	}

	// If we now want more than one range, be efficient by getting our array of ranges to pre-allocate all the memory
	// it's going to use
	if (numSamples > 1) {
		bool success = false;
		{
			// Held from before the voices stop: one started in between would point into the storage about to move
			AudioEngine::AudioTickHold hold;
			request_.target.sound->killAllVoices();
			success = request_.target.source->ranges.reserveExtra(numSamples - 1).has_value();
		}

		if (!success) {
			delugeDealloc(sortArea);
			for (int32_t s = 0; s < numSamplesLoaded; s++) {
				Sample* thisSample = samples_[s];
#if ALPHA_OR_BETA_VERSION
				deluge::contract::check(thisSample->isProjectReferenced(), "E215"_f);
#endif
				thisSample->removeReason("E393"); // Remove that temporary reason we added above
			}
			outcome::failed(Error::INSUFFICIENT_RAM, Where::Multisample);
			deluge::edits::recordRanges(*request_.target.sound, request_.target.sourceIndex);
			return false;
		}
	}

	chooseRange(request_, 0);

	// If we've ended up with some samples a whole octave higher than the others, this may be in error
	int32_t whichSampleIsAnOctaveUp = 0;

	if (numSamples) {
		float prevNote = sortArea[0]->midiNote;
		for (int32_t s = 1; s < numSamples; s++) {
			Sample* thisSample = sortArea[s];
			float noteHere = thisSample->midiNote;
			if (noteHere >= prevNote + 12.5 && noteHere <= prevNote + 13.5) {
				if (whichSampleIsAnOctaveUp) {
					goto skipOctaveCorrection;
				}
				else {
					whichSampleIsAnOctaveUp = s;
				}
			}
			else {
				// If there are other intervals of more than a semitone, we can't really take it for granted what's
				// going on, so get out
				if (noteHere >= prevNote + 1.85) {
					storage_log::debug("aaa"_f);
					storage_log::debug("{}"_f, noteHere - prevNote);
					goto skipOctaveCorrection;
				}
			}

			prevNote = noteHere;
		}

		if (whichSampleIsAnOctaveUp) {
			storage_log::debug("correcting octaves"_f);
			// Correct earlier ones?
			if (whichSampleIsAnOctaveUp * 2 < numSamples) {
				for (int32_t s = 0; s < whichSampleIsAnOctaveUp; s++) {
					sortArea[s]->midiNote = deluge::music::shift_octaves(sortArea[s]->midiNote, 1);
				}
			}

			// Or correct later ones?
			else {
				for (int32_t s = whichSampleIsAnOctaveUp; s < numSamples; s++) {
					sortArea[s]->midiNote = deluge::music::shift_octaves(sortArea[s]->midiNote, -1);
				}
			}
		}
	}

skipOctaveCorrection:

	int32_t rangeIndex = 0; // Keep this different to the sample index, just in case we need to skip a sample because it
	                        // has the same pitch as a previous one. Skipping a range would leave our rangeArray with
	                        // unused space allocated, but that's ok

	int32_t lastTopNote = MIDI_NOTE_ERROR;

	int32_t totalMSec = 0;
	int32_t numWithFileLoopPoints = 0;
	int32_t numWithResultingLoopEndPoints = 0;

	if (request_.target.sound->oscType(request_.target.sourceIndex) != OscType::Sample) {
		request_.target.sound->killAllVoices();
		setOscTypeFor(request_.target, OscType::Sample);
	}

	storage_log::debug("creating ranges"_f);

	for (int32_t s = 0; s < numSamples; s++) {

		Sample* thisSample = sortArea[s];

		if (thisSample->midiNote == MIDI_NOTE_ERROR) {
			storage_log::warn("dismissing 1 sample for which pitch couldn't be detected"_f);
			thisSample->removeReason("E394"); // the temporary reason added above: no range holds it
			continue;
		}

		int32_t topNote = 32767;

		if (s < numSamples - 1) {
			Sample* nextSample = sortArea[s + 1];

			float midPoint = (thisSample->midiNote + nextSample->midiNote) * 0.5;
			topNote = midPoint; // Round down
			if (topNote <= lastTopNote) {
				storage_log::debug("skipping sample cos {} <= {}"_f, topNote, lastTopNote);
				thisSample->removeReason("E394"); // the temporary reason added above: no range holds it (main #4996)
				continue;
			}
		}

		MultisampleRange* range;
		if (rangeIndex == 0) {
			range = (MultisampleRange*)request_.target.range;
		}
		else {
			deluge::contract::check(request_.target.source->ranges.currentElementSize() == sizeof(MultisampleRange),
			                        "E431"_f);
			range = (MultisampleRange*)request_.target.source->ranges.insertMultiRange(
			    rangeIndex); // We know it's gonna succeed
		}

		storage_log::debug("top note:  {}"_f, topNote);

		range->topNote = topNote;

		range->sampleHolder.filePath = thisSample->filePath;
		range->sampleHolder.setAudioFile(thisSample, request_.target.sound->playsReversed(request_.target.sourceIndex),
		                                 true);
		bool rangeCoversJustOneNote = (topNote == lastTopNote + 1);
		range->sampleHolder.setTransposeAccordingToSamplePitch(false, rangeCoversJustOneNote, topNote);

		totalMSec += thisSample->getLengthInMSec();
		if (thisSample->fileLoopEndSamples) {
			numWithFileLoopPoints++;
		}
		if (range->sampleHolder.loopEndPos) {
			numWithResultingLoopEndPoints++;
		}

		if constexpr (ALPHA_OR_BETA_VERSION) {
			deluge::contract::check(thisSample->isProjectReferenced(), "E216"_f);
		}
		thisSample->removeReason("E394"); // Remove that temporary reason we added above

		rangeIndex++;
		lastTopNote = topNote;
	}

	numSamples = rangeIndex;

	if (!numSamples) {
		outcome::failed(Error::NONE, Where::Multisample);
		deluge::edits::recordRanges(*request_.target.sound, request_.target.sourceIndex);
		return false;
	}

	storage_log::debug("distinct ranges: {}"_f, numSamples);

	// The builder above rebuilt the whole range collection: record it.
	deluge::edits::recordRanges(*request_.target.sound, request_.target.sourceIndex);

	delugeDealloc(sortArea);

	resetSilentOscVolume(request_.target);

	int32_t averageMSec = totalMSec / numSamples;

	// If source files had loop points set...
	if (numWithFileLoopPoints * 2 >= numSamples) {

		// If this led to an actual loop end pos, with more waveform after it, and the sample's not too long, we can do
		// a ONCE
		if (numWithResultingLoopEndPoints * 2 >= numSamples && averageMSec < 2002) {
			setImportRepeatMode(request_.target, SampleRepeatMode::Once);
		}
		else {
			setImportRepeatMode(request_.target, SampleRepeatMode::Loop);
		}
	}

	// Or if no loop points set...
	else {
		// If 2 seconds or less, set play mode to ONCE. Otherwise, cut
		setImportRepeatMode(request_.target, (averageMSec < 2002) ? SampleRepeatMode::Once : SampleRepeatMode::Cut);
	}

	chooseRange(request_, numSamples >> 1);

	getCurrentInstrument()->beenEdited();
	return true;
}

namespace {

/// @return The name a kit drum takes from @p sample's file: its filename past @p prefix_length characters, its
///         extension cut, made unique among @p kit's drums; none when it cannot be made unique.
std::optional<std::string> newDrumName(Kit& kit, const Sample& sample, int32_t prefix_length) {
	std::string name{&sample.filePath.c_str()[prefix_length]};
	if (const std::size_t dot = name.rfind('.'); dot != std::string::npos) {
		name.resize(dot);
	}
	if (kit.getDrumFromName(name.c_str()) != nullptr && kit.makeDrumNameUnique(&name, 2) != Error::NONE) {
		return std::nullopt;
	}
	return name;
}

/// @brief @p kit adopts @p drum, named @p name (or its placeholder with none), in @p step.
/// @return Its kit row; none when the kit could not take it, the drum let go then.
std::optional<deluge::project::KitRowId> adoptDrum(Kit& kit, SoundDrum& drum, const deluge::edits::StepOpening& step,
                                                   std::optional<std::string> name) {
	std::optional<deluge::project::KitRowId> id;
	if (kit.id()) {
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::AdoptKitRowDrum adopt{deluge::project::TrackId{*kit.id()}, drum,
		                                     std::move(name).value_or(std::string{drum.getDrumName()})};
		(void)deluge::edits::apply(ctx, adopt, step);
		id = adopt.id();
	}
	if (!id) {
		deluge::bridge::drop_held_params(&drum); // it never reached the kit
		AudioEngine::retire(&drum);
	}
	return id;
}

} // namespace

bool FolderImport::finishKit() {
	const int32_t numSamples = numSamples_;
	Sample** sortArea = sortArea_;
	const int32_t prefixAndDirLength = prefixAndDirLength_;

	Kit* kit = getCurrentKit();
	SoundDrum* firstDrum = (SoundDrum*)request_.target.sound;
	// The further drums and their rows are the sample visit's edits, in its step
	// (with none open, as from a spec, a step of their own)
	const deluge::edits::StepOpening step = deluge::edits::PreviewScope::open_step().value_or(
	    deluge::edits::StepOpening{.type = ActionType::KIT_ROW_EDIT, .addition = ActionAddition::ALLOWED});
	std::vector<deluge::project::KitRowId> added;

	{

		for (int32_t s = 0; s < numSamples; s++) {

			Sample* thisSample = sortArea[s];

			SoundDrum* drum;
			MultiRange* range;

			// If the first sample...
			if (s == 0) {

				drum = firstDrum;
				range = drum->getOrCreateFirstRange(0);
				if (!range) {
getOut:
					outcome::failed(Error::INSUFFICIENT_RAM, Where::Multisample);
					return false;
				}

				// Ensure osc type is "sample". For the later drums, calling setupAsSample() does this same thing
				if (request_.target.sound->oscType(request_.target.sourceIndex) != OscType::Sample) {
					request_.target.sound->killAllVoices();
					deluge::edits::settingFor(*request_.target.sound,
					                          deluge::edits::oscSettingPath(request_.target.sourceIndex, "type"),
					                          deluge::serialization::Value::make_text("sample"));
				}

				// Reset osc volume, if it's not automated
				const std::optional<deluge::bridge::LaneTarget> lane =
				    patchedLaneFor(request_.target, params::LOCAL_OSC_A_VOLUME + request_.target.sourceIndex);
				if (lane && lane->auto_param != nullptr && deluge::bridge::doc_of(*lane)->nodes().empty()) {
					if (const std::optional<deluge::project::ParamAddress> address = lane->address) {
						deluge::edits::Context ctx{*currentSong, currentSong->project};
						deluge::edits::SetParamValue edit{*address,
						                                  2147483647,
						                                  0,
						                                  0,
						                                  deluge::edits::SetParamValue::Resolve::EXACT,
						                                  true,
						                                  deluge::edits::SetParamValue::Write::SETUP};
						deluge::edits::apply(ctx, edit);
					}
				}

				drum->killAllVoices();
			}

			// Or, for subsequent samples...
			else {

				// Make the Drum and its ParamManager

				ParamManagerForTimeline paramManager;
				Error error = paramManager.setupWithPatching();
				if (error != Error::NONE) {
					goto getOut;
				}

				void* drumMemory = deluge::memory::alloc_fast(sizeof(SoundDrum));
				if (!drumMemory) {
					goto getOut;
				}

				drum = new (drumMemory) SoundDrum();

				range = drum->getOrCreateFirstRange(0);
				if (!range) {
					AudioEngine::retire(drum);
					goto getOut;
				}

				Sound::initParams(&paramManager);

				// The drum is a sample drum before the kit adopts it, so its record starts as one.
				drum->setupAsSample(&paramManager);
				drum->nameIsDiscardable = true;
				deluge::bridge::park_params(*currentSong, drum, *getCurrentClip(), paramManager, false); // for setDrum
				const std::optional<deluge::project::KitRowId> id =
				    adoptDrum(*kit, *drum, step, newDrumName(*kit, *thisSample, prefixAndDirLength));
				if (!id) {
					goto getOut;
				}
				added.push_back(*id);
			}

			AudioFileHolder* holder = range->getAudioFileHolder();
			holder->setAudioFile(nullptr);
			holder->filePath = thisSample->filePath;
			holder->setAudioFile(thisSample, drum->playsReversed(0), true);

			deluge::edits::recordRanges(*drum, 0);

			deluge::storage::browse::autoDetectSideChainSending(drum, 0, thisSample->filePath.c_str());

			if (s == 0) {
				// The further drums are named as the kit adopts them
				if (std::optional<std::string> name = newDrumName(*kit, *thisSample, prefixAndDirLength)) {
					deluge::edits::laneSettingFor(*drum, "name",
					                              deluge::serialization::Value::make_text(std::move(*name)));
				}
			}

			deluge::edits::settingFor(
			    *drum, "osc1/loopMode",
			    deluge::serialization::Value::make_integer(std::to_underlying(
			        (thisSample->getLengthInMSec() < 2002) ? SampleRepeatMode::Once : SampleRepeatMode::Cut)));

#if ALPHA_OR_BETA_VERSION
			deluge::contract::check(thisSample->isProjectReferenced(), "E217"_f);
#endif
			thisSample->removeReason("E395");
		}

		delugeDealloc(sortArea);
	}

	// A row on top of the clip's rows for each new drum, in the kit's order
	InstrumentClip* clip = getCurrentInstrumentClip();
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	for (const deluge::project::KitRowId id : added) {
		deluge::edits::AddNoteRow row{deluge::project::ClipId{clip->id()}, std::numeric_limits<int32_t>::max(), id};
		if (deluge::edits::apply(ctx, row, step) != Error::NONE) {
			outcome::failed(Error::INSUFFICIENT_RAM, Where::Multisample);
			return false;
		}
	}

	getCurrentInstrument()->beenEdited();

	outcome::follow_up(FollowUp::ClipRootRedraw);
	return true;
}

void FolderImport::releaseSamples() {
	// Remove reasons from any samples we loaded in just before
	for (Sample* thisSample : samples_) {
#if ALPHA_OR_BETA_VERSION
		deluge::contract::check(thisSample->isProjectReferenced(), "E213"_f);
#endif
		thisSample->removeReason("E392"); // Remove that temporary reason we added
	}
	samples_.clear();
	names_.clear();
	if (sortArea_ != nullptr) {
		delugeDealloc(sortArea_);
		sortArea_ = nullptr;
	}
}

void FolderImport::abort(Error error) {
	load_.cancel();
	pitchScan_.cancel(); // before the samples it reads are released
	pitchWanted_ = false;
	scratch_.setAudioFile(nullptr);
	releaseSamples();
	end(false, error);
}

void FolderImport::end(bool success, Error error) {
	importEnded(error);
	openGate();
	phase_ = Phase::Idle;
	if (request_.completion != nullptr) {
		request_.completion(success);
	}
}

void FolderImport::startPitch(Sample& sample, deluge::sample::PitchScan::Limits limits) {
	pitchSample_ = &sample;
	pitchLimits_ = limits;
	pitchWanted_ = !sample.midiNoteWithoutScan(doingSingleCycle_);
	if (pitchWanted_) {
		pitchScan_.arm(sample, limits);
	}
}

bool FolderImport::pitchReported() {
	if (!pitchWanted_) {
		return true;
	}
	if (pitchScan_.tick() == deluge::sample::PitchScan::Progress::Pending) {
		pitchScanTicks_++;
		return false;
	}
	pitchWanted_ = false;
	pitchGiveUps_ += pitchScan_.gaveUp() ? 1 : 0;
	pitchSample_->setMidiNoteFromFrequency(pitchScan_.result());
	return true;
}

void FolderImport::drainListing(deluge::io::Directory& dir) {
	listingsRun_++;
	for (;;) {
		auto entry = dir.read();
		if (!entry.has_value() || !entry->has_value()) {
			break; // an error, or the end of the folder
		}
		if ((*entry)->name[0] == '.' || (*entry)->is_directory || !isAudioFilename((*entry)->name)) {
			continue; // dot entries, folders, and anything that's not an audio file
		}
		names_.emplace_back((*entry)->name);
	}
}

} // namespace deluge::storage::browse
