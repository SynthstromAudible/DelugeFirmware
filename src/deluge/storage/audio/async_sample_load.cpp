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

#include "storage/audio/async_sample_load.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "storage/audio/audio_load_context.h"
#include "storage/audio/sample_load_walk.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#if DELUGE_STREAM_BENCH
#include "bench/stream_bench.h"
#include "runtime/app_loop.h"
#endif

#include "hid/display/display.h"
#include "libdeluge/audio_load.h"
#include "model/clip/audio_clip.h"
#include "model/drum/drum.h"
#include "model/output.h"
#include "model/song/song.h"
#include "storage/audio/audio_file_holder.h"
#include "storage/audio/audio_file_manager.h"
#include "util/notify.h"

#include <algorithm>
#include <utility>

namespace deluge::storage {

namespace {

/// A std::visit visitor made of lambdas.
template <typename... Fs>
struct Overloaded : Fs... {
	using Fs::operator()...;
};

} // namespace

AsyncSampleLoad::AsyncSampleLoad(Root root, AudioLoadContext* context)
    : root_{std::move(root)}, callerContext_{context}, context_{context} {
}

AsyncSampleLoad::OutstandingRequests::OutstandingRequests(OutstandingRequests&& other) noexcept
    : paths_{std::exchange(other.paths_, {})} {
}

AsyncSampleLoad::OutstandingRequests&
AsyncSampleLoad::OutstandingRequests::operator=(OutstandingRequests&& other) noexcept {
	if (this != &other) {
		forgetAll();
		paths_ = std::exchange(other.paths_, {});
	}
	return *this;
}

AsyncSampleLoad::OutstandingRequests::~OutstandingRequests() {
	forgetAll();
}

void AsyncSampleLoad::OutstandingRequests::forgetAll() noexcept {
	for (const std::string& path : paths_) {
		deluge_audio_load_forget(path.c_str());
	}
	paths_.clear();
}

AsyncSampleLoad AsyncSampleLoad::forSong(Song& song, AudioLoadContext* context) {
	return AsyncSampleLoad{SongRoot{&song}, context};
}

AsyncSampleLoad AsyncSampleLoad::forCrucialSong(Song& song, AudioLoadContext* context) {
	return AsyncSampleLoad{CrucialSongRoot{&song}, context};
}

AsyncSampleLoad AsyncSampleLoad::forOutput(Output& output, AudioLoadContext* context) {
	return AsyncSampleLoad{&output, context};
}

AsyncSampleLoad AsyncSampleLoad::forDrum(Drum& drum, AudioLoadContext* context) {
	return AsyncSampleLoad{&drum, context};
}

AsyncSampleLoad AsyncSampleLoad::forAudioClip(AudioClip& clip, AudioLoadContext* context) {
	return AsyncSampleLoad{&clip, context};
}

AsyncSampleLoad AsyncSampleLoad::forHolder(const SampleDemand& demand, AudioLoadContext* context) {
	return AsyncSampleLoad{demand, context};
}

AsyncSampleLoad::Progress AsyncSampleLoad::tick() {
	if (progress_.state != State::Loading) {
		return progress_;
	}

	if (audioFileManager.cardUnavailableForStreaming()) {
		// Nothing in flight can arrive from a card that cannot be read, and nothing new can be asked for: end.
		progress_.state = State::Failed;
		progress_.reason = Reason::CardUnusable;
		return progress_;
	}

	const uint32_t epoch = deluge_audio_load_epoch();
	if (walkWouldRepeat(epoch)) {
		// As a walk that settled nothing: it counts toward the stall bound, and waits for the loader's next answer.
		progress_.ticks++;
		if (stalledBound_.tick()) {
			progress_.state = State::Failed;
			progress_.reason = Reason::Stalled;
		}
		progress_.stalledTicks++;
		progress_.stalledUs = stalledBound_.elapsedUs();
		retickNow_ = false;
		return progress_;
	}
	epochAtLastWalk_ = epoch;

	progress_.ticks++;
	progress_.bound = 0;
	progress_.emptyHolders = 0;
	progress_.inFlight = 0;
	samplesInFlight_ = 0;
	outstanding_.reset();
	wavetableAwaitsSamples_ = false;
	context_ = callerContext_;
	scopeDepth_ = 0;
	ownFolderDepth_ = -1;

#if DELUGE_STREAM_BENCH
	const uint64_t walkStart = deluge::runtime::nowUs();
#endif
	SampleLoadVisitor& visitor = *this;
	std::visit(Overloaded{
	               [&visitor](const SongRoot& root) { root.song->walkSampleDemands(visitor); },
	               [&visitor](const CrucialSongRoot& root) { root.song->walkCrucialSampleDemands(visitor); },
	               [&visitor](Output* output) { (void)output->walkSampleDemands(visitor); },
	               [&visitor](Drum* drum) { (void)drum->walkSampleDemands(visitor); },
	               [&visitor](AudioClip* clip) { (void)clip->walkSampleDemands(visitor); },
	               [&visitor](const SampleDemand& demand) { visitor.demand(demand); },
	           },
	           root_);
#if DELUGE_STREAM_BENCH
	deluge::bench::noteWalkEnd(deluge::runtime::nowUs() - walkStart,
	                           progress_.bound + progress_.emptyHolders + progress_.inFlight);
#endif

	samplesSettled_ = (samplesInFlight_ == 0);
	// Progress is a demand settled since the previous walk, bound or empty. A walk that settles nothing while something
	// is still in flight counts toward the bound; one that settles anything starts the span again.
	const int32_t settled = progress_.bound + progress_.emptyHolders;
	const bool madeProgress = (settled > settledBefore_);
	settledBefore_ = settled;
	bool stalled = false;
	if (progress_.inFlight > 0 && !madeProgress) {
		stalled = stalledBound_.tick();
		progress_.stalledTicks++;
	}
	else {
		stalledBound_.reset();
		progress_.stalledTicks = 0;
	}
	progress_.stalledUs = stalledBound_.elapsedUs();
	retickNow_ = madeProgress || (wavetableAwaitsSamples_ && samplesInFlight_ == 0);
	if (progress_.inFlight == 0) {
		progress_.state = State::Loaded;
	}
	else if (stalled) {
		progress_.state = State::Failed;
		progress_.reason = Reason::Stalled;
	}
	return progress_;
}

bool AsyncSampleLoad::walkWouldRepeat(uint32_t epoch) const {
	const auto probing = [](const AudioLoadContext* context) {
		return context != nullptr && context->alternateDirStatus == AlternateLoadDirStatus::PROBING;
	};
	// A folder probe's answer and a wavetable's turn come from elsewhere than the loader's results.
	return progress_.ticks > 0 && samplesInFlight_ > 0 && !wavetableAwaitsSamples_ && epoch == epochAtLastWalk_
	       && !probing(callerContext_) && !(ownFolderMade_ && probing(&ownFolder_));
}

uint64_t AsyncSampleLoad::nextTickUs() const {
	if (progress_.state != State::Loading) {
		return deluge::runtime::kNever;
	}
	if (retickNow_ || progress_.ticks == 0) {
		return 0;
	}
	return stalledBound_.deadlineUs();
}

Walk AsyncSampleLoad::rangeCheckpoint(int32_t /*rangeIndex*/) {
	// No audio routine: nothing this load does holds the calling tier long enough to need one.
	return Walk::Continue;
}

Walk AsyncSampleLoad::drumCheckpoint() {
	return Walk::Continue;
}

void AsyncSampleLoad::clipCheckpoint() {
}

void AsyncSampleLoad::beginInstrumentScope(std::string_view dirPath, std::string_view name, ThingType thing,
                                           ScopeRule /*rule*/) {
	scopeDepth_++;
	// This load always reads the card, so a scope opens under either rule whenever no context is in effect.
	if (ownFolderDepth_ < 0 && AudioLoadContext::isNone(context_)) {
		if (!ownFolderMade_ || ownFolder_.alternateDir != AudioLoadContext::alternateDirFor(dirPath, name)
		    || ownFolder_.thing != thing) {
			ownFolder_ = AudioLoadContext::forInstrument(dirPath, name, thing);
			ownFolderMade_ = true;
		}
		contextOutsideOwnFolder_ = context_;
		context_ = &ownFolder_;
		ownFolderDepth_ = scopeDepth_;
	}
}

void AsyncSampleLoad::endInstrumentScope() {
	if (ownFolderDepth_ == scopeDepth_) {
		context_ = contextOutsideOwnFolder_;
		ownFolderDepth_ = -1;
	}
	scopeDepth_--;
}

void AsyncSampleLoad::demand(const SampleDemand& demand) {
	AudioFileHolder& holder = *demand.holder;
	if (holder.audioFile != nullptr) {
		progress_.bound++;
		return;
	}
	if (holder.filePath.empty()) {
		return;
	}
	if (std::ranges::find(settledEmpty_, &holder) != settledEmpty_.end()) {
		progress_.emptyHolders++;
		return;
	}

	const bool waveTable = (holder.audioFileType == AudioFileType::WAVETABLE);
	// A wavetable's blocking lookup reads the folder's status as it is, and PROBING reads as "does not exist".
	bool probing = (context_ != nullptr && context_->alternateDirStatus == AlternateLoadDirStatus::PROBING);
	if (waveTable && probing) {
		// Only a lookup collects the probe's answer. A sample waiting on the probe is one, but a load with no sample
		// left to look up would wait for ever, so a waiting wavetable collects it too. An answer that could not tell
		// leaves the status unresolved again, and the wavetable's own lookup then settles it.
		Error probeError = Error::NONE;
		(void)audioFileManager.collectFolderProbe(*context_, &probeError);
		probing = (context_->alternateDirStatus == AlternateLoadDirStatus::PROBING);
	}
	if (waveTable && (!samplesSettled_ || probing)) {
		wavetableAwaitsSamples_ = wavetableAwaitsSamples_ || !probing;
		progress_.inFlight++;
		return;
	}

	Error error = Error::NONE;
#if DELUGE_STREAM_BENCH
	const uint64_t acquireStart = deluge::runtime::nowUs();
#endif
	// Bound only once it is fully set up, so the audio routine never sounds a file that is still being built.
	AudioFile* file = holder.acquire(/*mayActuallyReadFile=*/true, &error, demand.makeWaveTableWorkAtAllCosts,
	                                 waveTable ? AsyncLoadMode::Blocking : AsyncLoadMode::AsyncOnly, context_);
#if DELUGE_STREAM_BENCH
	const uint64_t acquireUs = deluge::runtime::nowUs() - acquireStart;
#endif
	if (waveTable) {
		progress_.wavetableReads++;
	}
	if (error == Error::LOAD_IN_PROGRESS) {
#if DELUGE_STREAM_BENCH
		deluge::bench::noteWalkPart(deluge::bench::WalkPart::InFlightAcquire, acquireUs);
#endif
		progress_.inFlight++;
		samplesInFlight_++;
		outstanding_.add(holder.filePath);
		return;
	}

	if (file != nullptr) {
#if DELUGE_STREAM_BENCH
		const uint64_t setStart = deluge::runtime::nowUs();
#endif
		holder.setAudioFile(file, demand.reversed, demand.manuallySelected, demand.clusterLoadInstruction);
#if DELUGE_STREAM_BENCH
		deluge::bench::noteBind(holder.filePath.c_str(), acquireUs, deluge::runtime::nowUs() - setStart,
		                        static_cast<int>(demand.clusterLoadInstruction));
#endif
		progress_.bound++;
	}
	else {
		settledEmpty_.push_back(&holder);
		progress_.emptyHolders++;
		if (progress_.error == Error::NONE) {
			progress_.error = error;
		}
	}
	if (demand.clipToName != nullptr) {
		// A Clip the user named keeps its name; only an unnamed one is named after its sample
		if (demand.clipToName->name.empty()) {
			demand.clipToName->setName(holder.filePath);
		}
		if (error != Error::NONE) {
			deluge::base::notify::notice(error);
		}
	}
}

} // namespace deluge::storage
