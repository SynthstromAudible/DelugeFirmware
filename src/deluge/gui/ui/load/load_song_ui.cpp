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

#include "gui/ui/load/load_song_ui.h"
#include "gui/ui/load/song_browser_seams.h"
#include "model/fx/chain_params.h"
#if DELUGE_STREAM_BENCH
#include "bench/stream_bench.h"
#endif
#include "board_config.h" // PLACE_SDRAM_BSS
#include "definitions_cxx.hpp"
#include "deluge_storage_resource.h" // deluge_resource_loader_has_lowest
#include "extern.h"
#include "gui/colour/colour.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/encoders.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "libdeluge/file_prefix.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/project_bridge/song_serialization.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/audio/load_trace.h"
#include "storage/byte_channel.h" // noteIoTier, for the inline preview read
#include "storage/file_item.h"
#include "storage/flash_storage.h"
#include "storage/song_preview.h"
#include "storage/storage_manager.h"
#include "util/boot.h"
#include "util/try.h"
#include <libdeluge/scheduler.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>
#include <string.h>

PLACE_SDRAM_BSS LoadSongUI loadSongUI{};

extern void songLoaded(Song* song);
extern void setUIForLoadedSong(Song* song);
extern void setupBlankSong();

using namespace deluge::gui;
namespace encoders = deluge::hid::encoders;

namespace {

/// @brief Where a collected song prefix lands on its way to the decoder.
///
/// File-scope rather than a local, and that is load-bearing rather than a size preference. While
/// `decodeSongPreview()` runs, the global `activeDeserializer` points at a reader whose cluster buffer
/// IS this array; the decode puts that global back before it returns, but the buffer must outlive
/// every read through it, and nothing about a 4 KiB automatic in a UI callback would make that
/// clearer. One is enough by construction: there is exactly one LoadSongUI and `previewLoad_` is
/// single-flight, so a second collect can never be in progress alongside the first.
///
/// PLACE_SDRAM_BSS because 4 KiB of on-chip RAM is far too dear for a buffer touched once per preview
/// and never by the audio path -- and because the reader that reads THROUGH it (smJsonBufferDeserializer
/// / smBufferDeserializer, storage_manager.cpp) already lives there, so this merely stops the two
/// halves of one decode straddling two memories. A plain byte array needs no zeroing, so unlike the
/// std::optionals next to it this does not lean on the boot's .sdram_bss zeroing (boot_mem.rs).
// Sized by the CHANNEL's capacity, not by kSongPreviewWindow, even though only kSongPreviewWindow
// bytes of it are ever requested. deluge_file_prefix_collect() requires out_cap >=
// DELUGE_FILE_PREFIX_CAPACITY whatever the caller asked for: a shorter buffer is a caller bug that
// trips a debug_assert in a dev build and silently yields blank artwork in release, rather than
// serving truncated bytes. The two constants were equal until the DX7 cartridge became a second
// consumer and the slot grew to suit it, so spelling the buffer with the window would now under-size
// it by half and lose every song's artwork on a release build.
PLACE_SDRAM_BSS std::array<uint8_t, DELUGE_FILE_PREFIX_CAPACITY> songPreviewPrefix;

// Spelled through the object rather than repeating the macro, so re-sizing the array above is what
// these check -- not a second copy of the same literal agreeing with itself.
using SongPreviewPrefixBuffer = decltype(songPreviewPrefix);
static_assert(std::tuple_size_v<SongPreviewPrefixBuffer> >= DELUGE_FILE_PREFIX_CAPACITY,
              "the preview buffer must be able to take the largest prefix the channel can hold");
static_assert(deluge::storage::kSongPreviewWindow <= std::tuple_size_v<SongPreviewPrefixBuffer>,
              "the preview cannot request more than its own buffer holds");

/// @brief Whether a song path names a JSON document.
///
/// A buffer has no filename for the reader to infer the format from, so the caller has to say.
/// Delegates rather than restating the rule: two copies of "what counts as JSON" is exactly the pair
/// that drifts, and getting it wrong routes an XML song to the JSON parser, where the failure reads
/// as a corrupt file.
bool isJsonSongPath(const std::string& path) {
	return StorageManager::documentIsJson(path.c_str());
}

} // namespace

LoadSongUI::LoadSongUI() {
	qwertyAlwaysVisible = false;
	filePrefix = "SONG";
	title = "Load song";
	qwertyCurrentlyDrawnOnscreen = false;
}

bool LoadSongUI::opened() {

	// Nothing carried over from a previous visit: a preview still being read when the browser closed
	// names a song in whatever folder was open then, and graphicsRoutine() starts running again the
	// moment this UI is current -- before folderContentsReady() has picked the entry for THIS visit.
	cancelPreview();

	qwertyAlwaysVisible = false;
	qwertyCurrentlyDrawnOnscreen = false;

	favouritesManager.setCategory("SONG");
	favouritesChanged();
	// The folder's arrival hides the keyboard; the listing that does it here starts on a later pass, and a favourites
	// bank landing before it would draw its row over the scroll-out and take over the scroll's timer.
	qwertyVisible = false;
	outputTypeToLoad = OutputType::NONE;
	currentDir = currentSong->project.metadata.dir_path;

	Error error = beginSlotSession(false, true);
	if (error != Error::NONE) {
		display->displayError(error);
		// Oh no, we're unable to read a file representing the first song. Get out quick!
		currentUIMode = UI_MODE_NONE;
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		renderingNeededRegardlessOfUI(); // Otherwise we may have left the scrolling-in animation partially done
		return false;                    // Exit UI instantly
	}

	currentUIMode = UI_MODE_VERTICAL_SCROLL;
	PadLEDs::vertical::setupScroll(1, true);
	scrollingIntoSlot = false;
	songLoader.deletedPartsOfOldSong = false;
	timerCallback(); // Start scrolling animation out of the View

	PadLEDs::clearTickSquares();

	std::string searchFilename;
	searchFilename = currentSong->project.metadata.name;

	if (!searchFilename.empty()) {
		searchFilename.append(currentSong->project.metadata.file_extension);
	}

	// The listing happens async: dispatch it and return optimistically. Failure goes through the
	// base Browser::onListingFailed() (displayError + close()) once the listing completes.
	beginListingOrRetryLater(
	    {.action = ListingAction::Open, .direction = 0, .filenameToStartAt = searchFilename, .defaultDir = "SONGS"});

	return true;
}

void LoadSongUI::onBrowserOpened() {
	focusRegained();

	PadLEDs::vertical::setupScroll(1, false);
	scrollingIntoSlot = true;

	if (currentUIMode != UI_MODE_VERTICAL_SCROLL) {
		currentUIMode = UI_MODE_VERTICAL_SCROLL; // Have to reset this again - it might have finished the first bit
		                                         // of the scroll
		timerCallback();
	}

	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);

	indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, false);
	indicator_leds::setLedState(IndicatorLED::CLIP_VIEW, false);
	indicator_leds::setLedState(IndicatorLED::SESSION_VIEW, false);
	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);

	if (ALPHA_OR_BETA_VERSION && currentUIMode == UI_MODE_WAITING_FOR_NEXT_FILE_TO_LOAD) {
		FREEZE_WITH_ERROR("E188");
	}
}

void LoadSongUI::folderContentsReady(int32_t entryDirection) {

	// Return deliberately ignored: the opening scroll-in holds until the preview lands (timerCallback()), and outside
	// a scroll finishPreviewRender() shows it once it does.
	(void)drawSongPreview(currentUIMode == UI_MODE_VERTICAL_SCROLL);

	PadLEDs::sendOutMainPadColours();
	PadLEDs::sendOutSidebarColours();
}

namespace {} // namespace

void LoadSongUI::enterKeyPress() {

	FileItem* currentFileItem = getCurrentFileItem();

	// If it's a directory...
	if (currentFileItem && currentFileItem->isFolder) {
		// The song this was hovering is not in the folder we are entering, and nothing asks for a
		// replacement until the listing completes -- so without this, a preview landing in between
		// paints the departed folder's song over the new one's first entry. Same shape as Back.
		cancelPreview();
		// goIntoFolder() begins a listing that graphicsRoutine() runs over later ticks; failure is handled by
		// the base Browser::onListingFailed() (displayError + exitAction) once the listing completes.
		goIntoFolder(currentFileItem->filename.c_str());
	}

	else {
		// Start the load and return: the loader advances it from the run loop, and it parks at each point it has
		// to wait, so this handler never blocks. The post-load settings write travels with it as the completion.
		// The pads now belong to the load, so an artwork read still outstanding must not paint over them. The
		// folder is the one the item was LISTED from, not where the browser happens to point now.
		cancelPreview();
		songLoader.beginLoad(listing.dir() + "/" + currentFileItem->getFilenameWithExtension(), recordLastOpened);
	}
}

ActionResult LoadSongUI::buttonAction(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;

	if (listingInProgress_) {
		// BACK still cancels a load that is staging; the listing carries on either way.
		if (b == BACK && on && !currentUIMode) {
			(void)songLoader.cancelLoad();
		}
		return ActionResult::DEALT_WITH;
	}

	// Load button or select encoder press. Unlike most (all?) other children of Browser, we override this and don't
	// just call mainButtonAction(), because unlike all the others, we need to action the load immediately on down-press
	// rather than waiting for press-release, because of that special action where you hold the button down until you
	// want to "launch" the new song.
	if ((b == LOAD) || (b == SELECT_ENC)) {
		if (on) {
			if (!currentUIMode) {
				enterKeyPress();
			}
		}
		else {
			(void)songLoader.loadButtonAction(b, on);
		}
	}
	else if (b == KEYBOARD && on) {
		qwertyAlwaysVisible = !qwertyAlwaysVisible;
		indicator_leds::setLedState(IndicatorLED::KEYBOARD, qwertyAlwaysVisible);
		qwertyVisible = qwertyAlwaysVisible;
		if (qwertyVisible) {
			drawKeys();
			qwertyCurrentlyDrawnOnscreen = true;
		}
	}
	else {
		return LoadUI::buttonAction(b, on);
	}

	return ActionResult::DEALT_WITH;
}

ActionResult LoadSongUI::timerCallback() {
	// Progress vertical scrolling
	if (currentUIMode == UI_MODE_VERTICAL_SCROLL) {
		// The scroll-in that opens the browser brings imageStore in a row per step, and the preview that fills it is
		// read asynchronously, after the listing has started the scroll. Until it lands, hold: a row taken now would be
		// shown blank for good, since nothing redraws a row the scroll has passed.
		if (scrollingIntoSlot && PadLEDs::vertical::scrollDirection > 0 && !PadLEDs::vertical::scrollingToNothing
		    && previewLoad_.pending()) {
			uiTimerManager.setTimer(TimerName::UI_SPECIFIC, UI_MS_PER_REFRESH_SCROLLING * 4);
			return ActionResult::DEALT_WITH;
		}
		PadLEDs::vertical::renderScroll();

		// If we've finished scrolling...
		if (PadLEDs::vertical::squaresScrolled >= kDisplayHeight) {
			// If exiting this UI...
			if (PadLEDs::vertical::scrollDirection == -1) {
				exitThisUI(); // Ideally I don't think this should be allowed to be happen while in the card
				              // routine, which we're in right now...
			}

			// Or if just coming into this UI...
			else {
				// If we've finished scrolling right into the first song preview...
				if (scrollingIntoSlot) {
					currentUIMode = UI_MODE_NONE;
				}

				// Or if we've scrolled half way in...
				else {
					currentUIMode = UI_MODE_WAITING_FOR_NEXT_FILE_TO_LOAD;
					goto getOut;
				}
			}
		}
		else {
			// *2 caused glitches occasionally
			uiTimerManager.setTimer(TimerName::UI_SPECIFIC, UI_MS_PER_REFRESH_SCROLLING * 4);
		}
getOut: {}
		return ActionResult::DEALT_WITH;
	}

	else {
		return LoadUI::timerCallback();
	}
}

void LoadSongUI::scrollFinished() {
	// If we were scrolling out of one song and we got here, we just need to sit back and wait for the next song to
	// load
	if (!scrollingIntoSlot) {
		currentUIMode = UI_MODE_WAITING_FOR_NEXT_FILE_TO_LOAD;
	}

	// Or, if we've finished scrolling into a new song
	else {
		currentUIMode = UI_MODE_NONE;
	}
}

void LoadSongUI::exitActionWithError() {
	display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_SD_CARD_ERROR));
	exitAction();
}

void LoadSongUI::exitThisUI() {
	currentUIMode = UI_MODE_NONE;
	close();
}

void LoadSongUI::currentFileChanged(int32_t movementDirection) {

	if (movementDirection && !qwertyAlwaysVisible) {
		qwertyVisible = false;
		qwertyCurrentlyDrawnOnscreen = false;

		// Start horizontal scrolling
		PadLEDs::horizontal::setupScroll(movementDirection, kDisplayWidth + kSideBarWidth, true,
		                                 kDisplayWidth + kSideBarWidth);
		for (int32_t i = 0; i < kDisplayHeight; i++) {
			PadLEDs::transitionTakingPlaceOnRow[i] = true;
		}
		currentUIMode = UI_MODE_HORIZONTAL_SCROLL;
		scrollingIntoSlot = false;
		PadLEDs::horizontal::renderScroll(); // The scrolling animation will begin while file is being found and
		                                     // loaded

		// The scroll-in reads imageStore, so it may only start once the preview has actually filled it.
		// After boot this render lands on a later tick, so starting the scroll here would copy two columns
		// (setupScroll ticks once itself, plus the explicit renderScroll) out of an unfilled store --
		// which is what left every entry's first two columns showing the previous song.
		if (drawSongPreview()) {
			beginPreviewScrollIn(movementDirection);
		}
		else {
			pendingScrollDirection_ = movementDirection;
		}
	}
}

void LoadSongUI::beginPreviewScrollIn(int32_t movementDirection) {
	currentUIMode = UI_MODE_HORIZONTAL_SCROLL;
	scrollingIntoSlot = true;

	PadLEDs::horizontal::setupScroll(movementDirection, kDisplayWidth + kSideBarWidth, false,
	                                 kDisplayWidth + kSideBarWidth);
	for (int32_t i = 0; i < kDisplayHeight; i++) {
		PadLEDs::transitionTakingPlaceOnRow[i] = true;
	}
	PadLEDs::horizontal::renderScroll();
}

void LoadSongUI::selectEncoderAction(int8_t offset) {

	if (currentUIMode == UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED) {
		songLoader.armedSelectEncoderAction(offset);
	}

	else {

		if (currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_HORIZONTAL_SCROLL) {

			LoadUI::selectEncoderAction(offset);
			/*
goAgain:
			qwertyVisible = false;

			// Start horizontal scrolling
			PadLEDs::setupScroll(offset, kDisplayWidth + kSideBarWidth, true, kDisplayWidth + kSideBarWidth);
			for (int32_t i = 0; i < kDisplayHeight; i++) PadLEDs::transitionTakingPlaceOnRow[i] = true;
			currentUIMode = UI_MODE_HORIZONTAL_SCROLL;
			scrollingIntoSlot = false;
			PadLEDs::renderScroll(); // The scrolling animation will begin while file is being found and loaded

			int32_t result = findNextFile(offset);
			if (result) {
			    exitActionWithError();
			    return;
			}

			displayText(false);

			// If user turned knob while finding file, get out so the new action can be done
			if (encoders::select.pending()) {
			    currentUIMode = UI_MODE_HORIZONTAL_SCROLL; // It might have been set to waitingForNextFileToLoad
			    offset = encoders::select.take();
			    goto goAgain;
			}

			drawSongPreview(); // Scrolling continues as the file is read by this function
			currentUIMode = UI_MODE_HORIZONTAL_SCROLL;
			scrollingIntoSlot = true;

			// Set up another horizontal scroll
			PadLEDs::setupScroll(offset, kDisplayWidth + kSideBarWidth, false, kDisplayWidth + kSideBarWidth);
			for (int32_t i = 0; i < kDisplayHeight; i++) PadLEDs::transitionTakingPlaceOnRow[i] = true;
			PadLEDs::renderScroll();
			*/
		}
	}
}

ActionResult LoadSongUI::verticalEncoderAction(int32_t offset) {
	if (!currentUIMode && !Buttons::isButtonPressed(deluge::hid::button::Y_ENC) && !Buttons::isShiftButtonPressed()
	    && offset < 0) {
		exitAction(); // Exit if your scroll down
	}
	if (Buttons::isShiftButtonPressed()) {
		return LoadUI::verticalEncoderAction(offset);
	}
	return ActionResult::DEALT_WITH;
}

void LoadSongUI::exitAction() {

	// If parts of the old song have been deleted, sorry, there's no way we can exit without loading a new song
	if (songLoader.deletedPartsOfOldSong) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_UNLOADED_PARTS));
		return;
	}

	// We are leaving. Cancelled only past the refusal above, since that path stays in the browser with
	// the same entry selected and the preview it is waiting for is still the one it wants. From here
	// the scroll-out overwrites imageStore immediately, and no replacement preview is asked for, so a
	// result landing afterwards would paint the departing song over the view being scrolled back in.
	cancelPreview();

	currentUIMode = UI_MODE_VERTICAL_SCROLL;
	PadLEDs::vertical::setupScroll(-1, false);
	getRootUI()->renderMainPads(0xFFFFFFFF, PadLEDs::imageStore, PadLEDs::occupancyMaskStore);
	getRootUI()->renderSidebar(0xFFFFFFFF, PadLEDs::imageStore, PadLEDs::occupancyMaskStore);
	//((ViewScreen*)getRootUI())->renderToStore(0, true);
	timerCallback();
}

ActionResult LoadSongUI::backButtonAction() {
	// BACK while a load is in flight means that load, not the browser: dropped while it is still staging, and
	// otherwise ignored, since leaving the browser or relisting its folder under a load would pull the UI out from
	// under it.
	switch (songLoader.cancelLoad()) {
	case deluge::gui::CancelResult::Cancelled:
	case deluge::gui::CancelResult::Refused:
		return ActionResult::DEALT_WITH;
	case deluge::gui::CancelResult::Stale:
		break;
	}

	// Back either leaves the browser or goes up a directory. Either way the song this was hovering is
	// no longer the selection, and neither outcome asks for a replacement preview to supersede one
	// already being read -- the same shape as the folder branch in drawSongPreview(). Going up
	// re-selects through folderContentsReady(), which asks afresh.
	cancelPreview();

	return Browser::backButtonAction();
}

bool LoadSongUI::drawSongPreview(bool toStore) {
	FileItem* currentFileItem = getCurrentFileItem();

	// Nothing to preview. Whatever is being read is no longer what the user is on, and this branch
	// asks for no replacement to supersede it, so it has to be cancelled outright -- or it lands a
	// song's artwork over a folder. There is also nothing to wait for, so the image is blanked and
	// released to the caller's scroll right here.
	if (currentFileItem == nullptr || currentFileItem->isFolder) {
		// The direction parked for the preview being abandoned goes with it (cancelPreview clears it),
		// so it cannot fire later on top of the scroll the caller is about to start.
		cancelPreview();
		(void)beginPreviewRender(toStore);
		return true; // blank, but FILLED: a scroll may start from it now
	}

	dispatchPreview(PreviewTarget{listing.dir() + "/" + currentFileItem->getFilenameWithExtension(), toStore});
	return false; // imageStore is NOT filled yet -- the caller must not scroll from it
}

void LoadSongUI::dispatchPreview(const PreviewTarget& target) {
	if (!previewLoad_.request(target)) {
		return; // work is already out on an older target; it picks this one up on completion
	}
	drivePreview();
}

void LoadSongUI::drivePreview() {
	// A recorded preview stands for the device after boot, so it takes the deferred arm.
	if (!deluge::boot::finished() && deluge::gui::load::seams::song_browser_calls().preview == nullptr) {
		// Read the file inline. During boot -- which in the unit tests, with no Rust prefix channel linked, is
		// always -- nothing would ever answer a request. After boot this arm would hold the interaction tier for
		// the whole read
		// (the efatfs entry points do not yield), which is why it is noted as a tier violation, and why it is
		// unreachable there.
		for (;;) {
			const auto attempt = previewLoad_.attempt();
			deluge::storage::bytes::noteIoTier(deluge::storage::bytes::IoTier::Browser);
			renderPreviewFromFile(attempt.target);
			if (!previewLoad_.complete(attempt, /*deferred=*/false).has_value()) {
				return;
			}
		}
	}

	// The prefix channel never touches the card on this side, so the collect runs inline on whatever
	// tier called us -- nothing is dispatched. The loop is for latest-wins hand-off: complete() returns
	// a target only if a newer one queued while this one ran, and nothing reachable from a collect asks
	// for a preview, so in practice it runs once.
	for (;;) {
		// No is_current() guard: there is no gap here for a cancellation to land in. request() (or the
		// previous complete()) made this target current on the line above, and the collect runs to
		// completion before anything else can execute. (Slicer::drivePreview()'s matching inline arm keeps
		// the guard as an invariant restatement with the same unreachable false branch -- the same
		// judgement written from the other end.) What refuses a cancelled attempt is complete()'s
		// `deferred && is_current(a)`, below.
		const auto attempt = previewLoad_.attempt();
		const bool deferred = collectPreview(attempt);
		if (!previewLoad_.complete(attempt, deferred).has_value()) {
			return;
		}
	}
}

bool LoadSongUI::collectPreview(const deluge::storage::DeferredLoad<PreviewTarget>::Attempt& attempt) {
	if (auto seam = deluge::gui::load::seams::song_browser_calls().preview) {
		// A deferred read: pending on an attempt's first collect, then landing as a decode that drew nothing (blank
		// pads, or the answered error).
		static std::optional<std::pair<uint32_t, std::string>> seen;
		if (!seen.has_value() || seen->first != attempt.generation || seen->second != attempt.target.path) {
			seen.emplace(attempt.generation, attempt.target.path);
			return true;
		}
		seen.reset();
		const std::optional<Error> failed = seam(attempt.target.path);
		if (beginPreviewRender(attempt.target.toStore) != nullptr && failed.has_value()) {
			reportPreviewOutcome(deluge::storage::SongPreviewOutcome::Error, *failed);
		}
		finishPreviewRender(attempt.target.toStore);
		return false;
	}
	if (attempt.generation != previewWaitGeneration_ || attempt.target.path != previewWaitPath_) {
		// A different attempt: its wait starts from nothing.
		previewWaitGeneration_ = attempt.generation;
		previewWaitPath_ = attempt.target.path;
		previewWait_.reset();
	}

	uint32_t length = 0;
	const DelugeChannelStatus status =
	    deluge_file_prefix_collect(attempt.target.path.c_str(), songPreviewPrefix.data(),
	                               static_cast<uint32_t>(songPreviewPrefix.size()), &length);

	if (status == DELUGE_CHANNEL_PENDING || status == DELUGE_CHANNEL_UNKNOWN) {
		if (!previewWait_.tick()) {
			if (status == DELUGE_CHANNEL_UNKNOWN) {
				// "The caller should request it (again)" -- the documented meaning, and never a failure to
				// report. This is also where the FIRST request for a target is issued: drawSongPreview() names
				// a song the channel has not been told about, so its opening drive lands here.
				deluge_file_prefix_request(attempt.target.path.c_str(), deluge::storage::kSongPreviewWindow);
			}
			return true; // requested or being read: ask again next tick
		}
		// The channel has left this read unanswered for the whole bound. Give up as a read that could not reach the
		// card: blank, with the card error, and the scroll-in the cursor move owed released rather than left parked.
		// Nothing to clean up: the channel copied the path, and a late answer is displaced by the next publish. The
		// next visit to this song asks again.
		previewWait_.reset();
		PreviewImage imageStore = beginPreviewRender(attempt.target.toStore);
		if (imageStore != nullptr) {
			reportPreviewOutcome(deluge::storage::SongPreviewOutcome::Error, Error::SD_CARD);
		}
		finishPreviewRender(attempt.target.toStore);
		return false;
	}

	previewWait_.reset(); // answered: READY or FAILED
	PreviewImage imageStore = beginPreviewRender(attempt.target.toStore);

	if (status == DELUGE_CHANNEL_FAILED) {
		// The read did not happen: the file would not open, could not be sized, or the read failed.
		// Terminal, so this is NOT re-requested -- and reported, because the file backing reports the
		// same thing for the same song and the two must not disagree about whether the user hears
		// about it.
		//
		// Error::FILE_NOT_FOUND specifically, which is what the file backing's own open reports for
		// EVERY failed open (the staged opener maps busy and unreadable onto it too). The
		// channel does not say which failure it was; neither does the path this stands in for, so the
		// two arms conflate identically rather than differently.
		if (imageStore != nullptr) {
			reportPreviewOutcome(deluge::storage::SongPreviewOutcome::Error, Error::FILE_NOT_FOUND);
		}
		finishPreviewRender(attempt.target.toStore);
		return false;
	}

	// READY, the only status left, and the only one that writes the buffer.
	//
	// A length of 0 is not a failure: a failed read comes back as FAILED above, so zero bytes mean an
	// EMPTY FILE, which is not a song and which the decode below reports as Error -- exactly what the
	// file backing makes of the same file.
	if (imageStore != nullptr) {
		Error error = Error::NONE;
		const auto outcome =
		    deluge::storage::decodeSongPreview(std::span<uint8_t>{songPreviewPrefix.data(), length},
		                                       isJsonSongPath(attempt.target.path), imageStore, &error);
		reportPreviewOutcome(outcome, error);
	}
	finishPreviewRender(attempt.target.toStore);
	return false;
}

void LoadSongUI::renderPreviewFromFile(const PreviewTarget& target) {
	PreviewImage imageStore = beginPreviewRender(target.toStore);
	if (imageStore != nullptr) {
		// A blocking read that failed is a real failure about this file, not the storage tier declining
		// to answer -- worth showing.
		Error error = Error::NONE;
		const auto outcome = deluge::storage::decodeSongPreviewFromFile(target.path.c_str(), imageStore, &error);
		reportPreviewOutcome(outcome, error);
	}
	finishPreviewRender(target.toStore);
}

void LoadSongUI::reportPreviewOutcome(deluge::storage::SongPreviewOutcome outcome, Error error) {
	lastPreviewOutcome_ = outcome;
	lastPreviewError_ = (outcome == deluge::storage::SongPreviewOutcome::Error) ? error : Error::NONE;
	if (outcome == deluge::storage::SongPreviewOutcome::Error) {
		display->displayError(error);
	}
}

LoadSongUI::PreviewImage LoadSongUI::beginPreviewRender(bool toStore) {
	if (qwertyAlwaysVisible) {
		return nullptr; // the keyboard owns the pads, so nothing may be drawn over it
	}

	PreviewImage imageStore = toStore ? PadLEDs::imageStore : PadLEDs::image;
	memset(imageStore, 0, kDisplayHeight * (kDisplayWidth + kSideBarWidth) * sizeof(RGB));
	return imageStore;
}

void LoadSongUI::finishPreviewRender(bool toStore) {
	// imageStore is filled now, so a scroll-in owed by currentFileChanged can finally start. Consume the
	// direction before starting, so a scroll begun here cannot be started twice if the render re-runs.
	if (pendingScrollDirection_ != 0) {
		const int32_t direction = pendingScrollDirection_;
		pendingScrollDirection_ = 0;
		beginPreviewScrollIn(direction);
		return; // the scroll brings the preview in
	}
	if (qwertyAlwaysVisible) {
		return; // the keyboard owns the pads, and nothing was drawn
	}
	if (toStore) {
		if (currentUIMode == UI_MODE_VERTICAL_SCROLL || currentUIMode == UI_MODE_HORIZONTAL_SCROLL) {
			return; // the scroll in progress brings the preview in
		}
		// The preview landed after the scroll had taken its rows: show it as the scroll would have.
		memcpy(PadLEDs::image, PadLEDs::imageStore, sizeof(PadLEDs::image));
	}
	// Only this UI's own pads: a whole-UI repaint would draw the view underneath's sidebar over the browser.
	PadLEDs::sendOutMainPadColours();
	PadLEDs::sendOutSidebarColours();
}

void LoadSongUI::browserGraphicsRoutine() {
	// Re-ask for a preview whose bytes have not arrived.
	//
	// take_pending() takes the target OUT before dispatching, not after: the drive runs INLINE from
	// here (a collect touches no card), so it completes before dispatchPreview() returns and may arm a
	// SECOND deferral -- which clearing afterwards would wipe, leaving the preview to never finish.
	if (auto target = previewLoad_.take_pending(); target.has_value()) {
		dispatchPreview(*target);
	}
	// No UI::graphicsRoutine() tail: Browser::graphicsRoutine() makes that call, once, after this
	// returns. Repeating it here would run the base tick twice per frame.
}

void LoadSongUI::displayText(bool blinkImmediately) {

	LoadUI::displayText();

	if (qwertyVisible && !qwertyCurrentlyDrawnOnscreen) {
		FileItem* currentFileItem = getCurrentFileItem();

		drawKeys();
		qwertyCurrentlyDrawnOnscreen = true;
		PadLEDs::sendOutSidebarColours();
	}
}

ActionResult LoadSongUI::padAction(int32_t x, int32_t y, int32_t on) {
	// If QWERTY not visible yet, make it visible now
	if (!qwertyVisible) {
		if (on && !currentUIMode) {
			qwertyVisible = true;
			displayText(false); // This will also draw the QWERTY keys

			// Process first press only if its not a favourite row press to prevent blind keypresses
			if (y < favouriteRow) {
				return LoadUI::padAction(x, y, on);
			}
		}
	}

	// Only process the QWERTY keypress if Keyboard is visible to prevent blind keypresses
	else if (qwertyVisible) {
		return LoadUI::padAction(x, y, on);
	}
	return ActionResult::DEALT_WITH;
}
