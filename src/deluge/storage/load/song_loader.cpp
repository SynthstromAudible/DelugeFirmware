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

#include "storage/load/song_loader.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "hid/button.h"
#include "libdeluge/scheduler.h"
#include "memory/heaps.h"
#include "model/fx/chain_params.h"
#include "runtime/app_loop.h"
#include "storage/load/cancel_result.h"
#include "util/c_string.h"
#include <atomic>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#if DELUGE_STREAM_BENCH
#include "bench/stream_bench.h"
#endif
#include "board_config.h"            // PLACE_SDRAM_BSS
#include "deluge_storage_resource.h" // deluge_resource_loader_has_lowest
#include "gui/ui/ui.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/project_bridge/song_serialization.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "model/topology/topology_publication.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/stem_export/stem_export.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/audio/load_trace.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include "util/notify.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

PLACE_SDRAM_DATA SongLoader songLoader{};

char loopsRemainingText[] = "Loops remaining: xxxxxxxxxxx";

extern void setUIForLoadedSong(Song* song);
extern void setUIForNewSong(Song* song);
extern void setupBlankSong();

using namespace deluge::gui;

/// How long a load waits for the sample loader to settle before swapping anyway: a backstop so a card
/// that never settles still lets the song through.
constexpr double kLoadSettleTimeoutSeconds = 5.;

SongLoader::State SongLoader::state() const {
	if (!performingLoad) {
		return State::Idle;
	}
	return loadPhase_ == LoadPhase::STAGE || loadPhase_ == LoadPhase::LIST ? State::Staging : State::Begun;
}

std::optional<Error> SongLoader::takeStageFailure() {
	return std::exchange(stageFailure_, std::nullopt);
}

void SongLoader::failStage(Error error) {
	activeDeserializer = stagingPrevious_;
	releaseSongStaging();
	stageFailure_ = error;
	deluge::base::notify::notice(error);
	endLoad(SongLoadOutcome::NotLoaded);
}

std::string_view SongLoader::stagedDir() const {
	const std::string_view path{stagingPath_};
	const size_t slash = path.rfind('/');
	return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

std::string_view SongLoader::stagedName() const {
	const std::string_view path{stagingPath_};
	const size_t slash = path.rfind('/');
	const std::string_view leaf = slash == std::string_view::npos ? path : path.substr(slash + 1);
	return leaf.substr(0, leaf.rfind('.'));
}

ActionResult SongLoader::loadButtonAction(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;
	if (b != LOAD && b != SELECT_ENC) {
		return ActionResult::NOT_DEALT_WITH;
	}
	// Released with every essential sample loaded: the swap the load is waiting on can be armed.
	if (!on && currentUIMode == UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_UNARMED) {
		// Not armable, because the song has already swapped...
		if (!session.armForSongSwap()) {
			currentUIMode = UI_MODE_LOADING_SONG_NEW_SONG_PLAYING;
		}
		else {
			currentUIMode = UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED;
			displayArmedPopup();
		}
	}
	return ActionResult::DEALT_WITH;
}

void SongLoader::armedSelectEncoderAction(int8_t offset) {
	if (currentUIMode != UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED) {
		return;
	}
	session.numRepeatsTilLaunch = std::clamp<int32_t>(session.numRepeatsTilLaunch + offset, 1, 9999);
	displayLoopsRemainingPopup();
}

bool SongLoader::isLoadingSong() const {
	return performingLoad || (browserUp_ != nullptr && browserUp_());
}

void SongLoader::queueLoadNextSongIfAvailable(int8_t offset) {
	// For queueing while playing only, and never over a load in flight.
	if (!playbackHandler.isEitherClockActive() || performingLoad || offset == 0) {
		return;
	}
	// A stem export plays the song pass after pass, holding the output, clip or drum note row it is exporting: a
	// swap to the next song would free them under it.
	if (stemExport.processStarted) {
		return;
	}
	const std::string& dir = currentSong->project.metadata.dir_path;
	if (dir.empty()) {
		return; // a song never saved has no folder, so nothing to step through
	}
	const std::string current = currentSong->project.metadata.name + currentSong->project.metadata.file_extension;
	nextSongDir_ = dir;
	nextSongFrom_ = dir + "/" + current;
	nextSongFromSong_ = currentSong;
	nextSong_.arm(nextSongLister_, dir, current, offset > 0 ? 1 : -1);
	listDeadlineUs_ = deluge::runtime::nowUs() + kListBoundUs;
	performingLoad = true;
	loadPhase_ = LoadPhase::LIST;
	// Up from the command, as the load's start raises it: the listing is part of the wait.
	deluge::base::notify::notice_working("Loading");
	listAnimation_ = deluge::hid::display::OLED::workingAnimationRaises();
	deluge::runtime::appLoop.request(jobId);
}

void SongLoader::runListSegment() {
	if (nextSong_.tick() && deluge::runtime::nowUs() < listDeadlineUs_) {
		return;
	}
	const std::optional<std::string> next = nextSong_.result();
	const bool sameSong = currentSong == nextSongFromSong_
	                      && nextSongFrom_
	                             == currentSong->project.metadata.dir_path + "/" + currentSong->project.metadata.name
	                                    + currentSong->project.metadata.file_extension;
	// What the command checked, checked again: the listing took the channel's time, and the song it was asked over,
	// the clock and a stem export may all have changed meanwhile.
	if (!next.has_value() || !sameSong || !playbackHandler.isEitherClockActive() || stemExport.processStarted) {
		endListing();
		return;
	}
	if (playbackHandler.holdNextSongIfBusy()) {
		endListing();
		return;
	}
	const std::string path = nextSongDir_ + "/" + *next;
	nextSong_.drop();
	nextSongFromSong_ = nullptr;
	loadPhase_ = LoadPhase::NONE;
	performingLoad = false;
	AudioEngine::logAction("beginLoad");
	// The completion owns the post-load settings write and the UI-mode reset.
	startLoadOf(path, [](SongLoadOutcome outcome) {
		recordLastOpened(outcome);
		currentUIMode = UI_MODE_NONE;
	});
}

void SongLoader::endListing() {
	nextSong_.drop();
	nextSongFromSong_ = nullptr;
	loadPhase_ = LoadPhase::NONE;
	performingLoad = false;
	// The UI stays live through LIST: another feature may have raised the one animation since, and keeps it.
	if (deluge::hid::display::OLED::workingAnimationRaises() == listAnimation_) {
		deluge::base::notify::notice_clear_working();
	}
}

void SongLoader::endLoad(SongLoadOutcome outcome) {
	essentialLoad_.reset();
	restLoad_.reset();
	loadPhase_ = LoadPhase::NONE;
	loadToDelete_ = nullptr;
	performingLoad = false;

	// The backstop for the staged song: every way a load can end passes through here, so a buffer that
	// survived an early return is freed exactly once and the next load starts from a clear path.
	releaseSongStaging();
	songDocument_.release();
	stagingPath_.clear();
	stagingPrevious_ = nullptr;

	// beginLoad() raised the loading animation. While it runs, the display timer animates it instead of
	// timing out popups, so a failure's error popup would stay up for good.
	if (outcome == SongLoadOutcome::NotLoaded) {
		deluge::base::notify::notice_clear_working();
	}

	// Cleared before the call so a completion that starts another load doesn't inherit this one's.
	void (*onComplete)(SongLoadOutcome) = loadOnComplete_;
	loadOnComplete_ = nullptr;
	if (onComplete != nullptr) {
		onComplete(outcome);
	}
}

void SongLoader::beginLoad(std::string_view path, void (*onComplete)(SongLoadOutcome)) {
	// The browser stays live and interactive for the whole of LIST and STAGE, which for a large song is many
	// ticks, and not every caller checks this flag on the way in. A second press would re-enter, find stagingPath_
	// already pinned, and carry on staging the FIRST song while the user believes they chose the second -- with a
	// channel request possibly already in flight against the old buffer.
	//
	// The window spans many ticks for a large song, so this guard is real, not decorative.
	if (performingLoad) {
		return;
	}
	startLoadOf(path, onComplete);
}

void SongLoader::startLoadOf(std::string_view path, void (*onComplete)(SongLoadOutcome)) {
	loadOnComplete_ = onComplete;
	performingLoad = true;
	stageFailure_.reset();
	stagingPath_ = path;
	stagingPrevious_ = activeDeserializer;

	// The song is read into memory FIRST, on this tier, before any of it is parsed. Staging it a tick at
	// a time is what lets the read go through the channel at all: the Rust driver only makes progress
	// once we return to the run loop, so a request issued from inside one pass that does not yield could
	// never be answered.
	//
	// It also surfaces an unreadable-file failure before startLoad() deletes the outgoing song: after that
	// point, an unreadable file leaves the messy recovery its `fail:` block exists to perform. Staging first
	// stops the load before anything has been destroyed.
	// Raised here, not in startLoad(), because the waiting starts here: a large song stages for
	// many ticks before its parse even begins, and would otherwise do it in silence.
	deluge::base::notify::notice_working("Loading");

	loadPhase_ = LoadPhase::STAGE;

	// Attempt it once here rather than waiting for the next loadRoutine() pass. Boot loads the startup
	// song before the jobs are running, so a beginLoad() that only parked would never be
	// picked up and the device would sit at the splash screen forever.
	runStageSegment();
	// The run above may have been made outside the loop's pass, where a time it asked for wakes nothing.
	deluge::runtime::appLoop.request(jobId);
}

/// @brief Fill @ref songStaging_ from the card, a tick at a time, then move the load on to BEGIN.
///
/// Runs on the interaction tier, which is the whole point: returning to the run loop between attempts
/// is what lets the Rust driver run at all. Nothing here touches the outgoing song, so abandoning the
/// load from this phase costs only the buffer.
void SongLoader::runStageSegment() {
	switch (StorageManager::stageDocument(stagingPath_.c_str(), &songStaging_)) {
	case StorageManager::StagedOpen::Deferred:
		return; // Ask again next pass.

	case StorageManager::StagedOpen::Failed:
		// Nothing has been destroyed yet, so there is nothing to recover -- say so and stop, leaving
		// the browser open so the user can pick another song.
		failStage(Error::FILE_CORRUPTED);
		return;

	case StorageManager::StagedOpen::Opened: {
#if DELUGE_STREAM_BENCH
		const uint64_t parseStart = deluge::runtime::nowUs();
#endif
		// Record-first load: parse the whole document into a Value tree now, while nothing has been destroyed,
		// so a corrupt file still leaves the browser open. BEGIN replays the tree to readFromFile.
		const Error parsed = songDocument_.open(std::span<const uint8_t>(songStaging_.buffer, songStaging_.size),
		                                        StorageManager::documentIsJson(stagingPath_.c_str()), "song");
#if DELUGE_STREAM_BENCH
		deluge::bench::noteLoadStage(deluge::runtime::nowUs() - parseStart);
#endif
		if (parsed != Error::NONE) {
			failStage(Error::FILE_CORRUPTED);
			return;
		}
		loadPhase_ = LoadPhase::BEGIN;
		return;
	}
	}
}

/// @brief Free the staged song's bytes.
///
/// Called as soon as the deserializer is finished with them, and again from endLoad() as a backstop so
/// no path that abandons a load can leak a megabyte. `stagingPath_` deliberately OUTLIVES this --
/// startLoad() still needs the name of the song it just read -- and endLoad() clears it.
void SongLoader::releaseSongStaging() {
	StorageManager::releaseStaging(&songStaging_);
}

void SongLoader::loadRoutine() {
#if DELUGE_STREAM_BENCH
	const auto phase = loadPhase_;
	const uint64_t start = deluge::runtime::nowUs();
	// Read before runPhase(), which may end the load it ticks and drop it.
	const auto* walking = phase == LoadPhase::ESSENTIAL && essentialLoad_.has_value() ? &*essentialLoad_
	                      : phase == LoadPhase::AWAIT_ARM && restLoad_.has_value()    ? &*restLoad_
	                                                                                  : nullptr;
	deluge::storage::AsyncSampleLoad::Progress walked{};
	runPhase();
	if (walking != nullptr && (phase == LoadPhase::ESSENTIAL ? essentialLoad_.has_value() : restLoad_.has_value())) {
		walked = walking->progress();
	}
	deluge::bench::noteLoadStep(static_cast<int>(phase), deluge::runtime::nowUs() - start, walked.bound,
	                            walked.emptyHolders, walked.inFlight);
#else
	runPhase();
#endif
	armNextRun();
}

void SongLoader::armNextRun() {
	using deluge::runtime::appLoop;
	const uint64_t now = deluge::runtime::nowUs();
	uint64_t next = deluge::runtime::kNever;
	switch (loadPhase_) {
	case LoadPhase::NONE:
		return;
	case LoadPhase::LIST:
		// The listing's answer wakes the job. The recheck runs for the whole of LIST: a listing held behind another
		// lister raises no wake, and the deadline needs a run to be seen.
		next = std::min({nextSongLister_.waitDeadlineUs(), now + kRecheckUs, listDeadlineUs_});
		break;
	case LoadPhase::STAGE:
		next = StorageManager::stagingNextRunUs(songStaging_);
		break;
	case LoadPhase::BEGIN:
	case LoadPhase::ARM:
		next = 0;
		break;
	case LoadPhase::ESSENTIAL:
		next = essentialLoad_.has_value() ? essentialLoad_->nextTickUs() : 0;
		break;
	case LoadPhase::SETTLE: {
		// settleDeadline_ is on getSystemTime(), the clock the app loop's is rounded from: round up past it.
		const uint64_t deadline = static_cast<uint64_t>(std::ceil(settleDeadline_ * 1'000'000.0)) + 1;
		next = std::min(deadline, now + kRecheckUs);
		break;
	}
	case LoadPhase::AWAIT_ARM:
		next = now + kRecheckUs;
		if (restLoad_.has_value()) {
			next = std::min(next, restLoad_->nextTickUs());
		}
		break;
	case LoadPhase::FINISH:
		next = restLoad_.has_value() ? restLoad_->nextTickUs() : 0;
		break;
	}
	if (next == 0) {
		appLoop.request(jobId);
	}
	else if (next != deluge::runtime::kNever) {
		appLoop.requestAt(jobId, next);
	}
}

void SongLoader::runPhase() {
	switch (loadPhase_) {
	case LoadPhase::NONE:
		return;

	case LoadPhase::LIST:
		runListSegment();
		return;

	case LoadPhase::STAGE:
		runStageSegment();
		return;

	case LoadPhase::BEGIN:
		runBeginSegment();
		return;

	case LoadPhase::ESSENTIAL:
		tickEssential();
		return;

	case LoadPhase::SETTLE:
		// The loader queue holding no lowest-priority (failed-and-requeued) items means the async fill
		// task has settled. Observing that from here, rather than waiting on it, is the point: the fill
		// task only makes progress once we return to the run loop.
		if (deluge_resource_loader_has_lowest(GeneralMemoryAllocator::get().resourceManager())
		    && getSystemTime() < settleDeadline_) {
			return;
		}
		runArmSegment();
		return;

	case LoadPhase::ARM:
		// Only reachable if runArmSegment() parked here, which it does not; kept so the switch is total.
		runArmSegment();
		return;

	case LoadPhase::AWAIT_ARM:
		// The rest of the samples arrive WHILE the user decides, ticked here a walk at a time rather than run
		// to completion up front.
		tickRest();
		if (currentUIMode == UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED
		    || currentUIMode == UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_UNARMED) {
			return;
		}
		runFinishSegment();
		return;

	case LoadPhase::FINISH:
		tickFinish();
		return;
	}
}

void SongLoader::runBeginSegment() {
#if DELUGE_STREAM_BENCH
	const uint64_t beginStart = deluge::runtime::nowUs();
#endif
	if (arrangement.hasPlaybackActive()) {
		playbackHandler.switchToSession();
	}

	// STAGE read the song on the interaction tier before this phase began, and parsed it into a Value tree.
	// Bytes that never arrived end the load the way a corrupt file does.
	//
	// stagingPrevious_ is what `activeDeserializer` is put back to at every exit. Nothing here points it elsewhere
	// (the song is read through a Value tree, not a memory reader), but code downstream writes through that global
	// (the song saver's sample collection reads Cluster::size, 32 KiB, into it), so every exit restores it regardless.
	Error error = Error::NONE;
	if (songStaging_.buffer == nullptr) {
		songDocument_.release();
		activeDeserializer = stagingPrevious_;
		releaseSongStaging();
		deluge::base::notify::notice(Error::FILE_CORRUPTED);
		endLoad(SongLoadOutcome::NotLoaded);
		return;
	}

	// STAGE parsed those bytes into the Value tree the read below replays; the tree owns its own copies, so
	// the staged bytes can go now.
	releaseSongStaging();

	// Every UI is about to be taken down, and none will hear the releases of pads still held: end each held gesture
	// now, through the UIs that started it, while the song it plays is still alive. Before the mode below, which
	// would hide an audition from the release that ends it, and before the undo history goes: a release can record an
	// action (a tap on a note deletes it), and none may outlive the song it would revert.
	matrixDriver.noPressesHappening();
	actionLogger.deleteAllLogs();

	currentUIMode = UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES;
	indicator_leds::setLedState(IndicatorLED::LOAD, false);
	indicator_leds::setLedState(IndicatorLED::BACK, false);
	playbackHandler.dropHeldNextSong();

	nullifyUIs();

	deletedPartsOfOldSong = true;

	// If not currently playing, don't load both songs at once (this avoids any RAM overfilling, fragmentation etc.)
	if (!playbackHandler.isEitherClockActive()) {
		// The old song's armed clips go: the arm flash stops
		deluge::base::notify::raise(deluge::base::notify::Dirty::ClipArming);

		deleteOldSongBeforeLoadingNew();
	}
	else {
		// The view keeps the playing song's mod controllable, so the knobs go on adjusting the song that is still
		// playing -- until the swap, whose interaction side lets go of it (deluge::playback::songSwappedOut()) before
		// FINISH frees it.
		AudioEngine::logAction("arming for song swap");
		AudioEngine::songSwapAboutToHappen();
		AudioEngine::logAction("song swap armed");
		playbackHandler.songSwapShouldPreserveTempo = Buttons::isButtonPressed(deluge::hid::button::TEMPO_ENC);
	}

#if DELUGE_STREAM_BENCH
	const uint64_t constructStart = deluge::runtime::nowUs();
#endif
	void* songMemory = deluge::memory::alloc_fast(sizeof(Song));
	if (!songMemory) {
ramError:
		error = Error::INSUFFICIENT_RAM;

someError:
		deluge::base::notify::notice(error);
		songDocument_.release();
		releaseSongStaging();
		activeDeserializer = stagingPrevious_;
fail:
		// We couldn't load the requested song. Recover to a usable state and stop.
		//
		// No Song is reconstructed into `songMemory` here: under memory pressure songMemory is null if its initial
		// allocation failed, or already freed if we arrived via block B's error cleanup (gotErrorAfterCreatingSong),
		// and setupBlankSong() below can reallocate that very freed block as the new currentSong, so reconstructing
		// into (and later freeing) songMemory would leave currentSong dangling and crash the next load.
		if (preLoadedSong && preLoadedSong != currentSong) {
			// A half-loaded song may still occupy songMemory (e.g. we arrived from a read failure) - free it.
			deluge::model::discard_incoming(); // no swap will make it current
			void* toDealloc = dynamic_cast<void*>(preLoadedSong);
			preLoadedSong->~Song(); // Will also delete paramManager
			delugeDealloc(toDealloc);
			preLoadedSong = nullptr;
		}

		// If we already deleted the old song, make a new blank one. This will take us back to the instrument clip view.
		if (!currentSong) {
			setupBlankSong();
			audioFileManager.deleteAnyTempRecordedSamplesFromMemory();
		}
		// Otherwise the old song survived (a load during playback deletes it only once the swap is done), but its UIs
		// were taken down above: put its root UI back, or nothing would take input again. No swap is coming to replace
		// it, so the render's reverb update may walk it again.
		else {
			currentSong->soundsDeletedForSwap.store(false, std::memory_order_release);
			if (uiStackEmpty()) {
				setUIForLoadedSong(currentSong);
			}
		}

		currentUIMode = UI_MODE_NONE;
		endLoad(SongLoadOutcome::NotLoaded);
		return;
	}

	preLoadedSong = new (songMemory) Song();
	error = preLoadedSong->paramManager.setupUnpatched();
	if (error != Error::NONE) {
gotErrorAfterCreatingSong:
		void* toDealloc = dynamic_cast<void*>(preLoadedSong);
		preLoadedSong->~Song(); // Will also delete paramManager
		delugeDealloc(toDealloc);
		preLoadedSong = nullptr;
		goto someError;
	}

	deluge::model::initGlobalParams(&preLoadedSong->paramManager);

	AudioEngine::logAction("initialized new song");

#if DELUGE_STREAM_BENCH
	const uint64_t readStart = deluge::runtime::nowUs();
#endif
	// Will return false if we ran out of RAM. This isn't currently detected for while loading ParamNodes, but chances
	// are, after failing on one of those, it'd try to load something else and that would fail.
	error = deluge::bridge::loadSong(*preLoadedSong, songDocument_.reader());
	// The tree is only needed during the read.
	songDocument_.release();
	if (error != Error::NONE) {
		goto gotErrorAfterCreatingSong;
	}
	AudioEngine::logAction("read new song from file");

	activeDeserializer = stagingPrevious_;

	preLoadedSong->project.metadata.dir_path = stagedDir();

	const std::string_view stagedPath{stagingPath_};
	const std::string_view leaf = stagedPath.substr(stagedDir().size() + (stagedDir().empty() ? 0 : 1));
	if (const auto lastDot = leaf.rfind('.'); lastDot != std::string_view::npos) {
		preLoadedSong->project.metadata.file_extension = leaf.substr(lastDot);
	}

	sampleLoadContext_ =
	    deluge::storage::AudioLoadContext::forSong(std::string{stagedDir()}.c_str(), std::string{stagedName()}.c_str());

#if DELUGE_STREAM_BENCH
	const uint64_t claimStart = deluge::runtime::nowUs();
#endif
	// Search existing RAM for all samples, to lay a claim to any which will be needed for this new Song.
	// Do this before loading any new Samples from file, in case we were in danger of discarding any from RAM that we
	// might actually want
	preLoadedSong->loadAllSamples(false, &sampleLoadContext_);
#if DELUGE_STREAM_BENCH
	deluge::bench::noteLoadBegin(constructStart - beginStart, readStart - constructStart, claimStart - readStart,
	                             deluge::runtime::nowUs() - claimStart);
#endif

	// Load samples from files, just for currently playing Sounds (or if not playing, then all Sounds). This pass
	// reads the card, walking a tick at a time on this tier, through the loader every other consumer uses.
	essentialIsCrucial_ = playbackHandler.isEitherClockActive();
	if (essentialIsCrucial_) {
		// Traced on the host only, so a gate can see exactly what this pass bound before any later pass binds more.
		DELUGE_LOAD_TRACE("crucial begin");
		essentialLoad_.emplace(deluge::storage::AsyncSampleLoad::forCrucialSong(*preLoadedSong, &sampleLoadContext_));
	}
	else {
		essentialLoad_.emplace(deluge::storage::AsyncSampleLoad::forSong(*preLoadedSong, &sampleLoadContext_));
	}
	loadPhase_ = LoadPhase::ESSENTIAL;
}

void SongLoader::tickEssential() {
	// An end is an end, whatever its reason: whatever this pass does not bind is left for finishLoad()'s
	// mop-up pass. A Failed end displays nothing here -- the per-demand errors have already been shown, by
	// the same code that shows them elsewhere.
	if (essentialLoad_->tick().state == deluge::storage::AsyncSampleLoad::State::Loading) {
		return;
	}
	if (essentialIsCrucial_) {
		DELUGE_LOAD_TRACE("crucial end");
	}
	essentialLoad_.reset();
	deluge::bridge::recordLoadedSounds(*preLoadedSong);

	// The new song's essential clusters still have to finish arriving before the swap. Park here and let
	// loadRoutine() watch for it: the fill task that does the arriving only runs once we return to the run loop.
	settleDeadline_ = getSystemTime() + kLoadSettleTimeoutSeconds;
	loadPhase_ = LoadPhase::SETTLE;
}

void SongLoader::runArmSegment() {
	preLoadedSong->project.metadata.name = stagedName();
	(void)deluge::modulation::publishSongLanes(*preLoadedSong); // the swap, armed or now, hands it to the render
	(void)deluge::bridge::publish_incoming(*preLoadedSong);     // and its outputs, read from the swap's first block
	// Read and its essential samples in: a launch event or a stop may swap it in from here on, and not before.
	preLoadedSongIsComplete.store(true, std::memory_order_release);

	loadToDelete_ = currentSong;

	// Once the swap is armed the render performs it at the launch tick, which can be before this function returns, and
	// the swap clears preLoadedSong. The song itself lives on as currentSong, so keep hold of it here.
	Song* const loadedSong = preLoadedSong;

	if (playbackHandler.isEitherClockActive()) {

		// If load button was already released while that loading was happening, arm for song-swap now
		if (!Buttons::isButtonPressed(deluge::hid::button::LOAD)) {
			bool result = session.armForSongSwap();

			// If arming couldn't really be done, e.g. because current song had no Clips currently playing, swap has
			// already occurred
			if (!result) {
				runFinishSegment();
				return;
			}

			currentUIMode = UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED;
			displayArmedPopup();
		}

		// Otherwise, set up so that the song-swap will be armed as soon as the user releases the load button
		else {
			deluge::base::notify::notice_clear_working();
			(void)deluge::base::notify::notice_popup("Loading complete", static_cast<uint8_t>(PopupType::LOADING),
			                                         true);
			currentUIMode = UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_UNARMED;
		}

		// We're now waiting, either for the user to arm, or for the arming to launch the song-swap. Get loading all the
		// rest of the samples which weren't needed right away. (though we might run out of RAM cos we haven't discarded
		// all the old samples yet)
		AudioEngine::logAction("asking for samples");
		restLoad_.emplace(deluge::storage::AsyncSampleLoad::forSong(*loadedSong, &sampleLoadContext_));
		// Park until currentUIMode leaves the two loading modes - the arming, or the swap the arming
		// launches, is what moves it. The rest pass walks on while we wait, ticked from loadRoutine().
		loadPhase_ = LoadPhase::AWAIT_ARM;
		return;
	}

	playbackHandler.doSongSwap();
	runFinishSegment();
}

void SongLoader::tickRest() {
	if (restLoad_.has_value() && restLoad_->tick().state != deluge::storage::AsyncSampleLoad::State::Loading) {
		// An end is an end, whatever its reason: see tickEssential(). What did not arrive is what
		// FINISH's pass has always been for.
		restLoad_.reset();
	}
}

void SongLoader::runFinishSegment() {
#if DELUGE_STREAM_BENCH
	struct SegmentTimer {
		uint64_t start = deluge::runtime::nowUs();
		~SegmentTimer() { deluge::bench::noteLoadPart("finish segment", deluge::runtime::nowUs() - start); }
	} segmentTimer;
#endif
	// The swap's interaction side let go of the knobs (deluge::playback::songSwappedOut()); nothing is under them until
	// the new song's UI is up, so the panel must not go on showing the old song's values. Here rather than at the swap,
	// which an armed launch runs on the audio tier.
	indicator_leds::clearKnobIndicatorLevels();
	for (auto led : indicator_leds::modLed) {
		indicator_leds::setLedState(led, false);
	}
	// To override our popup if we did one. (Still necessary?)
	deluge::base::notify::notice_working("Loading");
	// The swap's been done and the first tick of the new song has been done; any samples wanting data
	// loaded are drained by the async fill task.

	// Delete the old song
	AudioEngine::logAction("deleting old song");
	if (loadToDelete_ != nullptr) {
		// No action may outlive the song it would revert. The knobs went on adjusting the outgoing song until the swap,
		// and a handler the render preempted at the swap finished on it; the empty UI stack keeps the action logger
		// from recording any of that, and this keeps it so whatever the logger's own rule becomes.
		actionLogger.deleteAllLogs();
		// Handed to the render, which lets go of it before it is freed.
		AudioEngine::retire(loadToDelete_);
		// Wait until it is freed: the retry below loads samples into the RAM the old song gives back (its model
		// payloads follow two render blocks later, through the reclaim job).
		AudioEngine::awaitRetired();
		loadToDelete_ = nullptr;
	}

	audioFileManager.deleteAnyTempRecordedSamplesFromMemory();

	// Try one more time to load all AudioFiles - there might be more RAM free now. The pass the arm wait started
	// is ADOPTED rather than replaced: it is already walking this same song, and starting a second walk over it
	// would ask the card for what is on its way. A load that never armed has none, and gets one here.
	if (!restLoad_.has_value()) {
		restLoad_.emplace(deluge::storage::AsyncSampleLoad::forSong(*currentSong, &sampleLoadContext_));
	}
	loadPhase_ = LoadPhase::FINISH;
}

void SongLoader::tickFinish() {
#if DELUGE_STREAM_BENCH
	const uint64_t walkStart = deluge::runtime::nowUs();
#endif
	tickRest();
#if DELUGE_STREAM_BENCH
	deluge::bench::noteLoadPart("finish walk", deluge::runtime::nowUs() - walkStart);
	const uint64_t tailStart = deluge::runtime::nowUs();
	struct TailTimer {
		uint64_t start;
		~TailTimer() { deluge::bench::noteLoadPart("finish tail", deluge::runtime::nowUs() - start); }
	};
	std::optional<TailTimer> tail;
#endif
	if (restLoad_.has_value()) {
		return; // still walking
	}
#if DELUGE_STREAM_BENCH
	tail.emplace(TailTimer{tailStart});
#endif
	AudioEngine::logAction("done loading new song");
	deluge::bridge::recordLoadedSounds(*currentSong);
	currentSong->markAllInstrumentsAsEdited();

	sampleLoadContext_ = {};

	PadLEDs::doGreyoutInstantly(); // This will get faded out of just below
	setUIForNewSong(currentSong);
	currentUIMode = UI_MODE_NONE;

	deluge::base::notify::notice_clear_working();

	endLoad(SongLoadOutcome::Loaded);
}

deluge::gui::CancelResult SongLoader::cancelLoad() {
	using deluge::gui::CancelResult;
	switch (loadPhase_) {
	case LoadPhase::NONE:
		return CancelResult::Stale;
	case LoadPhase::LIST:
		// A folder listing is all LIST holds: nothing to put back, and no completion to run.
		endListing();
		return CancelResult::Cancelled;
	case LoadPhase::STAGE:
		// The staged bytes are all the load holds, and the deserializer is not pointed at them until the phase
		// ends, so endLoad()'s release is the whole of the undo.
		endLoad(SongLoadOutcome::NotLoaded);
		return CancelResult::Cancelled;
	default:
		return CancelResult::Refused;
	}
}

void SongLoader::displayArmedPopup() {
	deluge::base::notify::notice_clear_working();
	(void)deluge::base::notify::notice_popup("Song will begin...", static_cast<uint8_t>(PopupType::LOADING), true);
}

void SongLoader::displayLoopsRemainingPopup() {
	if (currentUIMode == UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED) {
		deluge::base::notify::notice_clear_working();
		intToString(session.numRepeatsTilLaunch, &loopsRemainingText[17]);
		(void)deluge::base::notify::notice_popup(loopsRemainingText, static_cast<uint8_t>(PopupType::LOADING), true);
	}
}

/// @brief The completion of a load the user asked for: with LASTOPENED, record the song in the settings file.
///
/// Only a load that brought a song in records one. The current song after any other ending is the one that was
/// already there, or a blank stand-in after a failure, and neither is a song the user just opened.
void recordLastOpened(SongLoadOutcome outcome) {
	if (outcome == SongLoadOutcome::Loaded && FlashStorage::defaultStartupSongMode == StartupSongMode::LASTOPENED) {
		runtimeFeatureSettings.writeSettingsToFile();
	}
}
