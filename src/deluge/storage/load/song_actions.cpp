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

/// @file
/// @brief CLEAR SONG: the song replaced by a new default one, every UI taken down for the swap.

#include "storage/load/song_actions.h"
#include "base/notify/outcome.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/fx/chain_params.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/load/song_loader.h"
#include "util/outcome.h"

import std.compat;

import deluge.music.core;
import deluge.base.contract;

using namespace deluge::site::literals;
extern void deleteOldSongBeforeLoadingNew();

namespace deluge::storage::load {
namespace {

/// @brief The loading gate closed for a scope (`GateOwner::ClearSong`), and opened again on every way out of it.
class GateScope {
public:
	GateScope() noexcept {
		deluge::outcome::raise(deluge::base::notify::OutcomeKind::GateChanged,
		                       deluge::base::notify::GateOutcome{true, deluge::base::notify::GateOwner::ClearSong});
	}
	~GateScope() {
		deluge::outcome::raise(deluge::base::notify::OutcomeKind::GateChanged,
		                       deluge::base::notify::GateOutcome{false, deluge::base::notify::GateOwner::ClearSong});
	}
	GateScope(const GateScope&) = delete;
	GateScope& operator=(const GateScope&) = delete;
};

/// @brief No memory for the new song: the old one may be gone already and every UI is down, so nothing can go on.
[[noreturn]] void freezeOutOfMemory() {
	deluge::contract::fail("E458"_f);
}

} // namespace

void clearSong() {
	// A MIDI next song still listing its folder gives way to the clear.
	songLoader.dropNextSongListing();
	// Nothing that checks the UI mode may start a gesture on either song while one replaces the other.
	const GateScope gate;
	if (playbackHandler.playbackState
	    && (playbackHandler.isInternalClockActive() || currentPlaybackMode == &arrangement)) {
		playbackHandler.endPlayback();
	}
	actionLogger.deleteAllLogs();
	playbackHandler.dropHeldNextSong();
	deluge::outcome::follow_up(deluge::base::notify::FollowUp::ReleaseUis);
	if (!playbackHandler.isEitherClockActive()) {
		deleteOldSongBeforeLoadingNew();
	}
	else {
		AudioEngine::songSwapAboutToHappen();
	}

	void* const memory = deluge::memory::alloc_fast(sizeof(Song));
	if (memory == nullptr) {
		freezeOutOfMemory();
	}
	preLoadedSong = std::construct_at(static_cast<Song*>(memory));
	preLoadedSong->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&preLoadedSong->paramManager);
	preLoadedSong->setupDefault();

	Song* const old = currentSong;
	preLoadedSong->ensureAtLeastOneSessionClip();               // the built-in default synth; reads no card
	preLoadedSong->live.rows.settle(*preLoadedSong);            // its rows, as the render plays them from the swap on
	(void)deluge::modulation::publishSongLanes(*preLoadedSong); // the swap below hands it to the render
	(void)deluge::bridge::publish_incoming(*preLoadedSong);     // and its outputs, read from the swap's first block
	// Complete: until now a launch event on the render must not have swapped it in. The swap below clears this again.
	preLoadedSongIsComplete.store(true, std::memory_order_release);
	playbackHandler.doSongSwap(playbackHandler.isEitherClockActive());
	if (old != nullptr) {
		AudioEngine::retire(old);
		AudioEngine::awaitRetired();
	}

	audioFileManager.deleteAnyTempRecordedSamplesFromMemory();
	deluge::outcome::follow_up(deluge::base::notify::FollowUp::UiForNewSong);
	deluge::outcome::raise(deluge::base::notify::OutcomeKind::LoadEnded,
	                       deluge::outcome::document(deluge::base::notify::Document::Song));
}

} // namespace deluge::storage::load
