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
/// @brief Host-only C ABI for the song-preview gate: read every fixture song's artwork through the
///        REAL song preview port (`deluge::gui::shell_host::song_preview()`) over the prefix channel,
///        and hold each song's pads and error to the same file decoded synchronously, inline.
///
/// The channel has no switch, so there is one build and one run: the reference that a second,
/// file-backed build would otherwise provide is decoded in-process instead (`SP-REFERENCE`, beside
/// each `SP-CASE`). `./dbt test song-preview-ab` runs it; `tests/integration/checks/song_preview_ab.py` checks it.
///
/// ## What is compared, and why pixels alone are not enough
///
/// Each `SP-CASE` line carries a CRC of the pads the port answered AND whether it answered pads or
/// an error, plus the `Error` it put on screen. The answer is not decoration: an unreadable song, a
/// song with no artwork, and a preview that falls past the read window all draw an IDENTICAL blank
/// screen, so a gate that compared only images would pass while one backing shows the user an error
/// popup and the other shows nothing at all. The reference's `SongPreviewOutcome` is finer than the
/// port's answer -- no artwork and a preview past the window both answer dark pads -- so each case
/// holds the port to the answer its reference outcome implies.
///
/// ## The re-ask is under test, not simulated
///
/// Every case calls the port's `request()` ONCE -- what a cursor move onto a song asks -- and from
/// then on drives only its `take()`, which the browser calls on each render, with no further input
/// of any kind. Nothing here runs a retry loop of its own. If the port ever stops re-asking for a
/// preview whose bytes have not arrived, the async leg simply never lands and every one of its cases
/// fails.
///
/// ## Deferrals are asserted PER CASE
///
/// A run-wide deferral total is satisfied by one deferral anywhere, which would leave the async
/// path inert for every other song while the gate stayed green. Each case carries its own count and
/// each is required to be non-zero on the async leg.
///
/// @note Runs as a STEP MACHINE rather than one blocking call, because that is what the async
///       backing requires: a preview whose prefix has not arrived is answered on a later tick, and
///       the caller must return to its own loop for the Embassy reader task to be polled at all.
///
/// @note `DELUGE_HOST`-only, compiled into `deluge_app` (the harness directory is globbed into the
///       app's sources), so the Embassy host binary, which links `deluge_app`, can reach it. Inert unless called.

#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "support/sound_fixtures.h"

#include "definitions_cxx.hpp"
#include "gui/context_menu/clip_settings/new_clip_type.h" // the picker's chosen type, set by the grid ENTER probe
#include "gui/ui/browser/browser.h"                       // the Browser the listing stages drive
#include "gui/ui/browser/dx_cartridge_bank.h"             // dxCartridgeBank, the bank the DX stage reads back
#include "gui/ui/browser/dx_cartridge_read.h"             // dxCartridgeRead, the read the DX stage waits on
#include "gui/ui/load/preset_acquirer.h"                  // the acquire stage's inert counter
#include "gui/ui/shell_host/shell_host.h"                 // song_preview(), the port every preview case reads through
#include "gui/ui/shell_host_ui.h"                         // shellHostUI, the menu the DX stage drives
#include "gui/ui/ui.h"                                    // currentUIMode, UI_MODE_NONE -- View's gestures gate on it
#include "gui/views/arranger_view.h"    // beginNewInstrumentAcquisition(), the acquire stage's REAL gesture entry point
#include "gui/views/session_view.h"     // the `sessionView` global driving SessionView's three gestures
#include "gui/views/view.h"             // the `view` global driving View's two acquisition gestures
#include "hid/button.h"                 // the SYNTH/CV buttons the Grid output-type gesture is pressed with
#include "hid/led/pad_leds.h"           // the image both backings render into
#include "hid/matrix/matrix_driver.h"   // padStates, which the audition-pad completion asks about
#include "io/file.hpp"                  // the card swap's unlink + rename
#include "libdeluge/file_directory.h"   // deluge_file_directory_set_latency_ms
#include "libdeluge/file_prefix.h"      // deluge_file_prefix_set_latency_ms
#include "model/clip/instrument_clip.h" // the boot song's session clip, driven by the View gestures
#include "model/model_stack.h"          // setupModelStackWithTimelineCounter
#include "model/output.h"               // Output::name, read by the acquire stage
#include "model/song/song.h"            // currentSong, getNonAudioInstrumentToSwitchTo
#include "modulation/params/param_manager.h"   // ParamManagerForTimeline, for the preset fixture writer
#include "processing/sound/sound_instrument.h" // setupAsBlankSynth(), for the preset fixture writer
#include "processing/sound/source_resources.h" // the DX7 oscillator the stage gives the clip
#include "runtime/app_loop.h"                  // nowUs, the stall bounds' clock
#include "scenarios/guest_drive.h"             // the guest's tick, input and what it has on top
#include "storage/DX7Cartridge.h"              // the bank's layout and checksum
#include "storage/audio/audio_file_manager.h"
#include "storage/byte_channel.h"
#include "storage/file_item.h"
#include "storage/song_preview.h"
#include "storage/storage_manager.h"
#include "ui/scenes/menu/menu_scene.h"  // the cartridge page the read lands on
#include "ui/scenes/menu/nodes/nodes.h" // nodes::dx_cartridge
#include "ui/scenes/registry.h"         // menu_scene()
#include "util/functions.h"             // getInstrumentFolder, to pin kAcqDir against drift
#include "util/menu_entry.h"            // openMenu, the DX stage's door to the menu
#include "util/string.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The GUI headers above reach `third_party/printf/printf.h`, which soft-aliases `printf` to the embedded
// `printf_`. That implementation emits through `putchar_`, which the Rust BSP builds do not define --
// this harness links the Rust BSP and has no provider, so the alias turns every line this file
// writes into an undefined symbol at link time. Every one of those lines IS the gate's output.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(song_preview_ab);

using deluge::storage::SongPreviewOutcome;

/// Drives the song browser's preview read: `deluge::gui::shell_host::song_preview()`, the port the load browser asks
/// for each song's pads through.
///
/// Everything below goes through `request()` and `take()` -- the two calls the browser itself makes -- and nothing here
/// retries a read of its own: `take()` is what re-asks the channel, so a port that stopped re-asking would leave every
/// async case unanswered.
class SongPreviewAbProbe {
public:
	/// What the port answered. No artwork and a preview past the read window both answer dark pads, so this is the
	/// finest outcome the browser is told.
	enum class Seen : uint8_t { Pads, Error };

	/// Name the song a case previews, as a cursor move onto it does. Rebuilt per case, so a case cannot inherit the one
	/// before it.
	static void select(const char* dir, const char* filename) { path_ = std::string{dir} + "/" + filename; }

	/// The ONE user-driven action of a case: the preview of the selected song is asked for. Nothing after this asks
	/// again.
	static void draw() {
		asked_ = true;
		answered_ = false;
		deluge::gui::shell_host::song_preview().request(path_);
	}

	/// The per-tick surface, and the only thing driven once a case has started: the browser's `take()`. Its answer is
	/// written into `PadLEDs::imageStore`, which nothing else in a headless run writes, so the case fingerprints the
	/// pads the port answered -- dark for an error, as the browser draws one.
	static void tick() {
		if (!asked_ || answered_) {
			return;
		}
		const auto answer = deluge::gui::shell_host::song_preview().take();
		if (!answer.has_value()) {
			return;
		}
		answered_ = true;
		store(*answer);
	}

	/// Whether the preview asked for has not been answered yet.
	static bool pending() { return asked_ && !answered_; }

	/// Whether a later `take()` answers anything for a read already answered. Spends that take.
	static bool answersAgain() { return deluge::gui::shell_host::song_preview().take().has_value(); }

	/// What the last answer was. The half of the comparison no image can carry.
	/// @{
	static Seen seen() { return seen_; }
	static Error error() { return error_; }
	/// @}

	/// The answer the port must give for a song whose reference decode reported @p outcome.
	static Seen seenOf(SongPreviewOutcome outcome) {
		return outcome == SongPreviewOutcome::Error ? Seen::Error : Seen::Pads;
	}
	static const char* seenName(Seen seen) { return seen == Seen::Error ? "error" : "pads"; }

private:
	static void store(const std::expected<deluge::ui::scenes::bind::PreviewPads, int16_t>& answer) {
		if (!answer.has_value()) {
			seen_ = Seen::Error;
			error_ = static_cast<Error>(answer.error());
			for (int32_t y = 0; y < kDisplayHeight; y++) {
				for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
					PadLEDs::imageStore[y][x] = RGB{};
				}
			}
			return;
		}
		seen_ = Seen::Pads;
		error_ = Error::NONE;
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
				const auto& pad = (*answer)[y][x];
				PadLEDs::imageStore[y][x] = RGB{.r = pad.r, .g = pad.g, .b = pad.b};
			}
		}
	}

	static inline std::string path_;
	static inline bool asked_{};
	static inline bool answered_{};
	static inline Seen seen_{Seen::Pads};
	static inline Error error_{Error::NONE};
};

/// A legacy browser on songs, for the listing stages: the `Browser` whose listings, typing prediction, by-path opens
/// and reloads they drive, opened on the current song's folder as the song browsers open. It draws no preview -- the
/// preview cases read the port above.
class ListingLoadBrowser final : public Browser {
public:
	ListingLoadBrowser() {
		qwertyAlwaysVisible = false;
		filePrefix = "SONG";
		title = "Load song";
	}
	bool opened() override {
		qwertyAlwaysVisible = false;
		outputTypeToLoad = OutputType::NONE;
		currentDir = currentSong->project.metadata.dir_path;
		if (!Browser::opened()) {
			display->displayError(Error::UNSPECIFIED);
			return false;
		}
		std::string searchFilename = currentSong->project.metadata.name;
		if (!searchFilename.empty()) {
			searchFilename.append(currentSong->project.metadata.file_extension);
		}
		beginListingOrRetryLater({.action = ListingAction::Open,
		                          .direction = 0,
		                          .filenameToStartAt = searchFilename,
		                          .defaultDir = "SONGS"});
		return true;
	}
	UIType getUIType() override { return UIType::LOAD_SONG; }
	std::string getCurrentFilePath() override { return currentDir + "/" + enteredText + ".XML"; }

protected:
	void enterKeyPress() override {}
};

/// A legacy browser on songs that offers a brand-new name, for the new-name stages: without
/// `mayDefaultToBrandNewNameOnEntry` a listing never reaches `pickBrandNewName` at all.
class ListingSaveBrowser final : public Browser {
public:
	ListingSaveBrowser() {
		filePrefix = "SONG";
		title = "Save song";
		mayDefaultToBrandNewNameOnEntry = true;
	}
	UIType getUIType() override { return UIType::SAVE_SONG; }
	std::string getCurrentFilePath() override { return currentDir + "/" + enteredText + ".XML"; }

protected:
	void enterKeyPress() override {}
};

namespace {
ListingLoadBrowser g_loadBrowser;
ListingSaveBrowser g_saveBrowser;
} // namespace

/// Reaches Browser's listing internals. Declared a friend by `Browser`; defined here because this
/// is the only gate that drives them.
class BrowserListingAbProbe {
public:
	/// Start a listing of `dir`, exactly as opening a browser on it does.
	///
	/// `filenameToStartAt` must be mid-folder AND absent, and both halves were found by running it:
	///
	/// - With no search string at all, the cull deletes from the RIGHT of the window, so
	///   numFileItemsDeletedAtStart stays 0 and arrivedInNewFolder's re-read never fires. opens=1.
	/// - With a search string that matches EXACTLY, arrivedInNewFolder jumps straight to
	///   setEnteredTextAndUseFoundFile and never reaches the re-read either. Also opens=1.
	///
	/// Only a name that sorts into the middle of the folder and is not there takes `noExactFileFound`
	/// with entries culled from the start, which is the condition the second open exists for.
	static void beginOpenListing(const char* dir, const char* filenameToStartAt, const char* defaultDir = "") {
		Browser::currentDir = dir;
		Browser::enteredText.clear();
		// What Browser::opened() sets, which this path skips by calling beginListing() directly. Without this
		// explicit set, a cold boot leaves allowedFileExtensions at its initial nullptr (the boot's preset walk
		// restores the filter rather than leaving XML set behind it), and the extension match would
		// dereference it.
		Browser::allowedFileExtensions = allowedFileExtensionsXML;
		(void)g_loadBrowser.beginListing({.action = Browser::ListingAction::Open,
		                                  .direction = 0,
		                                  .filenameToStartAt = filenameToStartAt,
		                                  .defaultDir = defaultDir,
		                                  .folderOrPath = ""});
	}
	/// Start the SAVE browser's listing of `dir`, to be driven by @ref tickSave.
	///
	/// The save browser, not the load browser: only it sets `mayDefaultToBrandNewNameOnEntry`, and without it a listing
	/// never reaches `pickBrandNewName` at all.
	///
	/// `filenameToStartAt` is the song being saved over, as the save browser opens on the current song's name; empty
	/// for a song that has none.
	static void beginSaveListing(const char* dir, const char* filenameToStartAt = "") {
		Browser::currentDir = dir;
		Browser::allowedFileExtensions = allowedFileExtensionsXML; // what opened() sets; see beginOpenListing
		Browser::enteredText.clear();                              // the pickBrandNewName precondition
		(void)g_saveBrowser.beginListing({.action = Browser::ListingAction::Open,
		                                  .direction = 0,
		                                  .filenameToStartAt = filenameToStartAt,
		                                  .defaultDir = "",
		                                  .folderOrPath = ""});
	}
	static void tick() { g_loadBrowser.graphicsRoutine(); }
	static void tickSave() { g_saveBrowser.graphicsRoutine(); }
	static bool inProgress() { return Browser::isListingInProgress(); }
	/// Whether the finished listing matched its search string EXACTLY. For a ByPath listing this IS
	/// the existence answer: whether the named file is actually there.
	static bool foundExactMatch() { return Browser::listing_.foundExactMatch; }

	/// Start the REAL predictExtendedText on `dir`, typed as far as `prefix`, to be finished by @ref tick. Never a
	/// restatement of its loop: a probe that reimplemented it would pass against a browser that never re-asks.
	///
	/// It searches whatever list the browser already holds, as a keystroke does.
	static void beginPrediction(const char* dir, const char* prefix, std::optional<int32_t> undoPos) {
		Browser::currentDir = dir;
		Browser::enteredText = prefix;
		Browser::enteredTextEditPos = static_cast<int32_t>(strlen(prefix));
		(void)g_loadBrowser.predictExtendedText(undoPos);
	}
	/// Whether a prediction is still running. One that suspended stays active until the tick finishes it.
	static bool predicting() { return Browser::prediction_.active; }
	/// enteredTextEditPos afterwards -- what the retraction cases assert on.
	static int32_t editPos() { return Browser::enteredTextEditPos; }

	/// How many times the listing that just finished suspended.
	static int32_t deferrals() { return Browser::listing_.deferrals; }
	/// `Browser::fileIndexSelected` is protected; the snapshot needs it, and it is half of what
	/// "the listing finished the same way" means.
	static int32_t selectedIndex() { return Browser::fileIndexSelected; }
	/// Drives ArrangerView's REAL new-instrument pad gesture, rather than restating its callee
	/// (createNewInstrument) directly. Starts an InstrumentLoad acquisition, which runs on the interaction tier
	/// over later ticks; see runAcquireTick()'s *Check states for why the result isn't readable until then.
	static void beginNewInstrumentAcquisition(int32_t yPressed) {
		arrangerView.beginNewInstrumentAcquisition(yPressed);
	}
	/// Drives the arranger's audition-pad press through the handler MatrixDriver::padAction() actually
	/// reaches (ArrangerView::handleAuditionPadAction), one level ABOVE
	/// beginNewInstrumentAcquisition().
	///
	/// That distinction is the whole point: the gesture entry point above covers the card READ, but the
	/// press has a tail of its own -- audition sub-mode, output name, note, mod-controllable -- and
	/// since the acquisition became a dispatch the handler returns before any of it can run. Nothing
	/// covered that tail, and on the Embassy backing all of it silently stopped happening.
	///
	/// `padStates` is written first, exactly as MatrixDriver::padAction() does before handing the press
	/// to the UI. The completion asks the matrix whether the finger is still down before it starts a
	/// note; a headless driver that skipped this would look like an instantly-released pad and the
	/// audition half would correctly refuse to run, covering nothing.
	static void pressArrangerAuditionPad(int32_t y, bool on) {
		matrixDriver.padStates[kDisplayWidth + 1][y] = on;
		(void)arrangerView.handleAuditionPadAction(y, on ? 1 : 0, &arrangerView);
	}
	/// The first arranger row with no Output on it, or -1. The press has to land on an empty row for
	/// the new-instrument branch to be the one taken, and by this point in the stage most rows are
	/// occupied by earlier gestures.
	static int32_t firstEmptyArrangerRow() {
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			if (arrangerView.outputsOnScreen[y] == nullptr) {
				return y;
			}
		}
		return -1;
	}
	/// Drives ArrangerView's REAL output-type gesture, rather than calling
	/// Song::getNonAudioInstrumentToSwitchTo directly: that helper isn't what changeOutputType()
	/// calls for MIDI/CV, so a probe built on it would prove nothing about ArrangerView's own
	/// synchronous/dispatch split (AcquireStep::NonAudio).
	static void changeOutputType(OutputType newOutputType) { arrangerView.changeOutputType(newOutputType); }

	/// Drives View's REAL preset-navigation gesture on the boot song's session InstrumentClip,
	/// rather than calling the navigation walk (PresetNavigation) directly --
	/// that helper isn't what navigateThroughPresetsForInstrumentClip() calls for MIDI/CV, so a probe
	/// built on it would prove nothing about View's own synchronous/dispatch split. Both
	/// `navigateThroughPresetsForInstrumentClip` and `changeOutputType` are already public on View,
	/// so this wraps them only for symmetry with the ArrangerView wrappers above, not for access.
	static void navigateThroughPresetsForInstrumentClip(InstrumentClip* clip, int32_t offset) {
		// Unlike changeOutputType(), this gesture gates on currentUIMode (UI_MODE_NONE or
		// UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) before it will even dispatch -- a real caller only
		// reaches it from one of those modes, and an earlier stage in this same process (Listing)
		// can leave currentUIMode sitting on whatever mode its own simulated browsing left behind.
		// Forcing it to NONE here reproduces the precondition a real gesture would already have,
		// rather than either skipping the check or leaving this probe at the mercy of stage order.
		currentUIMode = UI_MODE_NONE;
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);
		view.navigateThroughPresetsForInstrumentClip(offset, modelStack, true);
	}
	/// Drives View's REAL output-type gesture on `clip`. See navigateThroughPresetsForInstrumentClip()
	/// above for why this goes through View rather than InstrumentClip::changeOutputType directly.
	static bool changeOutputType(InstrumentClip* clip, OutputType newOutputType) {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);
		return view.changeOutputType(newOutputType, modelStack, true);
	}

	/// Drives InstrumentClipView's REAL shift/FM "create a brand-new instrument" gesture -- the one
	/// preset reader NEVER covers (Browser::getUnusedSlot(), not one of the preset acquirer's
	/// three readers) and a slot scan that must not reach the directory channel from the interaction
	/// tier. Reads getCurrentInstrumentClip() live, exactly as the real
	/// gesture (handleInstrumentChange() -> createNewInstrument()) does -- no clip parameter, to keep
	/// this a faithful call of the production entry point rather than a reimplementation of it.
	static bool createNewInstrument(OutputType newOutputType, bool isDx) {
		return instrumentClipView.createNewInstrument(newOutputType, isDx);
	}

	/// Put SessionView into Grid layout with `clip` under the first grid press, which is what BOTH
	/// Grid-layout gestures below read their subject from (getClipForLayout() ->
	/// gridClipFromCoords(gridFirstPressedX, gridFirstPressedY)).
	///
	/// Re-derived before every gesture rather than once: the grid X comes from the clip's TRACK, so a
	/// gesture that swaps the Output moves the clip's column out from under the previous coordinates.
	/// @return Whether the coordinates really do resolve back to `clip` -- false means the gesture
	///         would act on nothing and the step must fail rather than pass vacuously.
	static bool aimGridPressAt(Clip* clip) {
		currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
		const Cartesian xy = sessionView.gridXYFromClip(*clip);
		sessionView.gridFirstPressedX = xy.x;
		sessionView.gridFirstPressedY = xy.y;
		return sessionView.getClipForLayout() == clip;
	}

	/// Drives SessionView's REAL Grid-layout preset-navigation gesture (the select encoder's
	/// commandChangeClipPreset), not Song::navigateThroughPresetsForInstrument underneath it -- that
	/// helper is what the COMPLETION calls, so a probe built on it would prove nothing about the
	/// dispatch split. Private, hence this view's friend declaration.
	static void commandChangeClipPreset(int8_t offset) {
		currentUIMode = UI_MODE_NONE;
		sessionView.commandChangeClipPreset(offset);
	}

	/// Drives SessionView's REAL Grid-layout output-type button, through buttonAction() so the whole
	/// `goto changeOutputType` region (mode gate, audio-clip refusal, LOAD-held branch) is the thing
	/// under test.
	///
	/// Reproduces the preconditions a real press already satisfies: the gesture only runs while a clip
	/// is held in song view, and selectedClipYDisplay names the row its redraw invalidates (255, which
	/// clipPressEnded() leaves behind, would shift by 255 -- undefined on a 32-bit value).
	static void sessionButtonChangeOutputType(deluge::hid::button::Button b) {
		currentUIMode = UI_MODE_CLIP_PRESSED_IN_SONG_VIEW;
		sessionView.selectedClipYDisplay = 0;
		(void)sessionView.buttonAction(b, true);
	}

	/// Drives SessionView's REAL empty-pad "create a clip here" gesture, through padAction() in Rows
	/// layout. Restores Rows layout first: the Grid steps above leave the song in Grid, where padAction
	/// hands straight over to gridHandlePads() and this branch is unreachable.
	static void pressEmptyPad(int32_t xDisplay, int32_t yDisplay) {
		currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
		currentSong->persistentView.songViewYScroll = 0;
		currentUIMode = UI_MODE_NONE;
		// What the gesture creates: it reads lastTypeCreated when defaultUseLastClipType is set, and
		// SYNTH is the only type the SYNTHS fixture can satisfy.
		FlashStorage::defaultUseLastClipType = true;
		sessionView.lastTypeCreated = OutputType::SYNTH;
		(void)sessionView.padAction(xDisplay, yDisplay, 1);
	}

	/// Whether the empty-pad gesture is still waiting for its acquisition's completion to hold the pad.
	static bool newTrackPressHeld() { return sessionView.newTrackPress_ != SessionView::NewTrackPress::None; }

	/// Drives the grid new-track gesture's ENTER continuation, resuming from the state the clip-type
	/// picker leaves behind and going through exitTrackCreation()'s real funnel.
	///
	/// The picker itself is NOT opened: setupTrackCreation() calls openUI() on a context menu, and
	/// this stage runs with no UI stack for one to be pushed onto (the same reason the listing stage
	/// starts its listings with beginListing rather than opening a browser). Everything under
	/// test lives below that -- finishGridNewTrackClip() -> dispatch ->
	/// completeNewTrackGridEnter() -> gridNewTrackClipEntered() -- so the pending state the picker
	/// would have set is written directly and the funnel is entered for real.
	static void beginGridNewTrackEnter(int32_t x, int32_t y) {
		currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
		currentUIMode = UI_MODE_NONE;
		sessionView.gridFirstPressedX = x;
		sessionView.gridFirstPressedY = y;
		sessionView.gridResetPresses(false, true);
		sessionView.pendingGridClip = SessionView::PendingGridClip::ENTER;
		sessionView.pendingGridClipXY = (static_cast<uint32_t>(y) << 16) | static_cast<uint32_t>(x);
		sessionView.createClip = true;
		deluge::gui::context_menu::clip_settings::newClipType.toCreate = OutputType::SYNTH;
		sessionView.exitTrackCreation();
	}

	/// Reproduce the caller's own tail: both release paths that call exitTrackCreation() follow it
	/// immediately with clipPressEnded(), which runs gridResetPresses() and sets gridFirstPressedX/Y
	/// to -1 -- the reset that made the deferred continuation read "pad released" when the pad was in
	/// fact still down. Driving the gesture without this would not exercise the bug at all.
	static void endGridPress() { sessionView.clipPressEnded(); }
};

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

namespace {

ScenarioReport g_report{"SP"};

// ── The fixture ─────────────────────────────────────────────────────────────
//
// `pack_song_preview_ab_image()` in the golden_vt_render harness writes every file named here; the
// two must be read together. Each synthetic song's preview is a UNIFORM colour, which is what lets
// the expected image be asserted absolutely from a constant rather than by re-reading the card.

/// The folder every case's song lives in.
constexpr const char* kSongsDir = "SONGS";

/// The greyOut proportion `runPreviewWalk` applies to every pad it paints. Restated here because the
/// expected images below are built from the fixture's hex payloads, and the walk's transform is part
/// of what a correct render produces.
constexpr int32_t kPreviewGreyOut = 6500000;

/// Uniform preview channel values, one per synthetic song. All different, so no two songs' artwork
/// can be mistaken for each other -- which is the entire content of the card-swap assertion.
/// @{
constexpr uint8_t kRenderPad = 0x30;
constexpr uint8_t kJsonPad = 0x48;
constexpr uint8_t kLatePad = 0x50;
constexpr uint8_t kSwapPadA = 0x20;
constexpr uint8_t kSwapPadB = 0x60;
/// @}

/// What a case's rendered image must be, absolutely.
enum class ExpectedImage : uint8_t {
	/// Every pad is the uniform colour in `Case::pad`, greyed as the walk greys it.
	Uniform,
	/// Every pad is zero: `beginPreviewRender` cleared the image and nothing painted over it.
	Blank,
	/// No absolute expectation -- a corpus song, whose artwork is whatever its author made. The
	/// cross-leg diff is the whole check for these.
	Unchecked,
};

/// One song the browser is asked to preview, and everything both backings must agree about it.
///
/// The expectations are ABSOLUTE, not merely cross-leg. The diff alone would pass a regression that
/// broke both backings the same way -- and they share the decode, the walk and the image, so a
/// regression there takes both down together, agreeing perfectly.
struct Case {
	/// Label for the printed line -- short, stable, independent of the path.
	const char* label;
	/// Filename inside `kSongsDir`.
	const char* filename;
	/// What the decode must report. Both backings, the same value: this is the field the gate exists
	/// for, and it is invisible to any comparison of pixels.
	SongPreviewOutcome outcome;
	/// The error that must have reached `displayError`, or `Error::NONE` for an outcome that shows
	/// nothing.
	Error error;
	ExpectedImage image;
	/// The uniform channel value behind `ExpectedImage::Uniform`.
	uint8_t pad;
};

/// The case list. Every entry is a DIFFERENT shape of answer, and the mix is the fixture's content:
///
/// - `render` is the ordinary case: a song with artwork inside the read window.
/// - `json` is the same, through the other deserializer. `isJsonSongPath()` picks it from the path,
///   which is a decision only the buffer backing has to make (the file backing infers it from the
///   filename inside `openDelugeFile`), so a wrong answer there shows up here and nowhere else.
/// - `noprev` is a song with no `preview` attribute at all, SHORTER than the read window. The
///   shortness is load-bearing: a longer one would legitimately report Truncated on the buffer
///   backing (the walk runs out of bytes before it can say there is no preview) and NoPreview on the
///   file backing, which is the `window` case below rather than a bug.
/// - `missing` does not exist. This is the case the two backings must agree on: silently disagreeing,
///   the file backing showed an error popup, and the prefix channel published a failed read as an
///   empty prefix indistinguishable from a song with no artwork, so the buffer backing drew blank
///   and said nothing. Both must report Error/FILE_NOT_FOUND.
/// - `corrupt` opens and is not a song (its root tag is wrong).
/// - `empty` opens and has nothing in it -- a DIFFERENT failure from `missing`, and the one that
///   makes "READY with zero bytes" mean exactly one thing. Collapse the two and this case and
///   `missing` stop being distinguishable.
constexpr std::array<Case, 6> kCases{{
    {"render", "RENDER.XML", SongPreviewOutcome::Rendered, Error::NONE, ExpectedImage::Uniform, kRenderPad},
    {"json", "JSONP.Json", SongPreviewOutcome::Rendered, Error::NONE, ExpectedImage::Uniform, kJsonPad},
    {"noprev", "NOPREV.XML", SongPreviewOutcome::NoPreview, Error::NONE, ExpectedImage::Blank, 0},
    {"missing", "MISSING.XML", SongPreviewOutcome::Error, Error::FILE_NOT_FOUND, ExpectedImage::Blank, 0},
    {"corrupt", "CORRUPT.XML", SongPreviewOutcome::Error, Error::FILE_CORRUPTED, ExpectedImage::Blank, 0},
    {"empty", "EMPTY.XML", SongPreviewOutcome::Error, Error::FILE_CORRUPTED, ExpectedImage::Blank, 0},
}};

/// The ONE case whose two backings must legitimately DISAGREE, and the reason it is not in the list
/// above.
///
/// Its `preview` attribute sits past `kSongPreviewWindow`, so the buffer backing runs out of bytes
/// and reports Truncated -- blank artwork, and honestly so -- while the file backing walks the whole
/// document and renders it. That is the known limit of reading a bounded prefix, not a defect, and
/// it is the third outcome the spec requires stay distinguishable: a real failure shows an error, a
/// song with no artwork draws blank, and a preview past the window draws blank WITHOUT claiming the
/// song has none.
///
/// Printed on its own line so the diffed case body stays a strict equality. Each leg asserts its own
/// expected outcome absolutely, which is stronger than a diff would be here: a backing that reported
/// Truncated for everything, or Rendered for everything, fails.
constexpr const char* kWindowLabel = "window";
constexpr const char* kWindowFilename = "LATE.XML";

/// Corpus songs, staged by the packer as `SONGS/CORPUS/C%02u.XML` or `.json` when `DELUGE_SONG_CORPUS` names a
/// directory.
///
/// They carry no absolute expectation -- their artwork is whatever their author made -- so the
/// cross-leg diff is the whole check. What they add is real documents: real attribute orders, real
/// firmware versions, real preview offsets, which is the thing a synthetic fixture cannot be.
constexpr const char* kCorpusDir = "SONGS/CORPUS";

/// How many corpus songs the packer staged, written by it and read by this side.
///
/// The count is READ, not discovered, and that is the whole point of the file. Probing
/// `File::open` per index and stopping at the first miss would be a coverage check that can
/// quietly cover nothing: one failed probe -- for any reason, on either leg -- silently drops every
/// real song, `MIN_CASES` in the gate script counts only the six synthetic cases, and the
/// "did anything render?" check below is itself gated on at least one corpus case having run. The
/// gate stays green having tested 6 songs instead of 20 and says nothing.
///
/// With the count read, running fewer cases than the fixture staged is a failure with a number in
/// it. Its absence is a failure too: this scenario and its packer are one fixture, and a card
/// without the file is not that fixture.
constexpr const char* kCorpusCountPath = "SONGS/CORPUS/COUNT.TXT";

/// Upper bound on staged corpus songs, hand-duplicated with `MAX_CORPUS_CASES` in
/// `golden_vt_render/src/main.rs` (the packer).
///
/// Asserted against its own literal below, which looks tautological and is the point: it makes a
/// change take two deliberate edits, one on each side, the same way `DELUGE_FILE_PREFIX_CAPACITY` is
/// pinned at both ends of that boundary. What actually CATCHES drift is the runtime check in
/// `runCorpusCountTick()`: a packer that staged more than this side can hold fails by name rather
/// than by silently running fewer cases.
constexpr size_t kMaxCorpusCases = 16;
static_assert(kMaxCorpusCases == 16,
              "kMaxCorpusCases is hand-duplicated as MAX_CORPUS_CASES in golden_vt_render/src/main.rs; "
              "change both");

// ── The card swap ───────────────────────────────────────────────────────────
//
// The hazard: a prefix is keyed by PATH and nothing about it records which card it was read from, so
// a prefix read from card A and collected after card B is in the slot draws card A's artwork over
// card B's song, with no error and nothing to say so. Each read is stamped with the card generation
// it began under, and the take refuses a stamp that is not the taker's own.
//
// Reproducing that needs an UNCOLLECTED result sitting in the slot across the ejection -- and the
// channel is a single slot, so the trick `audio_load_ab_scenario.cpp` uses (queue a second file
// behind the first and treat its arrival as proof the first published) cannot work here: a second
// request would REPLACE the very entry the stage needs to go stale.
//
// So the handshake is a REHEARSAL instead, and it is measured rather than assumed:
//
//   1. Ask for SWAP.XML, then spend `kPublishTicks` steps NOT collecting.
//   2. Collect it in a SINGLE tick. Landing in one tick is only possible if the prefix was already
//      published, so this MEASURES that `kPublishTicks` is enough. If it is not, the stage fails
//      here and says so, rather than going on to test nothing.
//   3. Ask for SWAP.XML again and spend the SAME `kPublishTicks` steps not collecting. The
//      rehearsal is what makes "a result is now sitting in the slot" a measured fact.
//   4. Eject, put a DIFFERENT song at that path, re-insert.
//   5. Collect. It must be the NEW song's artwork, asserted against the known second image rather
//      than merely against "not the first" -- an inequality check passes when both reads fail.

constexpr const char* kSwapFilename = "SWAP.XML";
/// The "other card's" song, staged elsewhere and moved onto `kSwapFilename` at the swap.
constexpr const char* kSwapReplacementFilename = "SWAPB.XML";

/// Steps spent not collecting, which the rehearsal MEASURES is enough for a read to publish. Not a Wait: it is the
/// property under measurement, not a bound on something awaited, and the rehearsal's single-tick collect is what
/// proves it long enough.
///
/// Generous: each step is one dispatch round trip through the platform driver's executor, and a
/// prefix read is one open, one size and one read.
constexpr int32_t kPublishTicks = 64;

/// Ticks one case may spend waiting before it is called wedged. Each is one take() call
/// plus a dispatch round trip, so this is generous: the file backing lands on tick 1, a healthy
/// prefix read within a few.
constexpr int32_t kMaxCaseTicks = 2000;

// ── State ───────────────────────────────────────────────────────────────────

/// Which stage `dispatch_step` is in, in order.
enum class Stage : uint8_t {
	Cases,
	Window,
	CorpusCount,
	Corpus,
	Swap,
	Listing,
	Acquire,
	OpenScroll,
	Dx,
	PreviewStall,
	ByPath,
	Done
};
Stage g_stage = Stage::Cases;

/// Where the swap stage is in the sequence above.
enum class SwapStep : uint8_t { RehearseRequest, RehearseWait, RehearseCollect, Arm, Settle, Eject, Collect, Finished };
SwapStep g_swapStep = SwapStep::RehearseRequest;
int32_t g_swapWaited = 0;
int32_t g_swapCollectDeferrals = 0;
/// Whether the swap or its collect did not complete, so there is nothing for the stage to judge.
bool g_swapFailed = false;

size_t g_caseIndex = 0;
size_t g_corpusIndex = 0;
size_t g_corpusRan = 0;
size_t g_corpusRendered = 0;
/// How many corpus songs the packer says it staged. Read from the card, never discovered.
size_t g_corpusExpected = 0;
/// Whether each staged corpus song is JSON (else XML), as `kCorpusCountPath` says.
std::array<bool, kMaxCorpusCases> g_corpusIsJson{};
bool g_corpusCountDispatched = false;
bool g_corpusCountFailed = false;
bool g_caseStarted = false;
/// Whether the case in progress has settled and is waiting only for its reference decode.
bool g_caseSettled = false;
int32_t g_caseTicks = 0;
/// The bound on the case in progress settling, when it has no virtual-time window of its own.
Wait g_caseWait{g_report, "the case settling", kMaxCaseTicks};
/// When the stall case in progress started, on the stall bounds' clock.
uint64_t g_stallStartUs = 0;
/// Whether the stall case in progress has waited its whole window.
bool stallWindowPassed(uint64_t windowUs) {
	return deluge::runtime::nowUs() - g_stallStartUs >= windowUs;
}
int32_t g_caseDeferrals = 0;
bool g_stepDone = true;
bool g_summaryPrinted = false;

/// Deferrals recorded PER CASE, kept after the case settles.
///
/// A run-wide total is not enough, and the difference is a hole big enough to hide the thing this
/// gate exists to pin: one deferral anywhere satisfies a total, while every OTHER song could have
/// been answered without the async path being reached at all.
std::array<int32_t, kCases.size()> g_deferralsByCase{};
std::array<int32_t, kMaxCorpusCases> g_deferralsByCorpusCase{};
int32_t g_windowDeferrals = 0;

/// Bytes one rendered preview occupies: exactly what `beginPreviewRender` clears, and the front of
/// `PadLEDs::imageStore` (which is twice this tall, the rest belonging to a scroll).
constexpr size_t kImageBytes = kDisplayHeight * (kDisplayWidth + kSideBarWidth) * sizeof(RGB);

/// Plain CRC32 (IEEE 802.3, reflected) -- the same routine `audio_load_ab_scenario.cpp` uses.
uint32_t crc32(const void* data, size_t len) {
	const auto* p = static_cast<const uint8_t*>(data);
	uint32_t crc = 0xFFFFFFFFu;
	for (size_t i = 0; i < len; i++) {
		crc ^= p[i];
		for (int b = 0; b < 8; b++) {
			crc = (crc >> 1) ^ (0xEDB88320u & (~(crc & 1u) + 1u));
		}
	}
	return ~crc;
}

/// Fingerprint the pads the preview actually drew on.
uint32_t imageCrc() {
	return crc32(&PadLEDs::imageStore[0][0], kImageBytes);
}

/// The image a song whose every preview pad carries `value` must render to.
///
/// Built from the fixture's own constant, NOT by re-reading the card, which is what makes the
/// card-swap check absolute: a stale image from the previous card is a different constant, and a
/// read that failed leaves a blank image, so neither can satisfy this.
uint32_t uniformImageCrc(uint8_t value) {
	std::array<std::array<RGB, kDisplayWidth + kSideBarWidth>, kDisplayHeight> expected{};
	RGB pad{.r = value, .g = value, .b = value};
	const RGB greyed = pad.greyOut(kPreviewGreyOut);
	for (auto& row : expected) {
		row.fill(greyed);
	}
	return crc32(expected.data(), kImageBytes);
}

/// The image a song that drew nothing renders to: `beginPreviewRender` cleared it and no walk
/// painted over it.
uint32_t blankImageCrc() {
	const std::array<std::array<RGB, kDisplayWidth + kSideBarWidth>, kDisplayHeight> blank{};
	return crc32(blank.data(), kImageBytes);
}

/// A pattern no render can leave behind, written before every case.
///
/// The positive witness that a render RAN. `beginPreviewRender` clears the whole image on every
/// render, blank ones included, so poison surviving a case means nothing drew at all -- which is
/// precisely the failure this gate exists for, and which neither the outcome (stale from the case
/// before) nor a cross-leg diff (both legs equally silent) would show.
void poisonImage() {
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
			PadLEDs::imageStore[y][x] = RGB{.r = 0xA5, .g = 0x5A, .b = 0xC3};
		}
	}
}

uint32_t poisonImageCrc() {
	std::array<std::array<RGB, kDisplayWidth + kSideBarWidth>, kDisplayHeight> poison{};
	for (auto& row : poison) {
		row.fill(RGB{.r = 0xA5, .g = 0x5A, .b = 0xC3});
	}
	return crc32(poison.data(), kImageBytes);
}

const char* outcomeName(SongPreviewOutcome outcome) {
	switch (outcome) {
	case SongPreviewOutcome::Rendered:
		return "rendered";
	case SongPreviewOutcome::NoPreview:
		return "noPreview";
	case SongPreviewOutcome::Truncated:
		return "truncated";
	case SongPreviewOutcome::Error:
		return "error";
	}
	return "?";
}

/// The port's answer, as the case lines print it.
const char* seenName() {
	return SongPreviewAbProbe::seenName(SongPreviewAbProbe::seen());
}

/// Print one preview's whole answer as a single stable line: the browser's half of the comparison
/// with `SP-REFERENCE`.
void printCaseLine(const char* tag, const char* label, const char* path, uint32_t crc) {
	printf("%s %-9s | path=\"%s\" | outcome=%s | error=%d | crc=%08X\n", tag, label, path, seenName(),
	       static_cast<int>(SongPreviewAbProbe::error()), crc);
}

// ── The in-process reference ────────────────────────────────────────────────
//
// What every song the browser previews must match: the same file decoded synchronously, inline on this tier, into
// an image of its own. `decodeSongPreviewFromFile` walks the whole document and holds no card-derived state, so it
// is the reference the prefix channel is held to -- the comparison this gate's second build makes, made in one process.

/// The reference decode of one song.
struct Reference {
	std::string path;
	SongPreviewOutcome outcome = SongPreviewOutcome::NoPreview;
	Error error = Error::NONE;
	uint32_t crc = 0;
	/// Set once the decode has run.
	bool done = false;
};
Reference g_reference;
bool g_referenceDispatched = false;
/// The reference decode's destination, the same shape the browser renders into. Cleared before each decode, as
/// `beginPreviewRender` clears the browser's.
RGB g_referenceImage[kDisplayHeight][kDisplayWidth + kSideBarWidth];

/// Decode `g_reference.path` from the card: a blocking read, inline on the calling tier.
void runReferenceDecode(void*) {
	std::memset(g_referenceImage, 0, kImageBytes);
	Error error = Error::NONE;
	g_reference.outcome =
	    deluge::storage::decodeSongPreviewFromFile(g_reference.path.c_str(), g_referenceImage, &error);
	// What the port answers: an error only behind an Error outcome.
	g_reference.error = (g_reference.outcome == SongPreviewOutcome::Error) ? error : Error::NONE;
	g_reference.crc = crc32(&g_referenceImage[0][0], kImageBytes);
	g_reference.done = true;
}

/// Ask for the reference decode of `path`, once.
/// @return Whether it has landed. The decode runs now, on this tier; the answer is read on the next tick, as before.
bool referenceReady(const std::string& path) {
	if (!g_referenceDispatched) {
		g_referenceDispatched = true;
		g_reference = Reference{.path = path};
		runReferenceDecode(nullptr);
		return false;
	}
	return g_reference.done;
}

/// Print the reference's line and hold the browser's result to it, then clear the reference for the next song.
///
/// @param expectTruncated For the read-window song, the one place the two must differ: the reference must render the
///        late artwork, and the browser's own result is held to its absolute expectation by the caller instead.
void checkAgainstReference(const char* label, uint32_t crc, bool expectTruncated = false) {
	printf("SP-REFERENCE %-9s | outcome=%s | error=%d | crc=%08X\n", label, outcomeName(g_reference.outcome),
	       static_cast<int>(g_reference.error), g_reference.crc);
	g_referenceDispatched = false;
	if (expectTruncated) {
		if (g_reference.outcome != SongPreviewOutcome::Rendered || g_reference.crc != uniformImageCrc(kLatePad)) {
			g_report.fail(
			    "[%s]: the file read of the read-window song did not render its late artwork "
			    "(outcome=%s crc=%08X) -- its preview no longer sits past the window, and Truncated is not under "
			    "test",
			    label, outcomeName(g_reference.outcome), g_reference.crc);
		}
		return;
	}
	if (SongPreviewAbProbe::seen() != SongPreviewAbProbe::seenOf(g_reference.outcome)
	    || SongPreviewAbProbe::error() != g_reference.error || crc != g_reference.crc) {
		g_report.fail("[%s]: the browser and the file read disagree: outcome=%s/%s error=%d/%d "
		              "crc=%08X/%08X (browser/file)",
		              label, seenName(), outcomeName(g_reference.outcome),
		              static_cast<int>(SongPreviewAbProbe::error()), static_cast<int>(g_reference.error), crc,
		              g_reference.crc);
	}
}

/// The absolute half of a case's check: what BOTH backings must independently produce.
void checkCase(const char* label, const Case& expected, uint32_t crc) {
	if (SongPreviewAbProbe::seen() != SongPreviewAbProbe::seenOf(expected.outcome)) {
		g_report.fail("[%s]: outcome=%s, expected %s (%s) -- the two backings must report the SAME "
		              "outcome, and an unreadable song, a song with no artwork and a preview past the read window "
		              "all draw the same blank pads, so nothing else can tell them apart",
		              label, seenName(), SongPreviewAbProbe::seenName(SongPreviewAbProbe::seenOf(expected.outcome)),
		              outcomeName(expected.outcome));
	}
	if (SongPreviewAbProbe::error() != expected.error) {
		g_report.fail("[%s]: error=%d, expected %d -- the two backings must put the SAME thing "
		              "on screen for this song",
		              label, static_cast<int>(SongPreviewAbProbe::error()), static_cast<int>(expected.error));
	}
	const uint32_t want = (expected.image == ExpectedImage::Uniform) ? uniformImageCrc(expected.pad) : blankImageCrc();
	if (expected.image != ExpectedImage::Unchecked && crc != want) {
		g_report.fail("[%s]: image crc=%08X, expected %08X -- asserted absolutely, not merely "
		              "against the other leg, because both backings share the decode and a regression there takes "
		              "them down together",
		              label, crc, want);
	}
}

/// Did anything render at all? See poisonImage().
void checkRendered(const char* label, uint32_t crc) {
	if (crc == poisonImageCrc()) {
		g_report.fail("[%s]: the pad image is untouched after the whole case -- no render ever ran, "
		              "so the browser drew nothing and reported nothing, which to the user is indistinguishable "
		              "from a song that does not exist",
		              label);
	}
}

/// Has the case in progress finished -- has the port answered it?
bool caseSettled() {
	return !SongPreviewAbProbe::pending();
}

/// Start one case: select the song and make the ONE user-driven call.
void startCase(const char* dir, const char* filename) {
	g_caseStarted = true;
	g_caseSettled = false;
	g_caseTicks = 0;
	g_caseWait.restart();
	g_caseDeferrals = 0;
	poisonImage();
	SongPreviewAbProbe::select(dir, filename);
	SongPreviewAbProbe::draw();
}

/// Where a case in progress stands after a tick.
enum class CaseDrive : uint8_t {
	Running,
	Settled,
	/// Its wait ran out and the failure is recorded: nothing it left is judged.
	Wedged,
};

/// Drive one tick of a case in progress.
/// @param windowUs How long, in virtual time, the case may wait before it is called wedged; 0 for kMaxCaseTicks.
CaseDrive driveCase(const char* label, uint64_t windowUs = 0) {
	g_caseTicks++;
	if (SongPreviewAbProbe::pending()) {
		g_caseDeferrals++;
	}
	// The per-tick surface, and the ONLY thing driven from here on. Nothing in this file retries a
	// deferred preview itself: if `take()` stops re-asking, the async leg never lands.
	SongPreviewAbProbe::tick();
	if (windowUs == 0) {
		switch (g_caseWait.poll(caseSettled())) {
		case WaitState::Pending:
			return CaseDrive::Running;
		case WaitState::Met:
			return CaseDrive::Settled;
		case WaitState::Expired:
			// The wait is shared by every case, so the evidence line says which one hung.
			printf("SP-CASE-WEDGED case=%s ticks=%d\n", label, g_caseTicks);
			return CaseDrive::Wedged;
		}
	}
	if (caseSettled()) {
		return CaseDrive::Settled;
	}
	if (stallWindowPassed(windowUs)) {
		g_report.fail("[%s]: still waiting after %d take() tick(s) with no further "
		              "input -- a deferred preview nothing asks for again is blank, errorless and silent",
		              label, g_caseTicks);
		return CaseDrive::Wedged;
	}
	return CaseDrive::Running;
}

std::string songPath(const char* dir, const char* filename) {
	return std::string{dir} + "/" + filename;
}

// ── Stages ──────────────────────────────────────────────────────────────────

/// Move on from the case just judged, or abandoned as wedged.
void finishCase() {
	g_caseStarted = false;
	g_caseSettled = false;
	g_caseIndex++;
	if (g_caseIndex == kCases.size()) {
		g_stage = Stage::Window;
	}
}

void runCasesTick() {
	const Case& c = kCases[g_caseIndex];
	if (!g_caseStarted) {
		startCase(kSongsDir, c.filename);
		return;
	}
	if (!g_caseSettled) {
		switch (driveCase(c.label)) {
		case CaseDrive::Running:
			return;
		case CaseDrive::Wedged:
			finishCase();
			return;
		case CaseDrive::Settled:
			g_caseSettled = true;
			break;
		}
	}
	const std::string path = songPath(kSongsDir, c.filename);
	if (!referenceReady(path)) {
		return;
	}

	const uint32_t crc = imageCrc();
	printCaseLine("SP-CASE", c.label, path.c_str(), crc);
	checkRendered(c.label, crc);
	checkCase(c.label, c, crc);
	checkAgainstReference(c.label, crc);
	g_deferralsByCase[g_caseIndex] = g_caseDeferrals;
	finishCase();
}

/// The read-window case: the one song the browser must NOT draw as the file read does.
void runWindowTick() {
	if (!g_caseStarted) {
		startCase(kSongsDir, kWindowFilename);
		return;
	}
	if (!g_caseSettled) {
		switch (driveCase(kWindowLabel)) {
		case CaseDrive::Running:
			return;
		case CaseDrive::Wedged:
			g_caseStarted = false;
			g_stage = Stage::CorpusCount;
			return;
		case CaseDrive::Settled:
			g_caseSettled = true;
			break;
		}
	}
	if (!referenceReady(songPath(kSongsDir, kWindowFilename))) {
		return;
	}

	const uint32_t crc = imageCrc();
	// Its own tag rather than SP-CASE: the one song the browser must not draw as its reference does, so each
	// half is held to its own absolute expectation instead.
	printf("SP-WINDOW outcome=%s | error=%d | crc=%08X | deferrals=%d\n", seenName(),
	       static_cast<int>(SongPreviewAbProbe::error()), crc, g_caseDeferrals);
	checkRendered(kWindowLabel, crc);

	const Case expected{kWindowLabel, kWindowFilename,      SongPreviewOutcome::Truncated,
	                    Error::NONE,  ExpectedImage::Blank, 0};
	checkCase(kWindowLabel, expected, crc);
	checkAgainstReference(kWindowLabel, crc, /*expectTruncated=*/true);
	g_windowDeferrals = g_caseDeferrals;

	g_caseStarted = false;
	g_caseSettled = false;
	g_stage = Stage::CorpusCount;
}

/// `C00.XML`, `C01.json`, ... as the packer staged each -- built by hand rather than with snprintf, which
/// `third_party/printf/printf.h` soft-aliases the same way it aliases printf (see this file's #undef).
std::string corpusFilename(size_t index) {
	std::string name = "C";
	name += static_cast<char>('0' + (index / 10) % 10);
	name += static_cast<char>('0' + index % 10);
	name += g_corpusIsJson[index] ? ".json" : ".XML";
	return name;
}

/// Read `kCorpusCountPath` into @ref g_corpusExpected: a blocking read, inline on the calling tier.
///
/// It is the only card read this scenario performs of its own accord -- everything else goes through
/// the browser -- and it is fixture setup, not a browser operation, so `SP-TIER` does not count it.
void readCorpusCount(void*) {
	auto opened = deluge::io::File::open(kCorpusCountPath, DELUGE_FILE_READ);
	if (!opened.has_value()) {
		g_report.fail("[corpus]: '%s' is missing, so this side cannot know how many real songs the "
		              "packer staged -- the scenario and its packer are one fixture, and a card without this file is "
		              "not that fixture",
		              kCorpusCountPath);
		g_corpusCountFailed = true;
		return;
	}
	// The count, a newline, then one letter a staged song: `X` for XML, `J` for JSON.
	std::array<std::byte, 8 + kMaxCorpusCases> buffer{};
	const auto read = opened->read(buffer);
	if (!read.has_value()) {
		g_report.fail("[corpus]: '%s' could not be read", kCorpusCountPath);
		g_corpusCountFailed = true;
		return;
	}
	size_t count = 0;
	bool anyDigit = false;
	const auto bytes = read.value();
	size_t at = 0;
	for (; at < bytes.size(); at++) {
		const auto c = static_cast<char>(bytes[at]);
		if (c < '0' || c > '9') {
			break;
		}
		count = count * 10 + static_cast<size_t>(c - '0');
		anyDigit = true;
	}
	if (!anyDigit) {
		g_report.fail("[corpus]: '%s' holds no decimal count", kCorpusCountPath);
		g_corpusCountFailed = true;
		return;
	}
	if (count > kMaxCorpusCases) {
		// The one thing that actually catches the two hand-duplicated bounds drifting apart. Without
		// it, a packer that staged more than this side can hold would simply run fewer cases and say
		// nothing.
		g_report.fail("[corpus]: the packer staged %zu song(s), more than the %zu this side can "
		              "hold -- kMaxCorpusCases and MAX_CORPUS_CASES have drifted apart",
		              count, kMaxCorpusCases);
		g_corpusCountFailed = true;
		return;
	}
	at++; // the newline
	for (size_t i = 0; i < count; i++, at++) {
		const char kind = at < bytes.size() ? static_cast<char>(bytes[at]) : '\0';
		if (kind != 'X' && kind != 'J') {
			g_report.fail("[corpus]: '%s' does not say whether staged song %zu is XML or JSON", kCorpusCountPath, i);
			g_corpusCountFailed = true;
			return;
		}
		g_corpusIsJson[i] = kind == 'J';
	}
	g_corpusExpected = count;
}

/// Dispatch the count read and move on once it has landed.
void runCorpusCountTick() {
	if (!g_corpusCountDispatched) {
		g_corpusCountDispatched = true;
		readCorpusCount(nullptr);
		return;
	}
	// The read ran inline on the previous tick, so the count is in.
	printf("SP-CORPUS expected=%zu\n", g_corpusExpected);
	g_stage = g_corpusCountFailed ? Stage::Swap : Stage::Corpus;
}

void runCorpusTick() {
	if (g_corpusIndex >= g_corpusExpected) {
		g_stage = Stage::Swap;
		return;
	}
	const std::string filename = corpusFilename(g_corpusIndex);
	const std::string path = songPath(kCorpusDir, filename.c_str());

	if (!g_caseStarted) {
		startCase(kCorpusDir, filename.c_str());
		return;
	}
	if (!g_caseSettled) {
		switch (driveCase(filename.c_str())) {
		case CaseDrive::Running:
			return;
		case CaseDrive::Wedged:
			g_caseStarted = false;
			g_corpusRan++;
			g_corpusIndex++;
			return;
		case CaseDrive::Settled:
			g_caseSettled = true;
			break;
		}
	}
	if (!referenceReady(path)) {
		return;
	}

	const uint32_t crc = imageCrc();
	printCaseLine("SP-CASE", filename.c_str(), path.c_str(), crc);
	checkRendered(filename.c_str(), crc);
	checkAgainstReference(filename.c_str(), crc);
	g_deferralsByCorpusCase[g_corpusIndex] = g_caseDeferrals;
	if (SongPreviewAbProbe::seen() == SongPreviewAbProbe::Seen::Pads && crc != blankImageCrc()) {
		g_corpusRendered++;
	}
	// The reference rendered artwork the port answered dark: the port's window ran out before the preview.
	if (g_reference.outcome == SongPreviewOutcome::Rendered && g_reference.crc != blankImageCrc()
	    && crc == blankImageCrc()) {
		// A real song whose preview falls outside the read window is not a fixture decision, it is the
		// window being too small -- which is what `kSongPreviewWindow` was measured to avoid and what
		// `song_preview_window_spec.cpp` asserts over the same corpus.
		g_report.fail("[%s]: a REAL song's preview fell past the read window (%u bytes), so the "
		              "prefix backing draws it blank while the file backing draws its artwork",
		              filename.c_str(), static_cast<unsigned>(deluge::storage::kSongPreviewWindow));
	}

	g_caseStarted = false;
	g_caseSettled = false;
	g_corpusRan++;
	g_corpusIndex++;
}

/// Put the "other card's" song at the swap path: the same path, a different file.
///
/// An unlink + rename through the filesystem rather than a block-device exchange, for the reason
/// `audio_load_ab_scenario.cpp` gives at length: the host BSP has no card-swap primitive, and what
/// the code under test sees is identical either way -- it keyed a result by a path, and the file at
/// that path is now a different file. The eject and re-insert EDGES are driven for real.
bool performCardSwap() {
	const std::string swapPath = songPath(kSongsDir, kSwapFilename);
	const std::string replacementPath = songPath(kSongsDir, kSwapReplacementFilename);
	if (!deluge::io::unlink(swapPath).has_value()) {
		g_report.fail("[swap]: could not remove '%s' to stage the swapped card", swapPath.c_str());
		return false;
	}
	if (!deluge::io::rename(replacementPath, swapPath).has_value()) {
		g_report.fail("[swap]: could not move '%s' into place at '%s'", replacementPath.c_str(), swapPath.c_str());
		return false;
	}
	return true;
}

/// The eject/re-insert pair, run inline: it renames a file and remounts the volume.
void runSwapEject(void*) {
	// The ejection, through the production entry point. This is the call the flush lives in, and it
	// must run BEFORE the new file appears -- flushing on re-insertion instead would leave the window
	// open for as long as the slot stayed empty.
	audioFileManager.setCardEjected();
	if (!performCardSwap()) {
		g_swapFailed = true;
		g_swapStep = SwapStep::Finished;
		return;
	}
	// And the re-insertion: remount against the "new" card, exactly as slowRoutine() drives it.
	audioFileManager.reinitEjectedCard();
	g_swapStep = SwapStep::Collect;
	g_caseStarted = true; // the pending re-ask from Arm IS this case; do not start a new one
	g_caseTicks = 0;
	g_caseWait.restart();
	g_caseDeferrals = 0;
}

void finishSwapStage() {
	printf("SP-SWAP-SUMMARY swapped=%d collectDeferrals=%d\n", g_swapFailed ? 0 : 1, g_swapCollectDeferrals);
	// The direct witness that the stale prefix was REFUSED rather than served, and the threshold is
	// two rather than one for a reason that a run with the belt removed made plain:
	//
	//   - The first tick always finds the ask armed before the ejection still pending, so it counts
	//     one deferral whatever happens next. A `> 0` test here is satisfied by that alone, and a run
	//     with the whole card belt removed -- which served the PREVIOUS card's artwork -- still
	//     reported exactly one. (Measured, not reasoned: it read `collectDeferrals=1`.)
	//   - A SECOND deferral means the collect did NOT answer READY on the first ask -- either UNKNOWN
	//     (the stale prefix was refused, so the collector re-requested) or PENDING (that re-read is
	//     still running). Both are the refusal; only the first ask distinguishes them, and neither is
	//     reachable while a prefix from the previous card is still servable, because that answers
	//     READY on tick 1 and the case settles there.
	if (!g_swapFailed && g_swapCollectDeferrals < 2) {
		g_report.fail("[swap]: the post-swap collect deferred %d time(s), fewer than the 2 a refused "
		              "prefix forces -- so it was answered from a prefix read BEFORE the ejection rather than from the "
		              "card now in the slot",
		              g_swapCollectDeferrals);
	}
}

void runSwapTick() {
	switch (g_swapStep) {

	case SwapStep::RehearseRequest:
		poisonImage();
		SongPreviewAbProbe::select(kSongsDir, kSwapFilename);
		SongPreviewAbProbe::draw();
		g_swapWaited = 0;
		g_swapStep = SwapStep::RehearseWait;
		return;

	case SwapStep::RehearseWait:
	case SwapStep::Settle:
		// Deliberately NOT calling take(): the point of these steps is that nothing
		// collects, so the reader's result is left sitting in the channel.
		g_swapWaited++;
		if (g_swapWaited >= kPublishTicks) {
			g_swapStep = (g_swapStep == SwapStep::RehearseWait) ? SwapStep::RehearseCollect : SwapStep::Eject;
		}
		return;

	case SwapStep::RehearseCollect: {
		// ONE tick. Landing here is what MEASURES that `kPublishTicks` is long enough for a read to
		// have published -- which is the whole basis for the claim, two steps later, that an
		// uncollected result is sitting in the channel when the card is pulled.
		SongPreviewAbProbe::tick();
		const uint32_t crc = imageCrc();
		if (!caseSettled()) {
			g_report.fail("[swap]: '%s' had not published after %d step(s) of waiting, so this stage "
			              "cannot know a result was in the channel when the card was pulled -- raise kPublishTicks",
			              kSwapFilename, kPublishTicks);
			g_swapFailed = true;
			g_swapStep = SwapStep::Finished;
			return;
		}
		checkRendered("swap/before", crc);
		const Case before{"swap/before", kSwapFilename,          SongPreviewOutcome::Rendered,
		                  Error::NONE,   ExpectedImage::Uniform, kSwapPadA};
		checkCase("swap/before", before, crc);
		printCaseLine("SP-SWAP-BEFORE", "swap", songPath(kSongsDir, kSwapFilename).c_str(), crc);
		g_swapStep = SwapStep::Arm;
		return;
	}

	case SwapStep::Arm:
		// Ask again, and this time never collect: the result this produces is the one that has to go
		// stale.
		poisonImage();
		SongPreviewAbProbe::select(kSongsDir, kSwapFilename);
		SongPreviewAbProbe::draw();
		g_swapWaited = 0;
		g_swapStep = SwapStep::Settle;
		return;

	case SwapStep::Eject:
		// It renames a file and remounts the volume: card I/O that runs from any context.
		runSwapEject(nullptr);
		return;

	case SwapStep::Collect: {
		if (!g_caseSettled) {
			switch (driveCase("swap")) {
			case CaseDrive::Running:
				return;
			case CaseDrive::Wedged:
				g_swapFailed = true;
				g_swapStep = SwapStep::Finished;
				return;
			case CaseDrive::Settled:
				g_caseSettled = true;
				g_swapCollectDeferrals = g_caseDeferrals;
				break;
			}
		}
		// The reference reads the file now at the swap path: the new card's song.
		if (!referenceReady(songPath(kSongsDir, kSwapFilename))) {
			return;
		}

		const uint32_t crc = imageCrc();
		printCaseLine("SP-EJECT", "swap", songPath(kSongsDir, kSwapFilename).c_str(), crc);
		checkRendered("swap", crc);
		// ABSOLUTE, against the known second image. "Different from the first" would pass when both
		// reads fail -- a blank image is different from card A's artwork too.
		const Case after{"swap",      kSwapFilename,          SongPreviewOutcome::Rendered,
		                 Error::NONE, ExpectedImage::Uniform, kSwapPadB};
		checkCase("swap", after, crc);
		checkAgainstReference("swap", crc);
		g_caseSettled = false;
		g_swapStep = SwapStep::Finished;
		return;
	}

	case SwapStep::Finished:
		return;
	}
}

/// Print the per-run facts that are EXPECTED to differ between the two builds, and assert the one
/// thing each build must independently be able to say about itself: that the backing it was built
/// with is the backing that actually ran.
// ── Stage: listing ──────────────────────────────────────────────────────────
//
// A folder listing performs up to four directory opens and a typing prediction up to five reads, and every one of
// them goes through the directory channel: the open is requested, the run suspends until the channel answers, and it
// resumes at the open it was waiting for. Each run below is a step of this scenario's own tick machine, so the
// channel's driver really answers between ticks; a tight loop here would never yield to it.
//
// Every run is checked twice over: its RESULT against what the fixture implies, and that it RESUMED rather than
// restarted. A run that restarts asks again for opens it has already made, so requests must equal opens. A hold on
// every open keeps each one pending across several ticks, so every run resumes from PENDING as well as UNKNOWN.

/// Everything a finished listing leaves behind that a caller can observe.
struct ListingSnapshot {
	std::string dir;
	std::string entered;
	int32_t selected = -1;
	deluge::vector<std::string> names;
};

/// The fixture directory. More than FILE_ITEMS_MAX_NUM_ELEMENTS (20) entries, because that is what makes
/// `cullSomeFileItems` fire and `arrivedInNewFolder`'s numFileItemsDeletedAtStart re-read happen: the SECOND open.
constexpr const char* kListingDir = "LISTTEST";
constexpr int32_t kListingEntries = 25;
/// Mid-folder AND deliberately absent -- see beginOpenListing for why both halves matter.
constexpr const char* kListingStartAt = "SONG012Z.XML";
static_assert(kListingEntries > FILE_ITEMS_MAX_NUM_ELEMENTS,
              "the fixture must overflow the file-item window, or no re-read is ever provoked");

/// The fallback's CREATE case: a default directory deliberately not present, so the fallback has to make it. Removed
/// before the case runs -- a leftover from a previous run would let the fallback's first attempt succeed.
constexpr const char* kMakeDir = "MADEDIR";

/// EMPTY on purpose: `pickBrandNewName` is only reached when a listing finds no files at all, and it is the path whose
/// getUnusedSlot read defers from INSIDE the listing.
constexpr const char* kEmptyDir = "EMPTYDIR";

/// A directory comfortably past the ~230 entries that once panicked the readdir snapshot arena and bricked the device
/// on open. The channel holds that snapshot across a request/collect gap, which is exactly what makes the arena's
/// window longer.
constexpr const char* kBigDir = "BIGLIST";
constexpr int32_t kBigEntries = 300;
static_assert(kBigEntries > 230, "the case must exceed the arena threshold it exists to guard");

/// What a listing of LISTTEST or BIGLIST from its start holds: the fixture's first nine songs, in order, with the
/// first selected. Measured with the read's edge trims in place. Without them the window held
/// SONG000-009 and then SONG020-023: entries read after a cull that sorted into the region it had just deleted.
constexpr std::array<const char*, 9> kReferenceNames = {"SONG000.XML", "SONG001.XML", "SONG002.XML",
                                                        "SONG003.XML", "SONG004.XML", "SONG005.XML",
                                                        "SONG006.XML", "SONG007.XML", "SONG008.XML"};

/// Reaching prediction's SECOND read takes a big folder, and that is the point rather than an awkwardness of the
/// fixture. The re-read happens when a search runs off the end of the CACHED window. In the 300-entry folder the
/// window holds twenty, so the extra-zeroes branch (which clears `doneNewRead`) walks the extended string off the
/// cached end and reads again -- exactly the case the re-read exists for.
constexpr const char* kPredictDir = kBigDir;
constexpr const char* kPredictPrefix = "SONG0129";
/// Where that prediction lands from the list the reference listing leaves, measured: the first entry of
/// its final window.
constexpr const char* kPredictText = "SONG281";
constexpr int32_t kPredictSelected = 0;
/// Fewer reads than this and the prediction never resumed across a second read.
constexpr int32_t kPredictMinReads = 2;
/// Matches nothing however many zeroes are appended, so the prediction FAILS -- which is what the retraction cases
/// need.
constexpr const char* kMissingPrefix = "ZZZZNOPE";

/// The name the save browser gives a brand-new song in EMPTYDIR, and the opens it takes: the listing's read, the
/// slot-naming read from inside its selection, and the re-read for the new name. Measured against the fixture.
constexpr const char* kNewName = "SONG1";
constexpr int32_t kNewNameOpens = 3;

/// The slot-naming fixture: two numbered songs, and one whose name sorts AFTER getUnusedSlot's "SONG:" search key.
/// The save browser entered on it finds no exact match and names a brand-new song (`pickBrandNewName`), whose read
/// keeps only what sorts before the key and numbers the next slot from the last entry kept: the one-sided trim is what
/// keeps SONGZZZ from being that entry. Without it the slot comes out as SONG1.
constexpr const char* kSlotDir = "SLOTTEST";
constexpr const char* kSlotExpected = "SONG003";

/// The variation fixture: a family "JAM", "JAM 2" .. "JAM 12" between ten names that sort before it and ten that sort
/// after, 33 files, so the listing culls to a window around the name being saved over. The save browser entered on
/// "JAM 11" must propose the family's next number. Probing "JAM 2", "JAM 3", ... against the window proposed "JAM 2",
/// which is on the card: the low members had sorted out of the window.
constexpr const char* kVariationDir = "VARTEST";
constexpr const char* kVariationStartAt = "JAM 11.XML";
constexpr const char* kVariationExpected = "JAM 13";

/// How long every directory open is held in flight while the listing and by-path stages run, in milliseconds of the
/// harness's virtual clock. Long enough that each open is still pending when it is asked for again on the next ticks.
constexpr uint32_t kDirectoryHoldMs = 5;
/// Ticks one run gets before it is called wedged. A run here takes a few dozen.
constexpr int32_t kMaxRunTicks = 400;
/// Ticks the DX cartridge page gets to land once the read has ended: the menu reaches it on the ticks after.
constexpr int32_t kMaxDxLandTicks = 16;

enum class ListingStep : uint8_t {
	Fixture,
	Reference,
	Predict,
	RetractUndone,
	RetractKept,
	BigFolder,
	Fallback,
	Create,
	NewName,
	SlotName,
	Variation,
	/// Unmounts the card, then lists: the tick after the new-name run.
	Unmount,
	Mount,
	Finished,
};
ListingStep g_listingStep = ListingStep::Fixture;
bool g_listingRunning = false;                                           ///< a run is in flight and being ticked
Wait g_listingWait{g_report, "the listing run finishing", kMaxRunTicks}; ///< the bound on the run in flight
int32_t g_listingRuns = 0;                                               ///< runs that finished
int32_t g_runRequestsBefore = 0; ///< Browser::directoryRequests() when the run in flight began
int32_t g_runOpensBefore = 0;    ///< Browser::totalDirectoryOpens() when the run in flight began
int32_t g_slotCallsBefore = 0;   ///< Browser::unusedSlotCalls() when the new-name run began
uint32_t g_mountNoticesBefore = 0;
/// How many items the list held when the run in flight started. A suspended listing must not blank the list it is
/// replacing -- but only where there WAS one, so a listing with nothing to preserve is not counted as a violation.
size_t g_itemsWhenRunBegan = 0;
/// Set if a suspended listing was ever seen with an empty list it should have been preserving.
bool g_sawBlankWhileSuspended = false;

/// Build kSlotDir. Idempotent, like buildFixtureDir: a reused image already has the files.
void buildSlotFixture() {
	(void)deluge::io::mkdir(kSlotDir);
	for (const char* name : {"SONG001.XML", "SONG002.XML", "SONGZZZ.XML"}) {
		char path[64];
		snprintf(path, sizeof(path), "%s/%s", kSlotDir, name);
		auto file = deluge::io::File::open(path, DELUGE_FILE_WRITE_CREATE_NEW);
		if (!file.has_value()) {
			continue; // already present from a previous run
		}
		const char body[] = "<song firmwareVersion=\"c1.3.0\"></song>";
		(void)file->write(std::as_bytes(std::span{body, sizeof(body) - 1}));
		(void)file->close();
	}
}

/// Build kVariationDir. Idempotent, like buildSlotFixture.
void buildVariationFixture() {
	(void)deluge::io::mkdir(kVariationDir);
	std::vector<std::string> names;
	for (int32_t i = 0; i < 10; i++) {
		char name[16];
		snprintf(name, sizeof(name), "AAA%03d.XML", static_cast<int>(i));
		names.emplace_back(name);
		snprintf(name, sizeof(name), "ZED%03d.XML", static_cast<int>(i));
		names.emplace_back(name);
	}
	names.emplace_back("JAM.XML");
	for (int32_t i = 2; i <= 12; i++) {
		names.push_back("JAM " + std::to_string(i) + ".XML");
	}
	for (const std::string& name : names) {
		const std::string path = std::string{kVariationDir} + "/" + name;
		auto file = deluge::io::File::open(path.c_str(), DELUGE_FILE_WRITE_CREATE_NEW);
		if (!file.has_value()) {
			continue; // already present from a previous run
		}
		const char body[] = "<song firmwareVersion=\"c1.3.0\"></song>";
		(void)file->write(std::as_bytes(std::span{body, sizeof(body) - 1}));
		(void)file->close();
	}
}

ListingSnapshot takeListingSnapshot() {
	ListingSnapshot snap;
	snap.dir = Browser::currentDir;
	snap.entered = Browser::enteredText;
	snap.selected = BrowserListingAbProbe::selectedIndex();
	for (const FileItem& item : Browser::listing.items()) {
		snap.names.push_back(item.filename);
	}
	return snap;
}

/// The names in `snap`, comma-separated, for a failure message.
std::string joinNames(const ListingSnapshot& snap) {
	std::string all;
	for (const std::string& name : snap.names) {
		if (!all.empty()) {
			all += ',';
		}
		all += name;
	}
	return all;
}

/// Whether `snap` lists exactly kReferenceNames.
bool listsReferenceNames(const ListingSnapshot& snap) {
	if (snap.names.size() != kReferenceNames.size()) {
		return false;
	}
	for (size_t i = 0; i < kReferenceNames.size(); i++) {
		if (snap.names[i] != kReferenceNames[i]) {
			return false;
		}
	}
	return true;
}

/// Create a directory of `count` tiny song files. Idempotent: a re-run of the harness against a
/// reused image finds them already there.
bool buildFixtureDir(const char* dir, int32_t count) {
	(void)deluge::io::mkdir(dir);
	for (int32_t i = 0; i < count; i++) {
		char path[64];
		snprintf(path, sizeof(path), "%s/SONG%03d.XML", dir, static_cast<int>(i));
		auto file = deluge::io::File::open(path, DELUGE_FILE_WRITE_CREATE_NEW);
		if (!file.has_value()) {
			continue; // already present from a previous run
		}
		const char body[] = "<song firmwareVersion=\"c1.3.0\"></song>";
		(void)file->write(std::as_bytes(std::span{body, sizeof(body) - 1}));
		(void)file->close();
	}
	// Prove the fixture is what the case needs rather than assuming it. A directory that came back
	// short would make the big-folder case stop exercising the arena threshold while still reporting
	// a green run -- the "gate that covers nothing" shape.
	auto opened = deluge::io::Directory::open(dir);
	if (!opened.has_value()) {
		g_report.fail("LISTING could not open fixture %s", dir);
		return false;
	}
	int32_t counted = 0;
	while (true) {
		auto entry = opened->read();
		if (!entry.has_value() || !entry->has_value()) {
			break;
		}
		if ((*entry)->name[0] != '.') {
			counted++;
		}
	}
	if (counted < count) {
		g_report.fail("LISTING fixture %s has %d entries, needs %d", dir, counted, count);
		return false;
	}
	return true;
}

/// Note where the counters stand, so a finished run's own requests and opens can be told from everything before it.
void markCounters() {
	g_runRequestsBefore = Browser::directoryRequests();
	g_runOpensBefore = Browser::totalDirectoryOpens();
}

int32_t runRequests() {
	return Browser::directoryRequests() - g_runRequestsBefore;
}

int32_t runOpens() {
	return Browser::totalDirectoryOpens() - g_runOpensBefore;
}

/// Require the finished run to have RESUMED at every open: exactly one channel request per open, and at least one
/// open. A run that restarted from the top asks again for the opens it had already made.
void checkResumed(const char* label) {
	const int32_t requests = runRequests();
	const int32_t opens = runOpens();
	if (opens == 0) {
		g_report.fail("LISTING %s made no open at all", label);
	}
	else if (requests != opens) {
		g_report.fail("LISTING %s made %d request(s) for %d open(s) -- an open was asked for again, so the run "
		              "restarted instead of resuming",
		              label, requests, opens);
	}
}

/// Begin the run for `step`. Call immediately BEFORE starting it: a prediction makes its first request inline.
void beginRun(ListingStep step) {
	g_listingStep = step;
	markCounters();
	g_itemsWhenRunBegan = Browser::listing.size();
	g_listingWait.restart();
	g_listingRunning = true;
}

/// End the stage, releasing the hold so nothing after it runs with its opens delayed.
void finishListingStage() {
	deluge_file_directory_set_latency_ms(0);
	g_listingRunning = false;
	g_listingStep = ListingStep::Finished;
}

/// The marker name of a listing step.
const char* listingStepName(ListingStep step) {
	switch (step) {
	case ListingStep::Fixture:
		return "fixture";
	case ListingStep::Reference:
		return "reference";
	case ListingStep::Predict:
		return "predict";
	case ListingStep::RetractUndone:
		return "retraction(undone)";
	case ListingStep::RetractKept:
		return "retraction(kept)";
	case ListingStep::BigFolder:
		return "big";
	case ListingStep::Fallback:
		return "fallback";
	case ListingStep::Create:
		return "create";
	case ListingStep::NewName:
		return "newname";
	case ListingStep::SlotName:
		return "slotname";
	case ListingStep::Variation:
		return "variation";
	case ListingStep::Unmount:
		return "unmount";
	case ListingStep::Mount:
		return "mount";
	case ListingStep::Finished:
		return "finished";
	}
	return "?";
}

/// One tick of the run in flight. @return Whether it has finished.
bool tickRun() {
	switch (g_listingStep) {
	case ListingStep::Predict:
	case ListingStep::RetractUndone:
	case ListingStep::RetractKept:
		// A prediction that suspended stays active until the load browser's tick finishes it.
		if (BrowserListingAbProbe::predicting()) {
			BrowserListingAbProbe::tick();
		}
		return !BrowserListingAbProbe::predicting();
	case ListingStep::NewName:
	case ListingStep::SlotName:
	case ListingStep::Variation:
		if (BrowserListingAbProbe::inProgress()) {
			BrowserListingAbProbe::tickSave();
		}
		return !BrowserListingAbProbe::inProgress();
	default:
		// Checked BEFORE the tick, so it observes the state a user would see between frames.
		if (g_itemsWhenRunBegan > 0 && BrowserListingAbProbe::inProgress() && Browser::listing.empty()) {
			g_sawBlankWhileSuspended = true;
		}
		if (BrowserListingAbProbe::inProgress()) {
			BrowserListingAbProbe::tick();
		}
		return !BrowserListingAbProbe::inProgress();
	}
}

/// Check the run that just finished, then start the next one.
void finishRun() {
	const ListingSnapshot got = takeListingSnapshot();
	switch (g_listingStep) {
	case ListingStep::Reference: {
		const int32_t deferrals = BrowserListingAbProbe::deferrals();
		printf("SP-LISTING reference entries=%zu opens=%d requests=%d deferrals=%d\n", got.names.size(), runOpens(),
		       runRequests(), deferrals);
		checkResumed("reference");
		if (runOpens() < 2) {
			g_report.fail("LISTING reference made only %d open(s) -- the re-read after the cull never happened",
			              runOpens());
		}
		// Each request is one UNKNOWN answer, and so one deferral. Deferrals beyond that are PENDING answers: an open
		// still in flight when asked again. None at all means the hold kept nothing pending and resuming from PENDING
		// went untested.
		if (deferrals <= runRequests()) {
			g_report.fail("LISTING reference deferred %d time(s) for %d request(s) -- no open was ever still pending "
			              "when asked again",
			              deferrals, runRequests());
		}
		if (!listsReferenceNames(got) || got.entered != "SONG000" || got.selected != 0) {
			g_report.fail("LISTING reference listed %s entered=%s sel=%d, wanted SONG000-008 entered=SONG000 sel=0",
			              joinNames(got).c_str(), got.entered.c_str(), got.selected);
		}
		// A prediction searches the list a listing leaves, as a keystroke does, so it runs straight after this one.
		beginRun(ListingStep::Predict);
		BrowserListingAbProbe::beginPrediction(kPredictDir, kPredictPrefix, std::nullopt);
		return;
	}

	case ListingStep::Predict:
		printf("SP-PREDICT text=%s selected=%d reads=%d requests=%d\n", got.entered.c_str(), got.selected, runOpens(),
		       runRequests());
		checkResumed("predict");
		if (got.entered != kPredictText || got.selected != kPredictSelected || runOpens() < kPredictMinReads) {
			g_report.fail("PREDICT text=%s selected=%d reads=%d, wanted %s selected=%d reads>=%d", got.entered.c_str(),
			              got.selected, runOpens(), kPredictText, kPredictSelected, kPredictMinReads);
		}
		// Only the pad-typing caller undoes. Its undo must happen even when the prediction fails on a LATER tick, long
		// after that caller returned true and moved on.
		beginRun(ListingStep::RetractUndone);
		BrowserListingAbProbe::beginPrediction(kPredictDir, kMissingPrefix,
		                                       static_cast<int32_t>(strlen(kMissingPrefix)) - 1);
		return;

	case ListingStep::RetractUndone: {
		const int32_t wanted = static_cast<int32_t>(strlen(kMissingPrefix)) - 1;
		printf("SP-PREDICT retraction undone editPos=%d wanted=%d reads=%d requests=%d\n",
		       BrowserListingAbProbe::editPos(), wanted, runOpens(), runRequests());
		checkResumed("retraction(undone)");
		if (BrowserListingAbProbe::editPos() != wanted) {
			g_report.fail("PREDICT the pad site's failure left editPos=%d, wanted %d", BrowserListingAbProbe::editPos(),
			              wanted);
		}
		beginRun(ListingStep::RetractKept);
		BrowserListingAbProbe::beginPrediction(kPredictDir, kMissingPrefix, std::nullopt);
		return;
	}

	case ListingStep::RetractKept: {
		const int32_t wanted = static_cast<int32_t>(strlen(kMissingPrefix));
		printf("SP-PREDICT retraction kept editPos=%d wanted=%d reads=%d requests=%d\n",
		       BrowserListingAbProbe::editPos(), wanted, runOpens(), runRequests());
		checkResumed("retraction(kept)");
		if (BrowserListingAbProbe::editPos() != wanted) {
			g_report.fail("PREDICT a non-pad failure moved editPos to %d, wanted %d", BrowserListingAbProbe::editPos(),
			              wanted);
		}
		printf("SP-PREDICT-SUMMARY runs=3\n");
		// Surviving the open at all is the property of the next run: >230 entries once panicked the snapshot arena on
		// open and bricked the device.
		beginRun(ListingStep::BigFolder);
		BrowserListingAbProbe::beginOpenListing(kBigDir, kListingStartAt);
		return;
	}

	case ListingStep::BigFolder:
		printf("SP-LISTING big entries=%d listed=%zu requests=%d deferrals=%d\n", kBigEntries, got.names.size(),
		       runRequests(), BrowserListingAbProbe::deferrals());
		checkResumed("big");
		if (!listsReferenceNames(got) || got.entered != "SONG000" || got.selected != 0) {
			g_report.fail("LISTING big listed %s entered=%s sel=%d, wanted SONG000-008 entered=SONG000 sel=0",
			              joinNames(got).c_str(), got.entered.c_str(), got.selected);
		}
		// The missing-folder fallback, landing on a directory big enough to CULL, entered WITH a search string. All
		// three matter. The fallback drops the search string, and dropping it without also resetting
		// catalogSearchDirection sends the cull into a search for a name that is no longer there. So this case covers
		// both halves: that the fallback happens at all, and that it does not take that fault with it.
		beginRun(ListingStep::Fallback);
		BrowserListingAbProbe::beginOpenListing("NOSUCHDIR", kListingStartAt, kBigDir);
		return;

	case ListingStep::Fallback:
		printf("SP-LISTING fallback dir=%s listed=%zu requests=%d deferrals=%d\n", got.dir.c_str(), got.names.size(),
		       runRequests(), BrowserListingAbProbe::deferrals());
		checkResumed("fallback");
		if (!deluge::string::caselessEquals(got.dir, kBigDir) || !listsReferenceNames(got)) {
			g_report.fail("LISTING fallback landed on dir=%s listing %s, wanted %s listing SONG000-008",
			              got.dir.c_str(), joinNames(got).c_str(), kBigDir);
		}
		// Now the same fallback against a default directory that does NOT exist, so it has to be created. After boot
		// the creation rides the channel's request, on the storage tier, with the open.
		(void)deluge::io::unlink(kMakeDir);
		if (deluge::io::Directory::open(kMakeDir).has_value()) {
			g_report.fail("LISTING fixture: %s still exists, the create case would test nothing", kMakeDir);
			finishListingStage();
			return;
		}
		beginRun(ListingStep::Create);
		BrowserListingAbProbe::beginOpenListing("NOSUCHDIR2", kListingStartAt, kMakeDir);
		return;

	case ListingStep::Create: {
		const bool exists = deluge::io::Directory::open(kMakeDir).has_value();
		printf("SP-LISTING create dir=%s exists=%d requests=%d deferrals=%d\n", got.dir.c_str(), exists ? 1 : 0,
		       runRequests(), BrowserListingAbProbe::deferrals());
		checkResumed("create");
		if (!exists || !deluge::string::caselessEquals(got.dir, kMakeDir) || !got.names.empty()) {
			g_report.fail("LISTING create: landed on %s listing %zu entries, %s exists=%d", got.dir.c_str(),
			              got.names.size(), kMakeDir, exists ? 1 : 0);
		}
		// A listing that finds NO files names a brand-new slot, and naming it reads the folder again (getUnusedSlot)
		// from INSIDE the listing. A deferral there must SUSPEND the listing, not fail it and not restart it --
		// `pickBrandNewName`'s `enteredText.empty()` guard is what stops a resumption naming twice.
		g_slotCallsBefore = Browser::unusedSlotCalls();
		beginRun(ListingStep::NewName);
		BrowserListingAbProbe::beginSaveListing(kEmptyDir);
		return;
	}

	case ListingStep::NewName:
		// slotCalls is reported, not asserted: a naming read that deferred and was then re-run is legitimately two
		// calls. It is here because it is what first exposed a restart, when an open count that reset on re-arm could
		// not see one.
		printf("SP-NEWNAME name=%s opens=%d requests=%d slotCalls=%d deferrals=%d\n", got.entered.c_str(), runOpens(),
		       runRequests(), Browser::unusedSlotCalls() - g_slotCallsBefore, BrowserListingAbProbe::deferrals());
		checkResumed("newname");
		if (got.entered != kNewName || runOpens() != kNewNameOpens) {
			g_report.fail("NEWNAME the save browser named %s in %d open(s), wanted %s in %d", got.entered.c_str(),
			              runOpens(), kNewName, kNewNameOpens);
		}
		// The same naming in a folder that already holds numbered songs, as a user saving a new song there sees it.
		buildSlotFixture();
		beginRun(ListingStep::SlotName);
		BrowserListingAbProbe::beginSaveListing(kSlotDir);
		return;

	case ListingStep::SlotName:
		printf("SP-SLOT dir=%s name=%s\n", kSlotDir, got.entered.c_str());
		checkResumed("slotname");
		if (got.entered != kSlotExpected) {
			g_report.fail("SLOT named %s, wanted %s -- an entry sorting after the search key stayed in the read, "
			              "and the slot was numbered from it",
			              got.entered.c_str(), kSlotExpected);
		}
		// Saving over a song whose family runs past the listing's window.
		buildVariationFixture();
		beginRun(ListingStep::Variation);
		BrowserListingAbProbe::beginSaveListing(kVariationDir, kVariationStartAt);
		return;

	case ListingStep::Variation:
		printf("SP-VARIATION dir=%s name=%s opens=%d\n", kVariationDir, got.entered.c_str(), runOpens());
		checkResumed("variation");
		if (got.entered != kVariationExpected) {
			g_report.fail("VARIATION saving over %s proposed %s, wanted %s -- the name's family was judged from the "
			              "listing's window, not the whole folder",
			              kVariationStartAt, got.entered.c_str(), kVariationExpected);
		}
		g_listingStep = ListingStep::Unmount;
		return;

	case ListingStep::Mount: {
		// One notice, not zero and not two. Zero is the hazard the mount generation exists for: a driver that mounts
		// silently leaves the filesystem mounted, and an edge detector that sampled a one-off mounted/unmounted
		// flag around its own mount call would skip the notification forever. Two is the other side of it -- both
		// initSD() and the tick surface noticing the same mount.
		const uint32_t notices = StorageManager::cardMountNotices() - g_mountNoticesBefore;
		printf("SP-LISTING mount listed=%zu notices=%u requests=%d deferrals=%d\n", got.names.size(), notices,
		       runRequests(), BrowserListingAbProbe::deferrals());
		checkResumed("mount");
		if (!listsReferenceNames(got)) {
			g_report.fail("LISTING mount: listed %s from an unmounted card, wanted SONG000-008",
			              joinNames(got).c_str());
		}
		if (notices != 1) {
			g_report.fail("LISTING mount: the mount edge fired %u times, wanted exactly 1", notices);
		}
		if (g_sawBlankWhileSuspended) {
			g_report.fail("LISTING a suspended listing blanked the folder it was replacing");
		}
		printf("SP-LISTING-SUMMARY runs=%d big=%d blanked=%d\n", g_listingRuns, kBigEntries,
		       g_sawBlankWhileSuspended ? 1 : 0);
		finishListingStage();
		return;
	}

	case ListingStep::Fixture:
	case ListingStep::Unmount:
	case ListingStep::Finished:
		finishListingStage();
		return;
	}
}

void runListingTick() {
	if (g_listingRunning) {
		const bool finished = tickRun();
		switch (g_listingWait.poll(finished)) {
		case WaitState::Pending:
			return; // still waiting on the channel; the tick surface runs it again
		case WaitState::Expired:
			printf("SP-LISTING-WEDGED step=%s\n", listingStepName(g_listingStep));
			finishListingStage();
			return;
		case WaitState::Met:
			break;
		}
		g_listingRunning = false;
		g_listingRuns++;
		finishRun();
		return;
	}

	switch (g_listingStep) {
	case ListingStep::Fixture:
		// Every fixture up front: the prediction runs straight after the reference listing and searches BIGLIST.
		if (!buildFixtureDir(kListingDir, kListingEntries) || !buildFixtureDir(kEmptyDir, 0)
		    || !buildFixtureDir(kBigDir, kBigEntries)) {
			finishListingStage();
			return;
		}
		deluge_file_directory_set_latency_ms(kDirectoryHoldMs);
		beginRun(ListingStep::Reference);
		BrowserListingAbProbe::beginOpenListing(kListingDir, kListingStartAt);
		return;

	case ListingStep::Unmount:
		// Now with the filesystem UNMOUNTED. Mounting is real card I/O, so it belongs to the channel's driver, not to
		// StorageManager::initSD() on the interaction tier. The listing has to succeed anyway, and -- the half that is
		// invisible in its result -- the unmounted->mounted edge has to reach firstCardRead() exactly once, even though
		// nothing in C++ did the mounting.
		g_mountNoticesBefore = StorageManager::cardMountNotices();
		deluge_efatfs_unmount();
		beginRun(ListingStep::Mount);
		BrowserListingAbProbe::beginOpenListing(kListingDir, kListingStartAt);
		return;

	default:
		return;
	}
}

// ---- Acquire stage -------------------------------------------------------

/// Write a real, loadable synth preset to `path` by round-tripping the SAME production path a
/// "new synth" gesture and a preset save use -- StorageManager::createNewInstrument() +
/// SoundInstrument::setupAsBlankSynth(), then Output::writeToFile() -- rather than hand-writing an
/// XML stub.
///
/// A minimal `<sound></sound>` with no param-collection tags at all is not a shape any real preset
/// takes: nothing in it ever calls ENSURE_PARAM_MANAGER_EXISTS (sound.cpp), so
/// loadInstrumentFromFile finds no backed-up ParamManager, takes its FILE_CORRUPTED/delete cleanup
/// path (storage_manager.cpp, `paramManagersMissing`), and segfaults freeing the Instrument -- a
/// real bug, outside this stage's subject. Building the fixture from a real Instrument sidesteps it
/// and is more representative of what the acquisition walk actually reads on a card.
///
/// The helper Instrument is deliberately leaked: it is never added to currentSong (no addOutput
/// call), so nothing else ever scans it, and this is a short-lived test process.
bool writeBlankSynthPresetFile(const char* path) {
	ParamManagerForTimeline paramManager;
	Instrument* instrument = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
	if (instrument == nullptr) {
		return false;
	}
	static_cast<SoundInstrument*>(instrument)->setupAsBlankSynth(&paramManager, false);
	currentSong->live.param_backup.backUp(*instrument, nullptr, &paramManager, true);

	Error error = StorageManager::createXMLFile(path, smSerializer, /*mayOverwrite=*/true, /*displayErrors=*/false);
	if (error != Error::NONE) {
		return false;
	}
	instrument->writeToFile(nullptr, currentSong);
	error = GetSerializer().closeFileAfterWriting(path, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n", "\n</sound>\n");
	return error == Error::NONE;
}

/// Create a directory of `count` real synth presets named `namePrefix00.XML`, `namePrefix01.XML`, etc. Mirrors
/// buildFixtureDir(), which writes SONG xml -- a synth preset's root tag is "sound"
/// (`StorageManager::instrumentDocumentTags` (`storage_manager.cpp`)), and a file whose root tag is wrong fails to
/// load, which would make every acquisition here fail identically on both legs and the comparison pass while covering
/// nothing.
///
/// `namePrefix` must differ between the top-level directory and any subfolder placed under it:
/// `Browser::deleteFolderAndDuplicateItems` drops a file whose display name collides with another
/// entry already seen, so two directories both handing out "PRESET00" would make the recursive
/// descent this stage exists to prove silently lose an entry instead of genuinely finding a nested
/// one.
bool buildPresetFixture(const char* dir, const char* namePrefix, int32_t count) {
	(void)deluge::io::mkdir(dir);
	for (int32_t i = 0; i < count; i++) {
		char path[64];
		snprintf(path, sizeof(path), "%s/%s%02d.XML", dir, namePrefix, static_cast<int>(i));
		auto existing = deluge::io::File::open(path, DELUGE_FILE_READ);
		if (existing.has_value()) {
			(void)existing->close();
			continue; // already present from a previous run
		}
		if (!writeBlankSynthPresetFile(path)) {
			g_report.fail("ACQUIRE could not write preset fixture %s", path);
			return false;
		}
	}
	auto opened = deluge::io::Directory::open(dir);
	if (!opened.has_value()) {
		g_report.fail("ACQUIRE could not open fixture %s", dir);
		return false;
	}
	int32_t counted = 0;
	while (true) {
		auto entry = opened->read();
		if (!entry.has_value() || !entry->has_value()) {
			break;
		}
		if ((*entry)->name[0] != '.') {
			counted++;
		}
	}
	if (counted < count) {
		g_report.fail("ACQUIRE fixture %s has %d entries, needs %d", dir, counted, count);
		return false;
	}
	return true;
}

// Drives the REAL gesture entry point that acquires an instrument -- ArrangerView::
// beginNewInstrumentAcquisition() -- which is the only thing that exercises the Unlaunched search's
// descent into subfolders. The gesture only STARTS an acquisition, whose walk advances on later
// ticks, so every step that reads a gesture's result is split into a starting state and a `*Check`
// state after it -- reading in the SAME tick as the gesture would see the state before it, not a race
// so much as a guarantee that the walk has not run yet.
//
// The recursive descent (`PresetWalk::stepScanFiles`, then `PresetWalk::stepDescend` in `gui/ui/load/preset_walk.cpp`;
// main's `LoadInstrumentPresetUI::findAnUnlaunchedPresetIncludingWithinSubfolders` in
// `origin/main:src/deluge/gui/ui/load/load_instrument_preset_ui.cpp`) is only reached once the TOP LEVEL is exhausted
// -- a preset sitting at the top level is always returned first, however many subfolders sit alongside it. So the
// fixture keeps exactly ONE top-level preset: Reference acquires and releases it (still top-level), Converted acquires
// it again and keeps it (top-level now permanently empty), and every acquisition from AcquireStep::Nested onward MUST
// descend into SYNTHS/NESTED to find anything at all. `AcquireStep::NestedCheck` asserts the acquired name is a nested
// one, which is the only way to prove the walk actually descended rather than merely that some acquisition happened to
// succeed.
enum class AcquireStep : uint8_t {
	Fixture,
	Reference,
	ReferenceCheck,
	Converted,
	ConvertedCheck,
	Nested,
	NestedCheck,
	Coalesce,
	CoalesceCheck,
	NonAudio,
	NonAudioCheck,
	ViewNavigate,
	ViewNavigateCheck,
	ViewChangeTypeCV,
	ViewChangeTypeCVCheck,
	ViewChangeTypeSynth,
	ViewChangeTypeSynthCheck,
	SessionChangeTypeCV,
	SessionChangeTypeCVCheck,
	SessionChangeTypeSynth,
	SessionChangeTypeSynthCheck,
	SessionNewTrack,
	SessionNewTrackCheck,
	SessionNavigate,
	SessionNavigateCheck,
	SessionNewTrackEnter,
	SessionNewTrackEnterCheck,
	ViewNewInstrument,
	ViewNewInstrumentCheck,
	ArrangerAuditionPad,
	ArrangerAuditionPadCheck,
	ArrangerAuditionRelease,
	ArrangerAuditionReleaseCheck,
	Finished
};
AcquireStep g_acquireStep = AcquireStep::Fixture;

// The INSTRUMENT folder, not a song folder: the Unlaunched search (PresetWalk) reads
// getInstrumentFolder(outputType), which is "SYNTHS". BIGLIST holds song XML and would make every
// acquisition fail identically on both legs -- a gate comparing two failures. Pinned against drift
// by AcquireStep::Fixture, which compares this literal to getInstrumentFolder(OutputType::SYNTH)
// directly rather than trusting the two to stay in sync silently.
constexpr const char* kAcqDir = "SYNTHS";
constexpr const char* kAcqSubDir = "SYNTHS/NESTED";
// Exactly one: Reference+Converted consume it (see the recursive-descent doc above), so the top
// level is provably empty by the time Nested and Coalesce run.
constexpr int32_t kAcqTopLevelCount = 1;
// One for AcquireStep::Nested's proof, three more for Coalesce's three gestures, one each for the
// four dispatching View/Session gestures further down, one for the audition-pad press that closes
// the stage, plus spares -- none of those assert identity, but running the folder dry would make
// their gestures fail silently instead of exercising the walk, and a silent failure is exactly what
// their outcome assertions are there to catch.
constexpr int32_t kAcqNestedCount = 14;
// buildPresetFixture() names files "<prefix><NN>.XML"; kAcqTopLevelCount == 1 makes this the only
// top-level name there is, so it can be asserted absolutely rather than merely checked non-empty.
constexpr const char* kAcqTopLevelName = "PRESET00";
// What buildPresetFixture() names SYNTHS/NESTED's first entry -- the recursive descent's target.
// Distinct from "PRESET..." on purpose: Browser::deleteFolderAndDuplicateItems drops a file whose
// display name collides with one already seen, so reusing the top-level names here would make
// AcquireStep::Nested's find silently skip the very entries recursion is supposed to prove reachable.
constexpr const char* kAcqNestedFirstName = "NESTED00";
// The row the gesture is pressed on. `beginNewInstrumentAcquisition` clamps this into
// [-arrangementYScroll-1, -arrangementYScroll+getNumOutputs()] and stores the CLAMPED value back
// into `yPressedEffective` before it ever indexes `outputsOnScreen` -- arrangementYScroll is not 0
// by the time this stage runs (the arranger view auto-scrolls as outputs are added by earlier
// gestures in this same stage), so the row actually written can differ from this one. Read back via
// `arrangerView.yPressedEffective`, not this constant, for exactly that reason.
constexpr int32_t kAcqRow = 0;
// Read from the production counter (deluge::gui::PresetAcquirer::acquisitionsRun()): it counts ops
// that actually RUN, not dispatch attempts.
int32_t acqDispatches() {
	return deluge::gui::PresetAcquirer::acquisitionsRun();
}
int32_t g_acqLoads = 0;          // acquisition gestures that actually ran
std::string g_acqReferenceName;  // the instrument the reference gesture settled on
int32_t g_acqCoalesceBefore = 0; // PresetAcquirer::acquisitionsRun() sampled before Coalesce's 3 gestures
int32_t g_acqNonAudioBefore = 0; // PresetAcquirer::acquisitionsRun() sampled before NonAudio's CV switch

// The boot song's session InstrumentClip -- View::changeOutputType() and
// View::navigateThroughPresetsForInstrumentClip() act on a Clip, not an Output row,
// so the arranger's outputsOnScreen rows above cannot drive them at all. setupBlankSong() (deluge.cpp)
// calls Song::ensureAtLeastOneSessionClip() before this scenario ever runs, so a session Clip -- with
// a real SYNTH Instrument, dirPath "SYNTHS" -- already exists by the time AcquireStep::ViewNavigate
// reads it back via getCurrentInstrumentClip().
InstrumentClip* g_viewClip = nullptr;
int32_t g_acqViewBefore = 0;       // PresetAcquirer::acquisitionsRun() sampled before each View gesture below
std::string g_acqViewNameBefore{}; // g_viewClip->output's name, sampled before ViewNavigate dispatches

// The empty-pad new-track gesture (AcquireStep::SessionNewTrack). The pad has to be one with no clip
// on it: the boot song holds a single session clip at index 0 and songViewYScroll is forced to 0, so
// any row past the first is empty.
constexpr int32_t kAcqNewTrackX = 0;
constexpr int32_t kAcqNewTrackY = 3;
int32_t g_acqNewTrackClipsBefore = 0; // sessionClips size sampled before the gesture dispatches
// What that gesture created. AcquireStep::SessionNavigate drives its Grid gesture on THIS clip rather
// than the boot one: its Instrument comes from SYNTHS/NESTED, the only folder here with enough entries
// for a one-step navigation to land somewhere else (see that step's doc).
Clip* g_acqNewTrackClip = nullptr;

// Where AcquireStep::SessionNewTrackEnter presses. Any grid cell whose section maps in range does:
// the gesture creates its own track, so nothing has to already be at these coordinates.
constexpr int32_t kAcqEnterX = 1;
constexpr int32_t kAcqEnterY = kGridHeight - 1;

// The arranger row AcquireStep::ArrangerAuditionPad presses on. Chosen at run time rather than pinned:
// by the time that step runs, every gesture above has placed an Output on some row, and which rows are
// left empty depends on arrangementYScroll. -1 means none were, which that step reports as a failure
// rather than skipping quietly.
int32_t g_acqAuditionRow = -1;

/// The instrument name an acquisition settled on, or "" if it failed. Reads the Output's name
/// rather than any FileItem -- a FileItem does not survive emptyFileItems().
std::string acquiredName(Output* output) {
	return (output != nullptr) ? output->name : std::string{};
}

/// Dispatch the acquisition gesture on row `kAcqRow`. Does NOT read back the result -- the op it
/// dispatches has not run by the time this returns (see the doc above AcquireStep). Callers read the
/// outcome via currentAcquiredName() from their step's own `*Check` state, one tick later.
void dispatchAcquisitionGesture() {
	BrowserListingAbProbe::beginNewInstrumentAcquisition(kAcqRow);
}

/// Whether @p step reads a dispatched gesture's outcome, and so must wait for its acquisition to end: a change-type
/// or navigate is walked and loaded by InstrumentLoad on the interaction tier over several ticks.
bool readsAcquisitionOutcome(AcquireStep step) {
	switch (step) {
	case AcquireStep::ReferenceCheck:
	case AcquireStep::ConvertedCheck:
	case AcquireStep::NestedCheck:
	case AcquireStep::CoalesceCheck:
	case AcquireStep::NonAudioCheck:
	case AcquireStep::ViewNavigateCheck:
	case AcquireStep::ViewChangeTypeCVCheck:
	case AcquireStep::ViewChangeTypeSynthCheck:
	case AcquireStep::SessionChangeTypeCVCheck:
	case AcquireStep::SessionChangeTypeSynthCheck:
	case AcquireStep::SessionNewTrackCheck:
	case AcquireStep::SessionNavigateCheck:
	case AcquireStep::SessionNewTrackEnterCheck:
	case AcquireStep::ViewNewInstrumentCheck:
	case AcquireStep::ArrangerAuditionPadCheck:
	case AcquireStep::ArrangerAuditionReleaseCheck:
		return true;
	default:
		return false;
	}
}

/// The row's current Output name, or "" if none. Reads back through `arrangerView.yPressedEffective`
/// (see `kAcqRow`'s doc) -- exactly what the real pad handler reads after a completed acquisition.
std::string currentAcquiredName() {
	return acquiredName(arrangerView.outputsOnScreen[arrangerView.yPressedEffective]);
}

/// Undo the acquisition gesture's `addOutput`, so the SAME preset is available to the next gesture
/// on the same row.
///
/// Without this, `Availability::INSTRUMENT_UNUSED` (createNewInstrument's own filter,
/// arranger_view.cpp) excludes whatever the last gesture settled on from the very next search: two
/// gestures in a row always land on two DIFFERENT presets, never the same one twice. Left alone,
/// AcquireStep::Converted would be comparing a DIFFERENT question ("what's the next unused preset
/// after PRESET00?") against the reference's, not the same question asked twice through a different
/// backing -- which is what this stage exists to check.
void releaseAcquiredInstrument() {
	Output* acquired = arrangerView.outputsOnScreen[arrangerView.yPressedEffective];
	if (acquired == nullptr) {
		return;
	}
	arrangerView.outputsOnScreen[arrangerView.yPressedEffective] = nullptr;
	currentSong->deleteOutputThatIsInMainList(acquired);
}

void runAcquireTick() {
	if (readsAcquisitionOutcome(g_acquireStep) && deluge::gui::presetAcquirer.inFlight()) {
		return; // the gesture's acquisition has not ended yet
	}
	switch (g_acquireStep) {
	case AcquireStep::Fixture: {
		// The duplicated "SYNTHS" literal (kAcqDir), pinned against the two silently drifting apart.
		if (std::string{kAcqDir} != getInstrumentFolder(OutputType::SYNTH)) {
			g_report.fail("ACQUIRE kAcqDir=%s no longer matches getInstrumentFolder(SYNTH)=%s", kAcqDir,
			              getInstrumentFolder(OutputType::SYNTH));
		}
		// One top-level preset, and a nested folder holding several more: see the recursive-descent
		// doc above AcquireStep's declaration for why the counts are exactly this shape.
		// Each fixture builder reports its own failure.
		(void)(buildPresetFixture(kAcqDir, "PRESET", kAcqTopLevelCount)
		       && buildPresetFixture(kAcqSubDir, "NESTED", kAcqNestedCount));
		g_acquireStep = AcquireStep::Reference;
		break;
	}
	case AcquireStep::Reference: {
		dispatchAcquisitionGesture();
		g_acquireStep = AcquireStep::ReferenceCheck;
		break;
	}
	case AcquireStep::ReferenceCheck: {
		g_acqReferenceName = currentAcquiredName();
		printf("SP-ACQUIRE reference name=%s\n", g_acqReferenceName.c_str());
		if (g_acqReferenceName.empty()) {
			g_report.fail("ACQUIRE reference acquired nothing -- the stage would compare two failures");
		}
		else {
			// Pinned absolutely, not just non-empty: with exactly one top-level preset, the walk has
			// only one possible correct answer here, and asserting it is what catches a change that
			// alters the acquired preset: AcquireStep::Converted below only compares the walk with
			// itself, so it cannot see one.
			if (g_acqReferenceName != kAcqTopLevelName) {
				g_report.fail("ACQUIRE reference acquired %s, expected the top-level preset %s",
				              g_acqReferenceName.c_str(), kAcqTopLevelName);
			}
			// Release it so AcquireStep::Converted asks the SAME question the reference did, rather
			// than the next one along -- see releaseAcquiredInstrument's doc.
			releaseAcquiredInstrument();
		}
		g_acquireStep = AcquireStep::Converted;
		break;
	}
	case AcquireStep::Converted: {
		// Re-run the SAME gesture in the SAME process and require the SAME instrument. This can only
		// detect in-process NONDETERMINISM: both calls run identical code in the identical binary, so
		// this pair alone proves nothing about which backing served the walk. The absolute pin on
		// the reference's answer above is what ties the walk to the fixture.
		dispatchAcquisitionGesture();
		g_acqLoads++;
		g_acquireStep = AcquireStep::ConvertedCheck;
		break;
	}
	case AcquireStep::ConvertedCheck: {
		const std::string name = currentAcquiredName();
		printf("SP-ACQUIRE converted name=%s dispatches=%d\n", name.c_str(), acqDispatches());
		if (name != g_acqReferenceName) {
			g_report.fail("ACQUIRE converted acquired %s, reference acquired %s", name.c_str(),
			              g_acqReferenceName.c_str());
		}
		// Deliberately NOT released: the top-level preset is now permanently consumed, so every
		// acquisition from here on must descend into SYNTHS/NESTED to find anything at all.
		g_acquireStep = AcquireStep::Nested;
		break;
	}
	case AcquireStep::Nested: {
		// The top level is now empty (Reference released, but Converted kept, the one preset there
		// ever was), so the Unlaunched search (PresetWalk) MUST descend into a subfolder to find
		// anything -- the descent this whole stage exists to cover.
		dispatchAcquisitionGesture();
		g_acqLoads++;
		g_acquireStep = AcquireStep::NestedCheck;
		break;
	}
	case AcquireStep::NestedCheck: {
		// Asserting the exact nested name is what proves the walk actually descended, rather than
		// merely that some acquisition happened to succeed.
		const std::string name = currentAcquiredName();
		printf("SP-ACQUIRE nested name=%s\n", name.c_str());
		if (name != kAcqNestedFirstName) {
			g_report.fail("ACQUIRE acquisition did not descend into the subfolder: got %s, expected %s", name.c_str(),
			              kAcqNestedFirstName);
		}
		g_acquireStep = AcquireStep::Coalesce;
		break;
	}
	case AcquireStep::Coalesce: {
		// Three gestures with no tick between them: InstrumentLoad's coalescer_ (a LatestWins) is
		// single-flight, so the second and third `request()`s land while the first op is still
		// in-flight and only update its latest-wins slot rather than dispatching a NEW op --
		// coalescing them onto (at most) one actual run. "loads" is read from the production
		// counter (deluge::gui::PresetAcquirer::acquisitionsRun()) on CoalesceCheck, one tick after
		// this dispatches all three -- reading it here, in the same tick, would always see a delta of
		// 0 (none of the three has run yet regardless of whether coalescing happened), which would
		// make this check pass vacuously rather than for the reason it names.
		g_acqCoalesceBefore = acqDispatches();
		constexpr int32_t kCoalesceGestures = 3;
		for (int32_t i = 0; i < kCoalesceGestures; ++i) {
			dispatchAcquisitionGesture();
			g_acqLoads++;
		}
		g_acquireStep = AcquireStep::CoalesceCheck;
		break;
	}
	case AcquireStep::CoalesceCheck: {
		constexpr int32_t kCoalesceGestures = 3;
		const int32_t loads = acqDispatches() - g_acqCoalesceBefore;
		printf("SP-ACQUIRE coalesce gestures=%d loads=%d\n", kCoalesceGestures, loads);
		// Both bounds matter: an upper bound alone would let `loads=0` (nothing ran at all -- the
		// dispatch mechanism silently broken) pass as "fewer than 3", same vacuous-pass shape as the
		// NonAudio bug below. The lower bound requires that SOMETHING actually completed.
		if (loads < 1 || loads >= kCoalesceGestures) {
			g_report.fail("ACQUIRE coalescing produced %d load(s) for %d gesture(s) -- expected 1..%d", loads,
			              kCoalesceGestures, kCoalesceGestures - 1);
		}
		g_acquireStep = AcquireStep::NonAudio;
		break;
	}
	case AcquireStep::NonAudio: {
		// The MIDI/CV fast path: changeOutputType() must call
		// completeChangeOutputType() INLINE for CV/MIDI rather than dispatching, so no card is read
		// and no storage op runs at all. Drives the REAL ArrangerView gesture on the row Coalesce
		// just left a SYNTH Output on -- not Song::getNonAudioInstrumentToSwitchTo() directly, which
		// changeOutputType() never calls, and so would prove nothing about this split.
		//
		// The Output ending up CV is readable in this same tick (changeOutputType()'s synchronous arm
		// really does run to completion inline), but PresetAcquirer::acquisitionsRun() is not: if
		// changeOutputType() ever regressed to dispatching on this arm, the op would only be
		// ENQUEUED by the time this tick's read ran, and the delta would still read 0 -- passing for
		// the wrong reason, the same same-tick trap the rest of this stage avoids. So the
		// counter is read one tick later, in NonAudioCheck, like every other dispatched gesture here.
		g_acqNonAudioBefore = acqDispatches();
		BrowserListingAbProbe::changeOutputType(OutputType::CV);
		g_acquireStep = AcquireStep::NonAudioCheck;
		break;
	}
	case AcquireStep::NonAudioCheck: {
		const int32_t dispatched = acqDispatches() - g_acqNonAudioBefore;
		printf("SP-ACQUIRE nonaudio dispatches=%d\n", dispatched);
		if (dispatched != 0) {
			g_report.fail("ACQUIRE a CV switch dispatched a storage op; it reads no card");
		}
		g_acquireStep = AcquireStep::ViewNavigate;
		break;
	}
	case AcquireStep::ViewNavigate: {
		// View's Synth/Kit preset-navigation dispatch, driven on the boot song's
		// session InstrumentClip -- see g_viewClip's doc above for why this can't run through any
		// arranger row. Reuses the SYNTHS fixture the steps above already built; the navigation walk
		// reads only the top-level folder (it does not recurse into NESTED), so nothing new needs
		// building. ViewNavigateCheck asserts a REAL outcome (the clip's Output actually changed),
		// not just that an op ran -- a dispatch-count-only check would pass identically with
		// PresetConsumer::ViewNavigateClipPreset's switch arm still an empty `break;`.
		g_viewClip = getCurrentInstrumentClip();
		if (g_viewClip == nullptr || g_viewClip->output == nullptr) {
			g_report.fail("ACQUIRE no current InstrumentClip to drive View's gestures with");
			g_acquireStep = AcquireStep::Finished;
			break;
		}
		g_acqViewNameBefore = acquiredName(g_viewClip->output);
		g_acqViewBefore = acqDispatches();
		BrowserListingAbProbe::navigateThroughPresetsForInstrumentClip(g_viewClip, 1);
		g_acquireStep = AcquireStep::ViewNavigateCheck;
		break;
	}
	case AcquireStep::ViewNavigateCheck: {
		const int32_t dispatched = acqDispatches() - g_acqViewBefore;
		const std::string nameAfter = acquiredName(g_viewClip->output);
		printf("SP-ACQUIRE view-navigate dispatches=%d before=%s after=%s\n", dispatched, g_acqViewNameBefore.c_str(),
		       nameAfter.c_str());
		if (dispatched != 1) {
			g_report.fail("ACQUIRE View::navigateThroughPresetsForInstrumentClip's Synth/Kit arm ran "
			              "%d op(s), expected 1",
			              dispatched);
		}
		// The real outcome: the boot clip's Output ("0") does not match anything in the fixture, so a
		// working ViewNavigateClipPreset arm MUST land on the top-level PRESET00 -- proving
		// completeNavigateThroughPresetsForInstrumentClip() actually ran the swap, not merely that the
		// op executed.
		if (nameAfter == g_acqViewNameBefore) {
			g_report.fail("ACQUIRE navigate did not change the clip's Output -- "
			              "ViewNavigateClipPreset's switch arm may not be wired");
		}
		g_acquireStep = AcquireStep::ViewChangeTypeCV;
		break;
	}
	case AcquireStep::ViewChangeTypeCV: {
		// The MIDI/CV fast path, for View this time: changeOutputType() must call
		// completeChangeOutputType() INLINE for CV/MIDI, so the bool it returns is a real synchronous
		// answer (its callers use it to decide whether to beep) and no card is read. Readable in the
		// SAME tick, unlike every dispatched gesture above -- see AcquireStep::NonAudio's doc for why
		// that's legitimate only for the synchronous arm.
		g_acqViewBefore = acqDispatches();
		const bool ok = BrowserListingAbProbe::changeOutputType(g_viewClip, OutputType::CV);
		printf("SP-ACQUIRE view-changetype-cv ok=%d type=%d\n", ok ? 1 : 0, static_cast<int>(g_viewClip->output->type));
		if (!ok || g_viewClip->output->type != OutputType::CV) {
			g_report.fail("ACQUIRE View::changeOutputType(CV) did not complete synchronously");
		}
		g_acquireStep = AcquireStep::ViewChangeTypeCVCheck;
		break;
	}
	case AcquireStep::ViewChangeTypeCVCheck: {
		const int32_t dispatched = acqDispatches() - g_acqViewBefore;
		printf("SP-ACQUIRE view-changetype-cv dispatches=%d\n", dispatched);
		if (dispatched != 0) {
			g_report.fail("ACQUIRE View::changeOutputType(CV) dispatched a storage op; it reads no card");
		}
		g_acquireStep = AcquireStep::ViewChangeTypeSynth;
		break;
	}
	case AcquireStep::ViewChangeTypeSynth: {
		// The Synth/Kit dispatch arm again, this time via changeOutputType() (CV -> SYNTH) rather than
		// navigate -- proves PresetConsumer::ViewChangeType's switch arm (preset_acquirer.cpp)
		// is actually WIRED to View::completeChangeOutputTypeFor(), asserted by the REAL outcome below
		// (the clip really becomes SYNTH), not merely a nonzero dispatch count -- a dispatch-count-only
		// check would pass identically with the switch arm still an empty `break;`.
		//
		// Targets SYNTH, not KIT: SYNTH reuses the SYNTHS fixture the steps above already proved
		// correct (a real, loadable preset written via the production save path). A KIT preset needs
		// its own from-scratch fixture writer (Kit's XML root tag and blank-instrument setup differ
		// from SoundInstrument's, and writeBlankSynthPresetFile()'s doc above already records ONE
		// real crash this stage found from getting that shape subtly wrong for Synth) -- building and
		// proving a second one correct adds risk without adding proof. SYNTH and KIT share the exact
		// same code path here (View::changeOutputType() branches only on MIDI/CV vs everything else),
		// so this is not a narrower proof, just a safer one. Recorded here rather than silently
		// substituted.
		g_acqViewBefore = acqDispatches();
		BrowserListingAbProbe::changeOutputType(g_viewClip, OutputType::SYNTH);
		g_acquireStep = AcquireStep::ViewChangeTypeSynthCheck;
		break;
	}
	case AcquireStep::ViewChangeTypeSynthCheck: {
		const int32_t dispatched = acqDispatches() - g_acqViewBefore;
		const OutputType typeAfter = g_viewClip->output->type;
		printf("SP-ACQUIRE view-changetype-synth dispatches=%d type=%d\n", dispatched, static_cast<int>(typeAfter));
		if (dispatched != 1) {
			g_report.fail("ACQUIRE View::changeOutputType(SYNTH)'s Synth/Kit arm ran %d op(s), expected 1", dispatched);
		}
		if (typeAfter != OutputType::SYNTH) {
			g_report.fail("ACQUIRE clip did not actually become SYNTH -- "
			              "ViewChangeType's switch arm may not be wired");
		}
		g_acquireStep = AcquireStep::SessionChangeTypeCV;
		break;
	}
	case AcquireStep::SessionChangeTypeCV: {
		// The MIDI/CV fast path for SessionView's Grid output-type button: it must
		// call completeChangeOutputType() INLINE, reading no card. Readable in the SAME tick precisely
		// because it is the synchronous arm -- see AcquireStep::NonAudio's doc.
		if (!BrowserListingAbProbe::aimGridPressAt(g_viewClip)) {
			g_report.fail("ACQUIRE grid coordinates do not resolve back to the session clip");
			g_acquireStep = AcquireStep::Finished;
			break;
		}
		g_acqViewBefore = acqDispatches();
		BrowserListingAbProbe::sessionButtonChangeOutputType(deluge::hid::button::CV);
		printf("SP-ACQUIRE session-changetype-cv type=%d\n", static_cast<int>(g_viewClip->output->type));
		if (g_viewClip->output->type != OutputType::CV) {
			g_report.fail("ACQUIRE SessionView's Grid changeOutputType(CV) did not complete synchronously");
		}
		g_acquireStep = AcquireStep::SessionChangeTypeCVCheck;
		break;
	}
	case AcquireStep::SessionChangeTypeCVCheck: {
		const int32_t dispatched = acqDispatches() - g_acqViewBefore;
		printf("SP-ACQUIRE session-changetype-cv dispatches=%d\n", dispatched);
		if (dispatched != 0) {
			g_report.fail("ACQUIRE a CV switch dispatched a storage op; it reads no card");
		}
		g_acquireStep = AcquireStep::SessionChangeTypeSynth;
		break;
	}
	case AcquireStep::SessionChangeTypeSynth: {
		// CV -> SYNTH, so the type really does change and an unwired SessionChangeType arm leaves the
		// clip on CV. SYNTH rather than KIT for the same reason AcquireStep::ViewChangeTypeSynth gives:
		// the two share this code path exactly, and only SYNTH has a fixture proven safe to load.
		if (!BrowserListingAbProbe::aimGridPressAt(g_viewClip)) {
			g_report.fail("ACQUIRE grid coordinates do not resolve back to the session clip");
			g_acquireStep = AcquireStep::Finished;
			break;
		}
		g_acqViewBefore = acqDispatches();
		BrowserListingAbProbe::sessionButtonChangeOutputType(deluge::hid::button::SYNTH);
		g_acquireStep = AcquireStep::SessionChangeTypeSynthCheck;
		break;
	}
	case AcquireStep::SessionChangeTypeSynthCheck: {
		const int32_t dispatched = acqDispatches() - g_acqViewBefore;
		const OutputType typeAfter = g_viewClip->output->type;
		printf("SP-ACQUIRE session-changetype-synth dispatches=%d type=%d\n", dispatched, static_cast<int>(typeAfter));
		if (dispatched != 1) {
			g_report.fail("ACQUIRE SessionView's Grid changeOutputType(SYNTH) ran %d op(s), expected 1", dispatched);
		}
		if (typeAfter != OutputType::SYNTH) {
			g_report.fail("ACQUIRE clip did not actually become SYNTH -- "
			              "SessionChangeType's switch arm may not be wired");
		}
		g_acquireStep = AcquireStep::SessionNewTrack;
		break;
	}
	case AcquireStep::SessionNewTrack: {
		// The empty-pad "create a clip here" gesture, in Rows layout, driven through the REAL
		// padAction() -- the riskiest of these gestures, since createNewTrackForInstrumentClip()'s
		// bool answer feeds three different abandon paths. Those are synchronous; what defers is the
		// gesture ABOVE them, so this drives the gesture.
		g_acqNewTrackClipsBefore = std::ssize(currentSong->live.clips.session_clips);
		g_acqViewBefore = acqDispatches();
		BrowserListingAbProbe::pressEmptyPad(kAcqNewTrackX, kAcqNewTrackY);
		// Nothing may have been created yet: the op is only ENQUEUED here.
		if (std::ssize(currentSong->live.clips.session_clips) != g_acqNewTrackClipsBefore) {
			g_report.fail("ACQUIRE the empty-pad gesture created a clip synchronously; it reads the card");
		}
		g_acquireStep = AcquireStep::SessionNewTrackCheck;
		break;
	}
	case AcquireStep::SessionNewTrackCheck: {
		const int32_t dispatched = acqDispatches() - g_acqViewBefore;
		const int32_t added =
		    static_cast<int32_t>(std::ssize(currentSong->live.clips.session_clips)) - g_acqNewTrackClipsBefore;
		printf("SP-ACQUIRE session-newtrack dispatches=%d clipsAdded=%d uiMode=%d\n", dispatched, added,
		       static_cast<int>(currentUIMode));
		if (dispatched != 1) {
			g_report.fail("ACQUIRE the empty-pad gesture ran %d op(s), expected 1", dispatched);
		}
		// The real outcome: a clip that did not exist before now does, with an Instrument loaded off
		// the card. An unwired SessionNewTrack arm dispatches and counts identically but adds nothing.
		if (added != 1) {
			g_report.fail("ACQUIRE the empty-pad gesture added %d session clip(s), expected 1 -- "
			              "SessionNewTrack's switch arm may not be wired",
			              added);
		}
		else {
			Clip* created =
			    currentSong->live.clips.session_clips[std::ssize(currentSong->live.clips.session_clips) - 1];
			g_acqNewTrackClip = created;
			const std::string name = acquiredName(created->output);
			printf("SP-ACQUIRE session-newtrack name=%s\n", name.c_str());
			if (created->output == nullptr || created->output->type != OutputType::SYNTH || name.empty()) {
				g_report.fail("ACQUIRE the created clip has no SYNTH Instrument from the fixture");
			}
		}
		// The gesture's own tail, which runs from completeNewTrack() a tick later, off the caller's stack.
		// The probe forced UI_MODE_NONE before the press, and newTrackPress_ was left held (no
		// release was injected), so the held mode being set proves beginHoldingClipPress() actually ran
		// after the acquisition.
		if (currentUIMode != UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
			g_report.fail("ACQUIRE the created clip was not left held -- completeNewTrack()'s tail did not run");
		}
		if (BrowserListingAbProbe::newTrackPressHeld()) {
			g_report.fail("ACQUIRE the new-track held marker outlived its gesture");
		}
		g_acquireStep = AcquireStep::SessionNavigate;
		break;
	}
	case AcquireStep::SessionNavigate: {
		// SessionView's Grid-layout preset-navigation dispatch. The Rows arm delegates to View (already
		// covered by AcquireStep::ViewNavigate); this is the separate Grid arm.
		//
		// Driven on the clip AcquireStep::SessionNewTrack just created, not the boot clip, and sequenced
		// after it on purpose: the navigation walk (PresetNavigation) walks ONE folder -- oldInstrument->dirPath -- and
		// never descends. Everything reachable from the top level is a single preset by construction
		// (see kAcqTopLevelCount), so navigating from an instrument that lives THERE wraps straight back
		// onto itself and the outcome assertion below could not tell a wired arm from an unwired one.
		// The freshly created clip's Instrument came from SYNTHS/NESTED, which holds many, so a working
		// arm MUST land on a different preset.
		if (g_acqNewTrackClip == nullptr) {
			g_report.fail("ACQUIRE no created clip to drive the Grid navigate gesture with");
			g_acquireStep = AcquireStep::Finished;
			break;
		}
		if (!BrowserListingAbProbe::aimGridPressAt(g_acqNewTrackClip)) {
			g_report.fail("ACQUIRE grid coordinates do not resolve back to the created clip");
			g_acquireStep = AcquireStep::Finished;
			break;
		}
		g_acqViewNameBefore = acquiredName(g_acqNewTrackClip->output);
		g_acqViewBefore = acqDispatches();
		BrowserListingAbProbe::commandChangeClipPreset(1);
		g_acquireStep = AcquireStep::SessionNavigateCheck;
		break;
	}
	case AcquireStep::SessionNavigateCheck: {
		const int32_t dispatched = acqDispatches() - g_acqViewBefore;
		const std::string nameAfter = acquiredName(g_acqNewTrackClip->output);
		printf("SP-ACQUIRE session-navigate dispatches=%d before=%s after=%s\n", dispatched,
		       g_acqViewNameBefore.c_str(), nameAfter.c_str());
		if (dispatched != 1) {
			g_report.fail("ACQUIRE SessionView's Grid navigate arm ran %d op(s), expected 1", dispatched);
		}
		// The real outcome, not the dispatch count: PresetAcquirer's run count increments at the TOP of
		// runPresetAcquisitionOp, before the follow-up switch, so a count-only check passes identically
		// with SessionNavigate's arm still an empty `break;`.
		if (nameAfter == g_acqViewNameBefore) {
			g_report.fail("ACQUIRE navigate did not change the clip's Output -- "
			              "SessionNavigate's switch arm may not be wired");
		}
		g_acquireStep = AcquireStep::SessionNewTrackEnter;
		break;
	}
	case AcquireStep::SessionNewTrackEnter: {
		// The grid new-track gesture's ENTER continuation, the one consumer whose OUTCOME the deferral
		// can silently change: gridNewTrackClipEntered() compares the press coordinates against the
		// live gridFirstPressedX/Y, and the caller resets those (clipPressEnded()) the moment
		// exitTrackCreation() returns -- so with the acquisition deferred, an ENTER gesture reads "pad
		// released" and transitions INTO the clip instead of holding it, unless the caller's tail guards
		// against it. The check below asserts the held outcome the synchronous version produced.
		g_acqNewTrackClipsBefore = std::ssize(currentSong->live.clips.session_clips);
		g_acqViewBefore = acqDispatches();
		BrowserListingAbProbe::beginGridNewTrackEnter(kAcqEnterX, kAcqEnterY);
		if (std::ssize(currentSong->live.clips.session_clips) != g_acqNewTrackClipsBefore) {
			g_report.fail("ACQUIRE the grid ENTER gesture created a clip synchronously; it reads the card");
		}
		// The caller's tail, which is what resets the coordinates the completion must NOT re-read.
		BrowserListingAbProbe::endGridPress();
		g_acquireStep = AcquireStep::SessionNewTrackEnterCheck;
		break;
	}
	case AcquireStep::SessionNewTrackEnterCheck: {
		const int32_t dispatched = acqDispatches() - g_acqViewBefore;
		const int32_t added =
		    static_cast<int32_t>(std::ssize(currentSong->live.clips.session_clips)) - g_acqNewTrackClipsBefore;
		printf("SP-ACQUIRE session-newtrack-enter dispatches=%d clipsAdded=%d uiMode=%d\n", dispatched, added,
		       static_cast<int>(currentUIMode));
		if (dispatched != 1) {
			g_report.fail("ACQUIRE the grid ENTER gesture ran %d op(s), expected 1", dispatched);
		}
		if (added != 1) {
			g_report.fail("ACQUIRE the grid ENTER gesture added %d session clip(s), expected 1 -- "
			              "SessionNewTrackEnter's switch arm may not be wired",
			              added);
		}
		// The outcome the snapshot exists to preserve: still holding the clip, NOT transitioned into
		// it. A completion that re-read gridFirstPressedX/Y would have taken the released branch and
		// left currentUIMode alone.
		if (currentUIMode != UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
			g_report.fail("ACQUIRE the grid ENTER gesture did not leave the new clip held -- "
			              "gridNewTrackClipEntered() read the reset press coordinates instead of the snapshot");
		}
		g_acquireStep = AcquireStep::ViewNewInstrument;
		break;
	}
	case AcquireStep::ViewNewInstrument: {
		// The shift/FM new-instrument gesture: a DIFFERENT card read from every step above (Browser::
		// getUnusedSlot(), not one of the preset acquirer's three readers). Deliberately LAST: it
		// creates a genuinely new "SYNT<N>"-named Instrument and adds
		// it to the live Song (createNewInstrument() -> currentSong->addOutput()), which earlier steps'
		// Unlaunched scans would otherwise pick up as an
		// in-memory candidate (readFolder() merges card files with live Outputs)
		// and land on instead of the fixture file they expect -- found by running this step earlier and
		// watching AcquireStep::SessionNavigate fail downstream.
		//
		// Reads getCurrentInstrumentClip() fresh, not g_viewClip: SessionNewTrackEnter above holds a
		// DIFFERENT clip (beginHoldingClipPress() -> currentSong->setCurrentClip()), and this step
		// means to drive the real gesture on whichever clip is actually current, exactly as
		// createNewInstrument() itself does -- not to reach past it back to the boot clip. That clip is
		// SYNTH (created via SessionNewTrackEnter's own acquisition), so the clip-not-empty guard
		// (KIT-only) does not apply and this reads the card unconditionally. ViewNewInstrumentCheck
		// asserts a REAL outcome (the clip's Output actually became a NEW, unused-slot-named
		// instrument), not just that an op ran -- same standard as ViewNavigateCheck above.
		InstrumentClip* clip = getCurrentInstrumentClip();
		g_acqViewNameBefore = acquiredName(clip->output);
		g_acqViewBefore = acqDispatches();
		BrowserListingAbProbe::createNewInstrument(OutputType::SYNTH, false);
		g_acquireStep = AcquireStep::ViewNewInstrumentCheck;
		break;
	}
	case AcquireStep::ViewNewInstrumentCheck: {
		const int32_t dispatched = acqDispatches() - g_acqViewBefore;
		const std::string nameAfter = acquiredName(getCurrentInstrumentClip()->output);
		printf("SP-ACQUIRE view-newinstrument dispatches=%d before=%s after=%s\n", dispatched,
		       g_acqViewNameBefore.c_str(), nameAfter.c_str());
		if (dispatched != 1) {
			g_report.fail("ACQUIRE InstrumentClipView::createNewInstrument()'s dispatch ran %d op(s), "
			              "expected 1",
			              dispatched);
		}
		// The real outcome: getUnusedSlot() names the new instrument from the "SYNT:"-prefixed slot
		// search (browser.cpp), which nothing in this fixture's SYNTHS folder collides with, so a
		// working ViewNewInstrument arm MUST land on a freshly minted "SYNT"-prefixed name -- proving
		// InstrumentClipMinder::createNewInstrument() actually ran the card read AND
		// InstrumentClipView::completeNewInstrument() actually ran the swap, not merely that the op
		// executed (a dispatch-count-only check would pass identically with the switch arm still an
		// empty `break;`).
		if (nameAfter == g_acqViewNameBefore || !nameAfter.starts_with("SYNT")) {
			g_report.fail("ACQUIRE createNewInstrument did not create a new, unused-slot-named "
			              "instrument -- ViewNewInstrument's switch arm may not be wired, or "
			              "Browser::getUnusedSlot() never ran");
		}
		g_acquireStep = AcquireStep::ArrangerAuditionPad;
		break;
	}
	case AcquireStep::ArrangerAuditionPad: {
		// The arranger's new-instrument PAD PRESS, driven through ArrangerView::handleAuditionPadAction()
		// -- the handler MatrixDriver::padAction() reaches -- rather than through
		// beginNewInstrumentAcquisition(), which every step above uses. Those steps cover the card read;
		// this covers what the press does with the result: the handler must not read outputsOnScreen
		// back immediately after the call: once the acquisition is a dispatch, that read-back is null
		// on every deferring backing, so the tail -- the audition sub-mode, the output name, the note
		// and the mod-controllable -- cannot depend on it. The synchronous backing runs that tail
		// inline regardless, which can mask a missing dispatch-safe path.
		//
		// currentUIMode is forced to NONE for the same reason the View probes do it: earlier steps in
		// this stage leave it wherever their own gestures left it (SessionNewTrackEnter leaves a clip
		// held), and auditionPadAction() only takes the new-press branch from UI_MODE_NONE.
		currentUIMode = UI_MODE_NONE;
		g_acqAuditionRow = BrowserListingAbProbe::firstEmptyArrangerRow();
		if (g_acqAuditionRow < 0) {
			g_report.fail("ACQUIRE no empty arranger row left to press -- the new-instrument branch is "
			              "unreachable, so this step would pass without covering it");
			g_acquireStep = AcquireStep::Finished;
			break;
		}
		g_acqViewBefore = acqDispatches();
		BrowserListingAbProbe::pressArrangerAuditionPad(g_acqAuditionRow, /*on=*/true);
		// The press must NOT have entered the audition mode yet: on this backing the Output does not
		// exist, so anything the handler did with it here would be acting on a row it has not filled.
		if (currentUIMode != UI_MODE_NONE) {
			g_report.fail("ACQUIRE the audition pad entered mode %d synchronously; the Instrument it "
			              "auditions has not been acquired yet",
			              static_cast<int>(currentUIMode));
		}
		g_acquireStep = AcquireStep::ArrangerAuditionPadCheck;
		break;
	}
	case AcquireStep::ArrangerAuditionPadCheck: {
		const int32_t dispatched = acqDispatches() - g_acqViewBefore;
		const std::string name = currentAcquiredName();
		printf("SP-ACQUIRE arranger-audition-pad row=%d dispatches=%d name=%s uiMode=%d\n", g_acqAuditionRow,
		       dispatched, name.c_str(), static_cast<int>(currentUIMode));
		if (dispatched != 1) {
			g_report.fail("ACQUIRE the audition pad press ran %d op(s), expected 1", dispatched);
		}
		if (name.empty()) {
			g_report.fail("ACQUIRE the audition pad press left the row empty -- no Instrument was placed");
		}
		// completeNewInstrument() must restore the audition state as well as the row and its repaint;
		// otherwise the press ends in UI_MODE_NONE with no note sounding -- the whole point of holding
		// an audition pad. A row-only check would pass either way.
		if (currentUIMode != UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) {
			g_report.fail("ACQUIRE the audition pad press did not enter the audition mode -- "
			              "completeNewInstrument() is missing the rest of the press's tail");
		}
		// Release it, and require the release to land: exitSubModeWithoutAction() only fires when the
		// released row matches yPressedActual, so this also proves the completion left that member
		// pointing at the pad that was actually pressed rather than at whatever an earlier gesture left
		// there. Without it the stage would also walk away leaving a note sounding.
		BrowserListingAbProbe::pressArrangerAuditionPad(g_acqAuditionRow, /*on=*/false);
		if (currentUIMode != UI_MODE_NONE) {
			g_report.fail("ACQUIRE releasing the audition pad left mode %d -- the completion's "
			              "yPressedActual does not match the pad that was pressed",
			              static_cast<int>(currentUIMode));
		}
		g_acquireStep = AcquireStep::ArrangerAuditionRelease;
		break;
	}
	case AcquireStep::ArrangerAuditionRelease: {
		// The other half of the same guard: the finger comes UP while the acquisition is still in
		// flight. This is the window the deferral opened and nothing else closes -- the press never
		// entered UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION, so exitSubModeWithoutAction() finds nothing
		// to exit and the release leaves no trace at all. A completion that started a note anyway would
		// start one nobody can ever end.
		//
		// Both edges are delivered in THIS tick, before the op runs: the dispatched op only executes
		// during the queue drain after this function returns (see the doc above AcquireStep), which is
		// exactly the ordering a real fast tap produces.
		currentUIMode = UI_MODE_NONE;
		g_acqAuditionRow = BrowserListingAbProbe::firstEmptyArrangerRow();
		if (g_acqAuditionRow < 0) {
			g_report.fail("ACQUIRE no empty arranger row left for the release-during-flight press");
			g_acquireStep = AcquireStep::Finished;
			break;
		}
		g_acqViewBefore = acqDispatches();
		BrowserListingAbProbe::pressArrangerAuditionPad(g_acqAuditionRow, /*on=*/true);
		BrowserListingAbProbe::pressArrangerAuditionPad(g_acqAuditionRow, /*on=*/false);
		g_acquireStep = AcquireStep::ArrangerAuditionReleaseCheck;
		break;
	}
	case AcquireStep::ArrangerAuditionReleaseCheck: {
		const int32_t dispatched = acqDispatches() - g_acqViewBefore;
		const std::string name = currentAcquiredName();
		printf("SP-ACQUIRE arranger-audition-release row=%d dispatches=%d name=%s uiMode=%d\n", g_acqAuditionRow,
		       dispatched, name.c_str(), static_cast<int>(currentUIMode));
		// The acquisition still has to happen -- the row is filled either way, which is what the
		// synchronous version did too. Only the audition is conditional.
		if (dispatched != 1 || name.empty()) {
			g_report.fail("ACQUIRE a released press still has to acquire: ran %d op(s), row name=%s", dispatched,
			              name.c_str());
		}
		if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) {
			g_report.fail("ACQUIRE the completion auditioned a pad that was already released -- "
			              "that note has nothing left to end it");
			// Do not leave it sounding for the rest of the process.
			currentUIMode = UI_MODE_NONE;
		}
		g_acquireStep = AcquireStep::Finished;
		break;
	}
	case AcquireStep::Finished:
		break;
	}
}

// ── Stage: listing by path ──────────────────────────────────────────────────
//
// A ByPath listing must answer "is this file still there?" -- not with a StorageManager::fileExists()
// pre-flight, which would be a blocking card open before every favourite open. The absent case is the one that
// matters: a `fileIndexSelected > fileItems.size()` test cannot catch a missing file: `searchFileItems` returns an
// INSERTION POINT, always <= size, so a deleted file falls straight through and the browser opens whatever sorted
// into its place.
//
// Through a load browser that is really on the UI stack, because whether a failed listing leaves it open is part of
// what is checked. After the acquire and DX stages: the DX stage closes the one browser it opened, so nothing this
// stage relies on changes.

/// A song the fixture made, the name opening it by path must select, and a song it never made.
constexpr const char* kByPathPresent = "LISTTEST/SONG005.XML";
constexpr const char* kByPathPresentName = "SONG005";
constexpr const char* kByPathAbsent = "LISTTEST/SONG999.XML";

/// How long the stall cases hold every directory open, in milliseconds of the harness's virtual clock.
constexpr uint32_t kStallHoldMs = 30000;
/// The margin a stall case waits past the bound it proves before calling the give-up missing.
constexpr uint64_t kStallMarginUs = 2'000'000;
/// How long, in virtual time, a listing stall case waits for the browser to give up: its bound and a margin.
constexpr uint64_t kListingStallWindowUs = Browser::kDirectoryStallUs + kStallMarginUs;
/// How long the DX stall case waits for the cartridge load to give up: its bound and a margin.
constexpr uint64_t kDxStallWindowUs = deluge::gui::ui::DxCartridgeRead::kStallUs + kStallMarginUs;
/// How long the preview stall case waits for the preview to give up: its bound and a margin.
constexpr uint64_t kPreviewStallWindowUs = deluge::gui::shell_host::kSongPreviewStallUs + kStallMarginUs;
static_assert(uint64_t{kStallHoldMs} * 1000 > kListingStallWindowUs && uint64_t{kStallHoldMs} * 1000 > kDxStallWindowUs
                  && uint64_t{kStallHoldMs} * 1000 > kPreviewStallWindowUs,
              "every hold must outlast the wait for the give-up it holds for");

/// Turns the forward reload may take to reach the window's edge: LISTTEST holds 25 songs against a 20-entry window, so
/// no position in the window is more than 20 turns from its last entry. Not a Wait: it counts encoder turns, not
/// ticks, and the reload check judges what its exhaustion leaves.
constexpr int32_t kMaxReloadTurns = 25;
/// The folder's first song, where a turn UP wraps round and has to reload from the other end.
constexpr const char* kReloadFirst = "LISTTEST/SONG000.XML";
constexpr const char* kReloadFirstName = "SONG000";
/// The folder's last song, which that wrap must land on.
constexpr const char* kReloadLastName = "SONG024";
static_assert(kListingEntries == 25, "kReloadLastName names LISTTEST's last song");

enum class ByPathStep : uint8_t {
	Open,
	OpenWait,
	Present,
	PresentWait,
	Absent,
	AbsentWait,
	ReloadForward,
	ReloadForwardWait,
	ReloadWrapSeek,
	ReloadWrapSeekWait,
	ReloadWrap,
	ReloadWrapWait,
	ReloadWrapDown,
	ReloadWrapDownWait,
	ReloadStall,
	ReloadStallWait,
	StallInside,
	StallInsideWait,
	StallEntry,
	StallEntryWait,
	Finished,
};
ByPathStep g_byPathStep = ByPathStep::Open;
/// Ticks the stall legs have waited, printed in their evidence lines; their bound is a virtual-time window.
int32_t g_byPathTicks = 0;
/// The bound on the listing in flight, and what it awaits: a leg that waits for a different listing starts a fresh one.
Wait g_byPathWait{g_report, "", kMaxRunTicks};
std::string_view g_byPathWaitFor;
int32_t g_listingFailuresBefore = 0;
/// What the load browser showed before a listing that is expected to fail, to check that it is put back.
ListingSnapshot g_byPathBefore;
/// The reload legs' state: turns taken toward the edge, what the browser showed before the turn that began the reload,
/// whether it still showed that while the reload was pending, and the reload counters as they were before it.
int32_t g_reloadTurns = 0;
ListingSnapshot g_reloadBefore;
bool g_reloadKeptWhilePending = false;
int32_t g_reloadsRunBefore = 0;

/// Whether two snapshots show the same listing: directory, entered text, selection and names.
bool sameListing(const ListingSnapshot& a, const ListingSnapshot& b) {
	return a.dir == b.dir && a.entered == b.entered && a.selected == b.selected && a.names == b.names;
}

/// End the stage, releasing the hold.
void finishByPathStage() {
	deluge_file_directory_set_latency_ms(0);
	g_byPathStep = ByPathStep::Finished;
}

/// Start the next poll of byPathListingSettled() with a fresh wait, even for the listing it last awaited.
void restartByPathWait() {
	g_byPathWaitFor = {};
}

/// Tick the load browser while its listing runs. @return Whether the listing has finished; ends the stage itself when
/// its wait expires.
/// @param what What the listing is, as a literal: a different @p what than the last poll's starts a fresh wait.
bool byPathListingSettled(const char* what) {
	if (g_byPathWaitFor != what) {
		g_byPathWait = Wait{g_report, what, kMaxRunTicks};
		g_byPathWaitFor = what;
	}
	bool settled = !BrowserListingAbProbe::inProgress();
	if (!settled) {
		BrowserListingAbProbe::tick();
		settled = !BrowserListingAbProbe::inProgress();
	}
	switch (g_byPathWait.poll(settled)) {
	case WaitState::Pending:
		return false;
	case WaitState::Met:
		return true;
	case WaitState::Expired:
		finishByPathStage();
		return false;
	}
	return false;
}

/// The number in a fixture song's entered name -- "SONG005" is 5 -- or -1 for anything else.
int32_t songNumber(const std::string& entered) {
	if (entered.size() != 7 || entered.rfind("SONG", 0) != 0) {
		return -1;
	}
	return std::atoi(entered.c_str() + 4);
}

/// Turn the load browser's select encoder by @p offset, as a user does. @return Whether the turn began a listing, which
/// for a turn is always a reload.
bool beginReloadTurn(int8_t offset) {
	g_reloadBefore = takeListingSnapshot();
	markCounters();
	g_reloadsRunBefore = Browser::reloadsRun();
	g_loadBrowser.selectEncoderAction(offset);
	const bool began = BrowserListingAbProbe::inProgress();
	printf("SP-PROBE reload turn=%d offset=%d from=%s entered=%s mode=%d began=%d\n", g_reloadTurns,
	       static_cast<int>(offset), g_reloadBefore.entered.c_str(), Browser::enteredText.c_str(),
	       static_cast<int>(currentUIMode), began ? 1 : 0);
	if (began) {
		// Nothing a pending reload does may reach the screen: the window it is replacing stays until it lands.
		g_reloadKeptWhilePending = sameListing(takeListingSnapshot(), g_reloadBefore);
	}
	return began;
}

/// Report a reload that has landed, against the song it must have landed on.
void reportReload(const char* kase, const std::string& want) {
	const int32_t run = Browser::reloadsRun() - g_reloadsRunBefore;
	const bool open = getCurrentUI() == &g_loadBrowser;
	printf("SP-RELOAD case=%s from=%s entered=%s want=%s run=%d kept=%d opens=%d requests=%d open=%d turns=%d\n", kase,
	       g_reloadBefore.entered.c_str(), Browser::enteredText.c_str(), want.c_str(), run,
	       g_reloadKeptWhilePending ? 1 : 0, runOpens(), runRequests(), open ? 1 : 0, g_reloadTurns);
	checkResumed(kase);
	if (Browser::enteredText != want || run != 1 || !g_reloadKeptWhilePending || !open) {
		g_report.fail("RELOAD case=%s entered=%s want=%s run=%d kept=%d open=%d: a reload must run once, keep the "
		              "window it replaces on screen until it lands, and land on %s",
		              kase, Browser::enteredText.c_str(), want.c_str(), run, g_reloadKeptWhilePending ? 1 : 0,
		              open ? 1 : 0, want.c_str());
	}
}

void runByPathTick() {
	switch (g_byPathStep) {
	case ByPathStep::Open:
		// openUI() needs a root UI beneath it, and this harness boots without one.
		changeRootUI(&arrangerView);
		deluge_file_directory_set_latency_ms(kDirectoryHoldMs);
		restartByPathWait();
		if (!openUI(&g_loadBrowser)) {
			g_report.fail("BYPATH the load browser did not open");
			finishByPathStage();
			return;
		}
		g_byPathStep = ByPathStep::OpenWait;
		return;

	case ByPathStep::OpenWait:
		// Its own listing first: a second listing begun over one still in flight would take over its machine.
		if (!byPathListingSettled("the load browser's own listing")) {
			return;
		}
		if (g_byPathStep == ByPathStep::Finished) {
			return;
		}
		if (getCurrentUI() != &g_loadBrowser) {
			g_report.fail("BYPATH the load browser's own listing failed (error %d) and closed it",
			              static_cast<int>(Browser::lastListingFailure()));
			finishByPathStage();
			return;
		}
		g_byPathStep = ByPathStep::Present;
		return;

	case ByPathStep::Present:
		markCounters();
		restartByPathWait();
		(void)g_loadBrowser.setFileByFullPath(OutputType::NONE, kByPathPresent);
		g_byPathStep = ByPathStep::PresentWait;
		return;

	case ByPathStep::PresentWait: {
		if (!byPathListingSettled("the present file's listing") || g_byPathStep == ByPathStep::Finished) {
			return;
		}
		const bool exact = BrowserListingAbProbe::foundExactMatch();
		const bool open = getCurrentUI() == &g_loadBrowser;
		printf("SP-BYPATH present exact=%d entered=%s open=%d opens=%d requests=%d\n", exact ? 1 : 0,
		       Browser::enteredText.c_str(), open ? 1 : 0, runOpens(), runRequests());
		checkResumed("bypath(present)");
		if (!exact || Browser::enteredText != kByPathPresentName || !open) {
			g_report.fail("BYPATH a file that exists did not open by path: exact=%d entered=%s open=%d", exact ? 1 : 0,
			              Browser::enteredText.c_str(), open ? 1 : 0);
		}
		if (!open) {
			finishByPathStage();
			return;
		}
		g_byPathStep = ByPathStep::Absent;
		return;
	}

	case ByPathStep::Absent:
		markCounters();
		restartByPathWait();
		g_listingFailuresBefore = Browser::listingFailures();
		g_byPathBefore = takeListingSnapshot();
		(void)g_loadBrowser.setFileByFullPath(OutputType::NONE, kByPathAbsent);
		g_byPathStep = ByPathStep::AbsentWait;
		return;

	case ByPathStep::AbsentWait: {
		if (!byPathListingSettled("the absent file's listing") || g_byPathStep == ByPathStep::Finished) {
			return;
		}
		const int32_t failed = Browser::listingFailures() - g_listingFailuresBefore;
		const Error error = Browser::lastListingFailure();
		const bool open = getCurrentUI() == &g_loadBrowser;
		const bool restored = sameListing(takeListingSnapshot(), g_byPathBefore);
		printf("SP-BYPATH absent failed=%d error=%d open=%d restored=%d opens=%d requests=%d\n", failed,
		       static_cast<int>(error), open ? 1 : 0, restored ? 1 : 0, runOpens(), runRequests());
		checkResumed("bypath(absent)");
		if (failed != 1 || error != Error::FILE_NOT_FOUND || !open || !restored) {
			g_report.fail(
			    "BYPATH a file that does not exist was not refused in place: failed=%d error=%d open=%d "
			    "restored=%d, wanted one FILE_NOT_FOUND with the browser still open on the listing it had -- it must "
			    "neither open whatever sorted into the missing file's place nor throw the user out of the browser",
			    failed, static_cast<int>(error), open ? 1 : 0, restored ? 1 : 0);
		}
		if (!open) {
			finishByPathStage();
			return;
		}
		g_byPathStep = ByPathStep::ReloadForward;
		return;
	}

	case ByPathStep::ReloadForward:
		// SP-RELOAD fwd. One turn per tick, each settled before the next, until a turn begins a listing: that turn went
		// past the window's last entry, and the listing it began is the reload.
		if (!byPathListingSettled("a turn toward the window's edge") || g_byPathStep == ByPathStep::Finished) {
			return;
		}
		if (++g_reloadTurns > kMaxReloadTurns) {
			g_report.fail("RELOAD case=fwd %d turns and none began a reload", kMaxReloadTurns);
			finishByPathStage();
			return;
		}
		restartByPathWait();
		if (!beginReloadTurn(+1)) {
			return; // still inside the window: turn again next tick
		}
		// A second turn while the reload is out. Refused, so the reload still lands one past the file it left.
		g_loadBrowser.selectEncoderAction(+1);
		g_byPathStep = ByPathStep::ReloadForwardWait;
		return;

	case ByPathStep::ReloadForwardWait: {
		if (!byPathListingSettled("the forward reload") || g_byPathStep == ByPathStep::Finished) {
			return;
		}
		char want[16];
		snprintf(want, sizeof(want), "SONG%03d", static_cast<int>(songNumber(g_reloadBefore.entered) + 1));
		reportReload("fwd", want);
		if (getCurrentUI() != &g_loadBrowser) {
			finishByPathStage();
			return;
		}
		g_byPathStep = ByPathStep::ReloadWrapSeek;
		return;
	}

	case ByPathStep::ReloadWrapSeek:
		restartByPathWait();
		(void)g_loadBrowser.setFileByFullPath(OutputType::NONE, kReloadFirst);
		g_byPathStep = ByPathStep::ReloadWrapSeekWait;
		return;

	case ByPathStep::ReloadWrapSeekWait:
		if (!byPathListingSettled("the seek to the folder's first song") || g_byPathStep == ByPathStep::Finished) {
			return;
		}
		if (Browser::enteredText != kReloadFirstName || Browser::listing.numDeletedAtEnd() == 0) {
			// Not a reload failure: without songs culled from the END, turning up from the first wraps within the
			// window and no reload happens, so the leg would prove nothing.
			g_report.fail("RELOAD case=wrap the seek left entered=%s culledAtEnd=%d, wanted %s with songs culled "
			              "from the end",
			              Browser::enteredText.c_str(), static_cast<int>(Browser::listing.numDeletedAtEnd()),
			              kReloadFirstName);
			finishByPathStage();
			return;
		}
		g_byPathStep = ByPathStep::ReloadWrap;
		return;

	case ByPathStep::ReloadWrap:
		// SP-RELOAD wrap. Up from the folder's first song, with songs culled from the end: the browser must reload
		// from the far end and land on the last song.
		g_reloadTurns = 1;
		restartByPathWait();
		if (!beginReloadTurn(-1)) {
			g_report.fail("RELOAD case=wrap turning up from %s began no reload", kReloadFirstName);
			finishByPathStage();
			return;
		}
		g_byPathStep = ByPathStep::ReloadWrapWait;
		return;

	case ByPathStep::ReloadWrapWait:
		if (!byPathListingSettled("the wrap reload") || g_byPathStep == ByPathStep::Finished) {
			return;
		}
		reportReload("wrap", kReloadLastName);
		if (getCurrentUI() != &g_loadBrowser) {
			finishByPathStage();
			return;
		}
		g_byPathStep = ByPathStep::ReloadWrapDown;
		return;

	case ByPathStep::ReloadWrapDown:
		// SP-RELOAD wrapdown. Down from the folder's last song wraps back to the start, which is a reload: onto the
		// folder's first song.
		//
		// BEFORE the stall, never after it. The channel samples the hold once per open and sleeps it out, so the
		// stalled open of this same folder stays in flight for the whole hold after the browser has given up on it,
		// and a reload asking for the folder in that time is answered PENDING until it ends.
		g_reloadTurns = 1;
		restartByPathWait();
		if (!beginReloadTurn(+1)) {
			g_report.fail("RELOAD case=wrapdown turning down from %s began no reload", g_reloadBefore.entered.c_str());
			finishByPathStage();
			return;
		}
		g_byPathStep = ByPathStep::ReloadWrapDownWait;
		return;

	case ByPathStep::ReloadWrapDownWait:
		if (!byPathListingSettled("the wrap-down reload") || g_byPathStep == ByPathStep::Finished) {
			return;
		}
		reportReload("wrapdown", kReloadFirstName);
		if (getCurrentUI() != &g_loadBrowser) {
			finishByPathStage();
			return;
		}
		g_byPathStep = ByPathStep::ReloadStall;
		return;

	case ByPathStep::ReloadStall:
		// SP-RELOAD-STALL. Up from the folder's first song, with songs culled from the end, is a reload. With every
		// open held past the browser's bound it must give up with the card error and put the window it replaced back.
		deluge_file_directory_set_latency_ms(kStallHoldMs);
		g_reloadTurns = 1;
		g_byPathTicks = 0;
		g_stallStartUs = deluge::runtime::nowUs();
		g_listingFailuresBefore = Browser::listingFailures();
		if (!beginReloadTurn(-1)) {
			g_report.fail("RELOAD-STALL turning up from %s began no reload", kReloadFirstName);
			finishByPathStage();
			return;
		}
		g_byPathStep = ByPathStep::ReloadStallWait;
		return;

	case ByPathStep::ReloadStallWait: {
		if (BrowserListingAbProbe::inProgress()) {
			BrowserListingAbProbe::tick();
			if (BrowserListingAbProbe::inProgress()) {
				++g_byPathTicks;
				if (stallWindowPassed(kListingStallWindowUs)) {
					g_report.fail("RELOAD-STALL still waiting after %d ticks -- it never gave up", g_byPathTicks);
					finishByPathStage();
				}
				return;
			}
		}
		deluge_file_directory_set_latency_ms(kDirectoryHoldMs);
		const int32_t failed = Browser::listingFailures() - g_listingFailuresBefore;
		const Error error = Browser::lastListingFailure();
		const bool open = getCurrentUI() == &g_loadBrowser;
		const bool restored = sameListing(takeListingSnapshot(), g_reloadBefore);
		printf("SP-RELOAD-STALL failed=%d error=%d open=%d restored=%d entered=%s ticks=%d\n", failed,
		       static_cast<int>(error), open ? 1 : 0, restored ? 1 : 0, Browser::enteredText.c_str(), g_byPathTicks);
		if (failed != 1 || error != Error::SD_CARD || !open || !restored) {
			g_report.fail("RELOAD-STALL failed=%d error=%d open=%d restored=%d, wanted one SD_CARD with the browser "
			              "still open on the window it had",
			              failed, static_cast<int>(error), open ? 1 : 0, restored ? 1 : 0);
		}
		if (!open) {
			finishByPathStage();
			return;
		}
		g_byPathStep = ByPathStep::StallInside;
		return;
	}

	case ByPathStep::StallInside:
		// SP-LISTING-STALL, inside. A favourite opened from inside the browser, with every directory open held far past
		// the browser's bound: the listing must give up with the card error and leave the browser open on what it had.
		deluge_file_directory_set_latency_ms(kStallHoldMs);
		g_byPathTicks = 0;
		g_stallStartUs = deluge::runtime::nowUs();
		g_listingFailuresBefore = Browser::listingFailures();
		g_byPathBefore = takeListingSnapshot();
		(void)g_loadBrowser.setFileByFullPath(OutputType::NONE, kByPathPresent);
		g_byPathStep = ByPathStep::StallInsideWait;
		return;

	case ByPathStep::StallInsideWait: {
		if (BrowserListingAbProbe::inProgress()) {
			BrowserListingAbProbe::tick();
			if (BrowserListingAbProbe::inProgress()) {
				++g_byPathTicks;
				if (stallWindowPassed(kListingStallWindowUs)) {
					g_report.fail("LISTING-STALL inside: still waiting after %d ticks -- it never gave up",
					              g_byPathTicks);
					finishByPathStage();
				}
				return;
			}
		}
		const int32_t failed = Browser::listingFailures() - g_listingFailuresBefore;
		const Error error = Browser::lastListingFailure();
		const bool open = getCurrentUI() == &g_loadBrowser;
		const bool restored = sameListing(takeListingSnapshot(), g_byPathBefore);
		printf("SP-LISTING-STALL inside failed=%d error=%d open=%d restored=%d ticks=%d\n", failed,
		       static_cast<int>(error), open ? 1 : 0, restored ? 1 : 0, g_byPathTicks);
		if (failed != 1 || error != Error::SD_CARD || !open || !restored) {
			g_report.fail("LISTING-STALL inside: failed=%d error=%d open=%d restored=%d, wanted one SD_CARD with the "
			              "browser still open on the listing it had",
			              failed, static_cast<int>(error), open ? 1 : 0, restored ? 1 : 0);
		}
		g_byPathStep = ByPathStep::StallEntry;
		return;
	}

	case ByPathStep::StallEntry:
		// SP-LISTING-STALL, entry. The browser closed and opened again with the hold still on: the listing that opens
		// it has nothing to fall back to, so it must give up with the card error and close the browser.
		if (getCurrentUI() == &g_loadBrowser) {
			g_loadBrowser.close();
		}
		g_byPathTicks = 0;
		g_stallStartUs = deluge::runtime::nowUs();
		g_listingFailuresBefore = Browser::listingFailures();
		if (!openUI(&g_loadBrowser)) {
			g_report.fail("LISTING-STALL entry: the load browser did not open");
			finishByPathStage();
			return;
		}
		g_byPathStep = ByPathStep::StallEntryWait;
		return;

	case ByPathStep::StallEntryWait: {
		if (BrowserListingAbProbe::inProgress()) {
			BrowserListingAbProbe::tick();
			if (BrowserListingAbProbe::inProgress()) {
				++g_byPathTicks;
				if (stallWindowPassed(kListingStallWindowUs)) {
					g_report.fail("LISTING-STALL entry: still waiting after %d ticks -- it never gave up",
					              g_byPathTicks);
					finishByPathStage();
				}
				return;
			}
		}
		const int32_t failed = Browser::listingFailures() - g_listingFailuresBefore;
		const Error error = Browser::lastListingFailure();
		const bool closed = getCurrentUI() != &g_loadBrowser;
		printf("SP-LISTING-STALL entry failed=%d error=%d closed=%d ticks=%d\n", failed, static_cast<int>(error),
		       closed ? 1 : 0, g_byPathTicks);
		if (failed != 1 || error != Error::SD_CARD || !closed) {
			g_report.fail("LISTING-STALL entry: failed=%d error=%d closed=%d, wanted one SD_CARD and a closed "
			              "browser",
			              failed, static_cast<int>(error), closed ? 1 : 0);
		}
		finishByPathStage();
		return;
	}

	case ByPathStep::Finished:
		return;
	}
}

// ── Stage: the DX cartridge load ────────────────────────────────────────────
//
// The prefix channel's other consumer. A cartridge picked in the ported DX7 browser is read whole through the channel
// and parsed into `dxCartridgeBank()`, and SP-DX requires what the fixture holds, with the menu landed on the
// cartridge page the read ends on.
//
// The bank is a real 32-voice DX7 dump with a correct checksum and Yamaha's ID, so it parses and the cartridge page
// loads its first program into the clip's synth. The synth is the boot song's first session clip with a DX7 first
// oscillator, the source the menu's DX7 row edits.

/// The folder the DX browser lists, and the one bank in it.
constexpr const char* kDxDir = "DX7";
constexpr const char* kDxBankPath = "DX7/SPBANK.SYX";
/// The first voice's name, exactly as `DX7Cartridge::getProgramName` normalises it: ten printable characters.
constexpr const char* kDxFirstName = "SPDXBANK01";

enum class DxStep : uint8_t { Fixture, Open, ListingWait, Enter, LoadWait, Reopen, StallEnter, StallWait, Finished };
DxStep g_dxStep = DxStep::Fixture;
/// Where the listing wait goes on to once the browser is listed.
DxStep g_dxAfterListing = DxStep::Enter;
/// The bound on the DX browser's listing finishing, and on the cartridge read finishing.
Wait g_dxListingWait{g_report, "the DX browser's listing finishing", kMaxRunTicks};
Wait g_dxLoadWait{g_report, "the cartridge load finishing", kMaxRunTicks};
/// The bound on the menu landing on the cartridge page after the read ended.
Wait g_dxLandWait{g_report, "the DX cartridge page landing", kMaxDxLandTicks};
/// Ticks the stall leg has waited, printed in its evidence line; its bound is a virtual-time window.
int32_t g_dxTicks = 0;
int32_t g_dxGiveUpsBefore = 0;

/// The bank: the sysex header, 32 voices of in-range data (never 0xF7, which the parser takes
/// as the end of the message), the first voice's name, the checksum over the 4096 voice bytes, and EOX.
std::array<std::byte, kSysexSize> makeDxBank() {
	std::array<std::byte, kSysexSize> bank{};
	std::ranges::copy(kSysexHeader, bank.begin());
	for (size_t i = 0; i < 4096; i++) {
		bank[6 + i] = static_cast<std::byte>((i * 7 + 3) & 0x7F);
	}
	std::memcpy(&bank[6 + 118], kDxFirstName, 10); // voice 0's name, in the packed cartridge layout
	bank[4102] = sysexChecksum({&bank[6], 4096});
	bank[4103] = std::byte{0xF7};
	return bank;
}

/// Write the bank into kDxDir, and prove it is there whole. Idempotent: a reused image already has it.
bool buildDxFixture() {
	(void)deluge::io::mkdir(kDxDir);
	auto created = deluge::io::File::open(kDxBankPath, DELUGE_FILE_WRITE_CREATE_NEW);
	if (created.has_value()) {
		const auto bank = makeDxBank();
		(void)created->write(std::span<const std::byte>{bank});
		(void)created->close();
	}
	auto opened = deluge::io::File::open(kDxBankPath, DELUGE_FILE_READ);
	if (!opened.has_value()) {
		return false;
	}
	const auto size = opened->size();
	(void)opened->close();
	return size.has_value() && *size == kSysexSize;
}

/// End the stage, leaving no menu or browser on the UI stack.
void finishDxStage() {
	deluge::harness::guestClose();
	g_dxStep = DxStep::Finished;
}

/// The first session clip's synth, in DX7 mode; null when the song has no synth clip.
Clip* makeDxClip() {
	if (currentSong->live.clips.session_clips.empty()) {
		(void)currentSong->ensureAtLeastOneSessionClip();
	}
	Clip* clip = currentSong->live.clips.session_clips.empty() ? nullptr : currentSong->live.clips.session_clips[0];
	if (clip == nullptr || clip->output == nullptr || clip->output->type != OutputType::SYNTH) {
		return nullptr;
	}
	auto* sound = deluge::model::effects_owner_of(deluge::model::owner_of(*clip->output))->sound;
	deluge::test::setSynthMode(*sound, deluge::instruments::classic::SynthMode::DX7);
	currentSong->setCurrentClip(clip);
	return clip;
}

/// Whether the menu has landed on the cartridge page, with the browser closed.
bool dxLanded() {
	return deluge::harness::guestTop(deluge::ui::scenes::menu::kMenuSceneKind)
	       && deluge::ui::scenes::menu_scene().focused() == &deluge::ui::scenes::menu::nodes::dx_cartridge;
}

void runDxTick() {
	using deluge::harness::browserOnTop;
	using deluge::harness::guestTick;
	switch (g_dxStep) {
	case DxStep::Fixture:
		if (!buildDxFixture()) {
			g_report.fail("DX the fixture bank %s could not be written whole", kDxBankPath);
			finishDxStage();
			return;
		}
		g_dxStep = DxStep::Open;
		return;

	case DxStep::Open: {
		// The menu needs a root UI beneath it, and the acquire stage before this one runs without one. Before the
		// by-path stage, not after: its stall cases leave a 30 s directory-channel hold in flight, and the DX
		// browser's listing would queue behind it.
		changeRootUI(&arrangerView);
		g_dxListingWait.restart();
		Clip* clip = makeDxClip();
		if (clip == nullptr
		    || !deluge::gui::ui::openMenu(clip, 0, false, false, false, false, deluge::gui::ui::MenuNode::Dx)) {
			g_report.fail("DX the DX7 menu did not open on a DX7 synth clip");
			finishDxStage();
			return;
		}
		// The DX7 source's first row is BROWSE: Select opens the .syx browser.
		deluge::harness::guestSelect();
		g_dxAfterListing = DxStep::Enter;
		g_dxStep = DxStep::ListingWait;
		return;
	}

	case DxStep::ListingWait:
		// Nothing ticks the guest in this harness unless the scenario does.
		guestTick();
		switch (g_dxListingWait.poll(!deluge::ui::scenes::browser::browser_scene().listing_in_flight())) {
		case WaitState::Pending:
			return;
		case WaitState::Expired:
			finishDxStage();
			return;
		case WaitState::Met:
			break;
		}
		if (!browserOnTop()) {
			g_report.fail("DX the DX browser's listing failed (error %d) and closed it",
			              static_cast<int>(Browser::lastListingFailure()));
			finishDxStage();
			return;
		}
		g_dxStep = g_dxAfterListing;
		return;

	case DxStep::Enter:
		g_dxLoadWait.restart();
		g_dxLandWait.restart();
		deluge::harness::guestSelect();
		if (!deluge::gui::ui::dxCartridgeRead().busy()) {
			g_report.fail("DX Select on the listed bank started no load");
			finishDxStage();
			return;
		}
		g_dxStep = DxStep::LoadWait;
		return;

	case DxStep::LoadWait: {
		// The collect runs in the guest's tick.
		guestTick();
		switch (g_dxLoadWait.poll(!deluge::gui::ui::dxCartridgeRead().busy())) {
		case WaitState::Pending:
			return;
		case WaitState::Expired:
			finishDxStage();
			return;
		case WaitState::Met:
			break;
		}
		// A good read ends on the cartridge page, which the menu reaches on the ticks after the read.
		switch (g_dxLandWait.poll(dxLanded())) {
		case WaitState::Pending:
			return;
		case WaitState::Expired:
			finishDxStage();
			return;
		case WaitState::Met:
			break;
		}
		DX7Cartridge* pd = deluge::gui::dxCartridgeBank();
		const int32_t patches = pd != nullptr ? pd->numPatches() : 0;
		char first[11] = "-";
		if (pd != nullptr) {
			pd->getProgramName(0, first);
		}
		// The landing wait has been met, so the menu is on the cartridge page.
		printf("SP-DX inFlight=0 patches=%d first=%s landed=1\n", patches, first);
		if (patches != 32 || strcmp(first, kDxFirstName) != 0) {
			g_report.fail("DX the bank did not arrive whole: patches=%d first=%s, wanted patches=32 first=%s", patches,
			              first, kDxFirstName);
		}
		g_dxStep = DxStep::Reopen;
		return;
	}

	case DxStep::Reopen:
		// BACK from the cartridge page reopens the browser on the folder it read from.
		g_dxListingWait.restart();
		deluge::harness::guestBack();
		g_dxAfterListing = DxStep::StallEnter;
		g_dxStep = DxStep::ListingWait;
		return;

	case DxStep::StallEnter:
		// SP-DX-STALL. The same bank, with every prefix read held far past the load's bound: Select must give
		// up with the read-error popup, clear the flag and leave the browser open. The hold outlasts this stage, and
		// the preview stall after it wants one too.
		deluge_file_prefix_set_latency_ms(kStallHoldMs);
		g_dxTicks = 0;
		g_stallStartUs = deluge::runtime::nowUs();
		g_dxGiveUpsBefore = deluge::gui::ui::dxCartridgeRead().give_ups();
		deluge::harness::guestSelect();
		if (!deluge::gui::ui::dxCartridgeRead().busy()) {
			g_report.fail("DX-STALL Select on the listed bank started no load");
			finishDxStage();
			return;
		}
		g_dxStep = DxStep::StallWait;
		return;

	case DxStep::StallWait: {
		guestTick();
		if (deluge::gui::ui::dxCartridgeRead().busy()) {
			++g_dxTicks;
			if (stallWindowPassed(kDxStallWindowUs)) {
				g_report.fail("DX-STALL still waiting after %d ticks -- it never gave up", g_dxTicks);
				finishDxStage();
			}
			return;
		}
		const int32_t giveUps = deluge::gui::ui::dxCartridgeRead().give_ups() - g_dxGiveUpsBefore;
		const bool open = browserOnTop();
		printf("SP-DX-STALL giveUps=%d inFlight=0 open=%d ticks=%d\n", giveUps, open ? 1 : 0, g_dxTicks);
		if (giveUps != 1 || !open) {
			g_report.fail("DX-STALL giveUps=%d open=%d, wanted one give-up with the browser still open", giveUps,
			              open ? 1 : 0);
		}
		finishDxStage();
		return;
	}

	case DxStep::Finished:
		return;
	}
}

// ── Stage: a preview whose read never answers ───────────────────────────────
//
// SP-PREVIEW-STALL. A song's prefix read held far past the preview's bound: the port must give up with the card error,
// answer it, and owe nothing afterwards -- a read given up on that answered later would paint a stale song over
// whatever the browser shows next. After the DX stage, which leaves prefix reads alone or held; before the by-path
// stage, which uses only the directory channel.

enum class PreviewStallStep : uint8_t { Start, Wait, Finished };
PreviewStallStep g_previewStallStep = PreviewStallStep::Start;

void runPreviewStallTick() {
	switch (g_previewStallStep) {
	case PreviewStallStep::Start:
		deluge_file_prefix_set_latency_ms(kStallHoldMs);
		g_stallStartUs = deluge::runtime::nowUs();
		startCase(kSongsDir, kCases[0].filename);
		g_previewStallStep = PreviewStallStep::Wait;
		return;

	case PreviewStallStep::Wait: {
		const CaseDrive drive = driveCase("preview-stall", kPreviewStallWindowUs);
		if (drive == CaseDrive::Running) {
			return;
		}
		if (drive == CaseDrive::Wedged) {
			deluge_file_prefix_set_latency_ms(0);
			g_caseStarted = false;
			g_caseSettled = false;
			g_previewStallStep = PreviewStallStep::Finished;
			return;
		}
		const uint32_t crc = imageCrc();
		const bool blank = crc == blankImageCrc();
		const bool after = SongPreviewAbProbe::answersAgain();
		printf("SP-PREVIEW-STALL outcome=%s error=%d blank=%d after=%d ticks=%d\n", seenName(),
		       static_cast<int>(SongPreviewAbProbe::error()), blank ? 1 : 0, after ? 1 : 0, g_caseTicks);
		if (SongPreviewAbProbe::seen() != SongPreviewAbProbe::Seen::Error
		    || SongPreviewAbProbe::error() != Error::SD_CARD || !blank || after) {
			g_report.fail("PREVIEW-STALL a preview whose read never answered did not give up: outcome=%s error=%d "
			              "blank=%d after=%d, wanted error/%d, a blank image and nothing answered after it",
			              seenName(), static_cast<int>(SongPreviewAbProbe::error()), blank ? 1 : 0, after ? 1 : 0,
			              static_cast<int>(Error::SD_CARD));
		}
		deluge_file_prefix_set_latency_ms(0);
		g_caseStarted = false;
		g_caseSettled = false;
		g_previewStallStep = PreviewStallStep::Finished;
		return;
	}

	case PreviewStallStep::Finished:
		return;
	}
}

// ── Stage: the preview the opening browser waits on ─────────────────────────
//
// SP-OPEN-SCROLL. Opening the browser asks for the first song's preview, and the browser's scroll-in brings in only
// what the port has answered. On the port's side: the take made in the same tick as the request answers nothing (the
// read has not run), so nothing dark can be taken for the song; and once the read lands, the answer carries every row
// of the preview, the bottom one -- the scroll's first -- included. After the acquire stage and before the DX stage,
// whose held reads would leave the prefix channel busy.

enum class OpenScrollStep : uint8_t { Start, Wait, Finished };
OpenScrollStep g_openScrollStep = OpenScrollStep::Start;
/// Whether the preview was still owed at the first take: without it the stage proves nothing.
bool g_openScrollPendingAtTimer = false;

void runOpenScrollTick() {
	switch (g_openScrollStep) {
	case OpenScrollStep::Start:
		startCase(kSongsDir, kCases[0].filename);
		SongPreviewAbProbe::tick();
		g_openScrollPendingAtTimer = SongPreviewAbProbe::pending();
		g_openScrollStep = OpenScrollStep::Wait;
		return;

	case OpenScrollStep::Wait: {
		const CaseDrive drive = driveCase("open-scroll");
		if (drive == CaseDrive::Running) {
			return;
		}
		if (drive == CaseDrive::Wedged) {
			g_caseStarted = false;
			g_caseSettled = false;
			g_openScrollStep = OpenScrollStep::Finished;
			return;
		}
		const bool finished = !SongPreviewAbProbe::pending();
		// Every row of the answer written: none still carries the poison startCase() laid down.
		const RGB poison{.r = 0xA5, .g = 0x5A, .b = 0xC3};
		bool whole = true;
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
				const RGB& pad = PadLEDs::imageStore[y][x];
				whole = whole && !(pad.r == poison.r && pad.g == poison.g && pad.b == poison.b);
			}
		}
		const bool rendered = imageCrc() == uniformImageCrc(kCases[0].pad);
		printf("SP-OPEN-SCROLL pendingAtTimer=%d finished=%d whole=%d rendered=%d timers=%d\n",
		       g_openScrollPendingAtTimer ? 1 : 0, finished ? 1 : 0, whole ? 1 : 0, rendered ? 1 : 0, g_caseTicks);
		if (!g_openScrollPendingAtTimer || !finished || !whole || !rendered) {
			g_report.fail("OPEN-SCROLL the opening browser's preview did not arrive whole: "
			              "pendingAtTimer=%d finished=%d whole=%d rendered=%d, wanted all 1",
			              g_openScrollPendingAtTimer ? 1 : 0, finished ? 1 : 0, whole ? 1 : 0, rendered ? 1 : 0);
		}
		g_caseStarted = false;
		g_caseSettled = false;
		g_openScrollStep = OpenScrollStep::Finished;
		return;
	}

	case OpenScrollStep::Finished:
		return;
	}
}

void printSummary() {
	printf("SP-SUMMARY cases=%zu corpus=%zu failures=%d\n", kCases.size(), g_corpusRan, g_report.failures());

	printf("SP-DEFER");
	for (size_t i = 0; i < kCases.size(); i++) {
		printf(" %s=%d", kCases[i].label, g_deferralsByCase[i]);
	}
	printf(" %s=%d", kWindowLabel, g_windowDeferrals);
	for (size_t i = 0; i < g_corpusRan; i++) {
		printf(" C%02u=%d", static_cast<unsigned>(i), g_deferralsByCorpusCase[i]);
	}
	printf("\n");

	// The floor the corpus stage did not have. Every song the packer staged has to have RUN -- not
	// "as many as a per-index existence probe happened to find", which is a count that can quietly
	// go to zero and take fourteen real songs with it while the run stays green.
	if (g_corpusRan != g_corpusExpected) {
		g_report.fail("[songPreviewAB]: the packer staged %zu corpus song(s) and only %zu ran", g_corpusExpected,
		              g_corpusRan);
	}
	if (g_corpusRan > 0 && g_corpusRendered == 0) {
		g_report.fail("[songPreviewAB]: %zu corpus song(s) ran and not one of them rendered artwork -- the corpus "
		              "leg proved nothing",
		              g_corpusRan);
	}
	printf("SP-ACQUIRE-SUMMARY loads=%d dispatches=%d\n", g_acqLoads, acqDispatches());

	// No synchronous browser directory operation may begin on the interaction tier after boot. Every listing above went
	// through the channel; a count here means one of them did not. (In an alpha or beta build the first one freezes
	// the run instead, which fails it just as surely.)
	const int32_t tier = deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Browser);
	printf("SP-TIER browser=%d\n", tier);
	if (tier != 0) {
		g_report.fail("TIER %d browser directory operation(s) began synchronously after boot", tier);
	}

	g_report.printResult();
	fflush(stdout);
}

} // namespace

extern "C" {

void deluge_scenario_song_preview_ab_begin(void) {
	g_stage = Stage::Cases;
	g_swapStep = SwapStep::RehearseRequest;
	g_swapWaited = 0;
	g_swapCollectDeferrals = 0;
	g_swapFailed = false;
	g_caseIndex = 0;
	g_corpusIndex = 0;
	g_corpusRan = 0;
	g_corpusRendered = 0;
	g_corpusExpected = 0;
	g_corpusIsJson = {};
	g_corpusCountDispatched = false;
	g_corpusCountFailed = false;
	g_caseStarted = false;
	g_caseSettled = false;
	g_caseTicks = 0;
	g_caseDeferrals = 0;
	g_windowDeferrals = 0;
	g_reference = Reference{};
	g_referenceDispatched = false;
	g_report.reset();
	g_stepDone = true;
	g_summaryPrinted = false;
	g_deferralsByCase.fill(0);
	g_deferralsByCorpusCase.fill(0);
	g_listingStep = ListingStep::Fixture;
	g_listingRunning = false;
	g_listingWait.restart();
	g_listingRuns = 0;
	g_runRequestsBefore = 0;
	g_runOpensBefore = 0;
	g_slotCallsBefore = 0;
	g_mountNoticesBefore = 0;
	g_itemsWhenRunBegan = 0;
	g_sawBlankWhileSuspended = false;
	g_byPathStep = ByPathStep::Open;
	g_byPathTicks = 0;
	restartByPathWait();
	g_listingFailuresBefore = 0;
	g_byPathBefore = {};
	g_reloadTurns = 0;
	g_reloadBefore = {};
	g_reloadKeptWhilePending = false;
	g_reloadsRunBefore = 0;
	g_dxStep = DxStep::Fixture;
	g_dxTicks = 0;
	g_dxListingWait.restart();
	g_dxLoadWait.restart();
	g_dxLandWait.restart();
	g_dxGiveUpsBefore = 0;
	g_previewStallStep = PreviewStallStep::Start;
	g_openScrollStep = OpenScrollStep::Start;
	g_openScrollPendingAtTimer = false;
	g_acquireStep = AcquireStep::Fixture;
	g_acqLoads = 0;
	g_acqReferenceName.clear();
	g_viewClip = nullptr;
	g_acqViewBefore = 0;

	// Line-buffer stdout for the rest of the run. The platform driver ends the process with a raw
	// `exit_group` syscall, which flushes NOTHING of C's stdio -- so a block-buffered stdout, which is
	// what stdout is whenever this harness's output is piped, discards every line this scenario
	// printed. Losing exactly the output the gate diffs.
	setvbuf(stdout, nullptr, _IOLBF, 0);
	printf("SP-BEGIN cases=%zu\n", kCases.size());
}

bool deluge_scenario_song_preview_ab_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_song_preview_ab_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}

	g_stepDone = false;
	switch (g_stage) {
	case Stage::Cases:
		runCasesTick();
		break;
	case Stage::Window:
		runWindowTick();
		break;
	case Stage::CorpusCount:
		runCorpusCountTick();
		break;
	case Stage::Corpus:
		runCorpusTick();
		break;
	case Stage::Swap:
		runSwapTick();
		if (g_swapStep == SwapStep::Finished) {
			finishSwapStage();
			g_stage = Stage::Listing;
		}
		break;
	case Stage::Listing:
		runListingTick();
		if (g_listingStep == ListingStep::Finished) {
			g_stage = Stage::Acquire;
		}
		break;
	case Stage::Acquire:
		runAcquireTick();
		if (g_acquireStep == AcquireStep::Finished) {
			g_stage = Stage::OpenScroll;
		}
		break;
	case Stage::OpenScroll:
		runOpenScrollTick();
		if (g_openScrollStep == OpenScrollStep::Finished) {
			g_stage = Stage::Dx;
		}
		break;
	case Stage::Dx:
		runDxTick();
		if (g_dxStep == DxStep::Finished) {
			g_stage = Stage::PreviewStall;
		}
		break;
	case Stage::PreviewStall:
		runPreviewStallTick();
		if (g_previewStallStep == PreviewStallStep::Finished) {
			g_stage = Stage::ByPath;
		}
		break;
	case Stage::ByPath:
		runByPathTick();
		if (g_byPathStep == ByPathStep::Finished) {
			g_stage = Stage::Done;
			printSummary();
			g_summaryPrinted = true;
		}
		break;
	case Stage::Done:
		break;
	}

	// Everything above runs on the UI tier, which is where the browser calls these from. Nothing this tick queued runs
	// anywhere else: the step is done when the tick returns.
	g_stepDone = true;
}

bool deluge_scenario_song_preview_ab_step_done(void) {
	return g_stepDone;
}

int32_t deluge_scenario_song_preview_ab_failures(void) {
	return g_report.failures();
}

} // extern "C"
