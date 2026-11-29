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

#include "gui/context_menu/clear_song.h"
#include "gui/l10n/l10n.h"
#include "gui/views/view.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/fx/chain_params.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "storage/audio/audio_file_manager.h"

extern void setUIForLoadedSong(Song* song);
extern bool deleteOldSongBeforeLoadingNew();
namespace deluge::gui::context_menu {
PLACE_SDRAM_BSS ClearSong clearSong{};

namespace {
/// "Create New Song": ends playback, tears down the old song, builds a blank one and puts the UI back on it.
///
/// Reads no card. `ensureAtLeastOneSessionClip()` builds the clip on the built-in default synth, with
/// `InstrumentLoad` acquiring the preset afterwards on the interaction tier; that leaves a song holding one
/// unsampled synth and nothing for a `loadAllSamples()` call to do, so none is made. This runs where its caller
/// stands, and the whole operation is over when it returns.
///
/// It takes every UI down (`nullifyUIs()`) before the old song goes, and puts the new song's root UI up at the end.
/// In between, getCurrentUI() reports the empty stack's inert UI, so nothing that runs then reaches this menu or a view
/// of the song being freed.
void runAccept() {
	if (playbackHandler.playbackState
	    && (playbackHandler.isInternalClockActive() || currentPlaybackMode == &arrangement)) {

		playbackHandler.endPlayback();
	}

	actionLogger.deleteAllLogs();
	playbackHandler.dropHeldNextSong();

	nullifyUIs();
	// Stopped, the old song goes first and an empty stand-in is current until the swap. With the clock running, or
	// with no memory for the stand-in, the old song stays until the swap.
	if (playbackHandler.isEitherClockActive() || !deleteOldSongBeforeLoadingNew()) {
		AudioEngine::songSwapAboutToHappen();
	}

	void* songMemory = deluge::memory::alloc_fast(sizeof(Song));
	if (songMemory == nullptr) {
		// The old Song may already be gone (deleteOldSongBeforeLoadingNew), its empty stand-in current, and the UIs are
		// nullified, so unlike most freezes there's nothing to resume into. Hang after the freeze screen, as
		// ensureAtLeastOneSessionClip() does
		FREEZE_WITH_ERROR("E458");
		while (1) {}
	}
	preLoadedSong = new (songMemory) Song();
	preLoadedSong->paramManager.setupUnpatched(); // TODO: error checking
	deluge::model::initGlobalParams(&preLoadedSong->paramManager);
	preLoadedSong->setupDefault();

	Song* toDelete = currentSong;

	preLoadedSong->ensureAtLeastOneSessionClip();               // The built-in default synth; reads no card
	(void)deluge::modulation::publishSongLanes(*preLoadedSong); // the swap below hands it to the render

	playbackHandler.doSongSwap(playbackHandler.isEitherClockActive());
	// The old song if it stayed for the swap; stopped, the stand-in deleteOldSongBeforeLoadingNew() left current in its
	// place. Handed to the render, which lets go of it before it is freed.
	if (toDelete) {
		AudioEngine::retire(toDelete);
		// Wait until it is freed: the call below destroys temp-recorded Samples the old song's audio clips still hold.
		AudioEngine::awaitRetired();
	}

	audioFileManager.deleteAnyTempRecordedSamplesFromMemory();

	setUIForLoadedSong(currentSong);
	currentUIMode = UI_MODE_NONE;

	display->removeWorkingAnimation();
}
} // namespace

char const* ClearSong::getTitle() {
	using enum l10n::String;
	return l10n::get(STRING_FOR_CLEAR_SONG_QMARK);
}

std::span<char const*> ClearSong::getOptions() {
	using enum l10n::String;
	static char const* options[] = {l10n::get(STRING_FOR_OK)};
	return {options, 1};
}

void ClearSong::focusRegained() {
	ContextMenu::focusRegained();

	// TODO: Switch a bunch of LEDs off (?)

	indicator_leds::setLedState(IndicatorLED::SAVE, false);
	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);

	indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, false);
	indicator_leds::setLedState(IndicatorLED::CLIP_VIEW, false);
	indicator_leds::setLedState(IndicatorLED::SESSION_VIEW, false);
	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);

	indicator_leds::blinkLed(IndicatorLED::LOAD);
	indicator_leds::blinkLed(IndicatorLED::BACK);
}

bool ClearSong::acceptCurrentOption() {
	// Always true (never trigger ContextMenu::buttonAction()'s synchronous close()): runAccept() does the whole
	// sequence itself, including the UI teardown, and there is no failure branch to report -- this doesn't read
	// ensureAtLeastOneSessionClip()'s bool either.
	//
	// The gate closes around the call: nothing that checks the UI mode may start a gesture on either song while
	// runAccept() replaces one with the other.
	currentUIMode = UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES;
	runAccept();
	currentUIMode = UI_MODE_NONE;
	return true;
}
} // namespace deluge::gui::context_menu
