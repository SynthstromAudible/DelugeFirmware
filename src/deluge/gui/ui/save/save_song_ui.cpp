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
#include "gui/ui/save/save_song_ui.h"
#include "definitions_cxx.hpp"
#include "gui/context_menu/overwrite_file.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/load/song_browser_seams.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "io/debug/log.h"
#include "io/file.hpp"
#include "libdeluge/file_bytes.h"
#include "libdeluge/file_io.h"
#include "model/project_bridge/song_serialization.h"
#include "model/sample/sample.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "runtime/app_loop.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/byte_channel.h"
#include "storage/existence_policy.h"
#include "storage/flash_storage.h"
#include "storage/readback_check.h"
#include "storage/storage_manager.h"
#include "storage/wave_table/wave_table.h"
#include "sync/sd_access.h"
#include "util/boot.h"
#include "util/functions.h"
#include "util/string.h"
#include "util/try.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

using namespace deluge;
using namespace gui;

PLACE_SDRAM_BSS SaveSongUI saveSongUI{};

SaveSongUI::SaveSongUI() {
	filePrefix = "SONG";
	title = "Save song";
}

bool SaveSongUI::opened() {
	outputTypeToLoad = OutputType::NONE;

	// Grab screenshot of song, for saving, before qwerty drawn
	memcpy(PadLEDs::imageStore, PadLEDs::image, sizeof(PadLEDs::image));

	bool success = SaveUI::opened(); // Clears enteredText
	if (!success) {                  // In this case, an error will have already displayed.
doReturnFalse:
		renderingNeededRegardlessOfUI(); // Because unlike many UIs we've already gone and drawn the QWERTY interface on
		                                 // the pads.
		return false;
	}

	Error error;

	std::string searchFilename;
	searchFilename = currentSong->project.metadata.name;
	if (!searchFilename.empty()) {
		searchFilename.append(currentSong->project.metadata.file_extension);
		error = Error::NONE;
		if (error != Error::NONE) {
			display->displayError(error);
			goto doReturnFalse;
		}
	}
	currentFolderIsEmpty = false;

	currentDir = currentSong->project.metadata.dir_path;

	// TODO: create folder if doesn't exist.

	// The listing (and the LED-blink tail in onBrowserOpened()) happens async: dispatch it and
	// return optimistically. Failure goes through the base Browser::onListingFailed()
	// (displayError + close()) once the listing completes.
	beginListingOrRetryLater(
	    {.action = ListingAction::Open, .direction = 0, .filenameToStartAt = searchFilename, .defaultDir = "SONGS"});

	return true;
}

void SaveSongUI::onBrowserOpened() {
	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);

	indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, false);
	indicator_leds::setLedState(IndicatorLED::CLIP_VIEW, false);
	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);

	indicator_leds::blinkLed(IndicatorLED::SESSION_VIEW);

	focusRegained();
	// do this after focus regained, otherwise the first scroll starts
	// from the beginning instead of showing the incremented number
	enteredTextEditPos = 0; // enteredText.getLength();
}

void SaveSongUI::focusRegained() {
	collectingSamples = false;
	return SaveUI::focusRegained();
}

bool SaveSongUI::beginUnstagedSave(const deluge::storage::SaveRequest& request) {
	if (currentSong->hasAnyPendingNextOverdubs()) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_OVERDUBS_PENDING));
		return false;
	}
	songSaver.beginSave(request, &SaveSongUI::songSaveEvent);
	return true;
}

void SaveSongUI::songSaveEvent(SongSaveEvent event, const deluge::storage::SaveRequest& request) {
	switch (event) {
	case SongSaveEvent::Refused:
		saveSongUI.endUnstagedDispatch(request, false);
		return;
	case SongSaveEvent::Exists:
		context_menu::overwriteFile.currentSaveUI = &saveSongUI;
		if (!context_menu::overwriteFile.setupAndCheckAvailability()) { // Always available.
			display->removeLoadingAnimation();
			display->displayError(Error::UNSPECIFIED);
			saveSongUI.endUnstagedDispatch(request, false);
			return;
		}
		display->removeWorkingAnimation();
		openUI(&context_menu::overwriteFile);
		saveSongUI.endUnstagedDispatch(request, true);
		return;
	case SongSaveEvent::Writing:
		saveSongUI.endUnstagedDispatch(request, true);
		return;
	case SongSaveEvent::Saved:
		saveSongUI.close();
		return;
	case SongSaveEvent::Failed:
		return;
	}
}

std::string SaveSongUI::getSaveFilePath() {
	std::string path = currentDir;
	path.append("/");
	path.append(enteredText);
	path.append(deluge::storage::extensionOf(deluge::storage::kSongSaveFormat));
	return path;
}
