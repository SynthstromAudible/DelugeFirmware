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
/// @brief Host-only C ABI for the song-load channel gate: save a song carrying a distinctive value,
///        load it back through the REAL song loader, and require both that the value returns and
///        that the read went through the storage channel.
///
/// ## Why this gate exists at all
///
/// A load that brings back the right song says nothing about how its bytes arrived. This gate pins
/// the whole-file staging read the song load depends on: a gate that only checks what came back would
/// stay green with that read broken in any way that still produced the song.
///
/// ## Why the assertion is a VALUE from inside the song
///
/// The two cheaper signals are both known-bad. The song's NAME is written by the finished song save from the
/// entered text, so it matches whether or not the load happened. Object IDENTITY -- "is `currentSong`
/// a different object afterwards" -- returns false even on a clean tree in the save round-trip's
/// shape, so it cannot separate a real load from a retained one either.
///
/// `insideWorldTickMagnitude` is saved as `inputTickMagnitude` and read back by `Song::readFromFile`,
/// so it can only be right if bytes came off the card and were parsed. The scenario deliberately
/// stamps a DIFFERENT value over it after saving and before loading: without that, the value could be
/// correct merely because nothing ever changed it.
///
/// @note Runs as a STEP MACHINE: the gesture only starts the load, which `loadRoutine()` then
///       advances across ticks, so every check reads its result on a LATER tick than the gesture
///       that caused it.
///
/// @note `DELUGE_HOST`-only, compiled into `deluge_app` (the harness directory is globbed into the
///       app's sources). Inert unless called.

#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_runtime.h"
#include "libdeluge/file_io.h"
#include "ports/view.h"
#include "project/lane_write_scope.h"
#include "project/song_settings.h"
#include "runtime/app_loop.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "session_clips.h"
#include "ui/scenes/root_kinds.h"

#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "gui/ui/song_browsers.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "hid/display/display.h"
#include "io/file.hpp"
#include "libdeluge/file_bytes.h"     // deluge_file_bytes_set_latency_ms
#include "libdeluge/file_directory.h" // deluge_file_directory_set_latency_ms
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/host_lister.h"
#include "ports/song_browser_ports.h"
#include "processing/engines/audio_engine.h"
#include "processing/stem_export/stem_export.h"
#include "scenarios/guest_drive.h"
#include "storage/browse/walks/next_song_listing.h"
#include "storage/byte_channel.h" // bytes::interactionTierIo
#include "storage/directory_open.h"
#include "storage/document_format.h"
#include "storage/flash_storage.h"
#include "storage/load/cancel_result.h"
#include "storage/load/song_actions.h"
#include "storage/load/song_loader.h"
#include "storage/save/document_saver.h"
#include "storage/save/song_saver.h"
#include "storage/storage_manager.h"
#include "ui/scenes/bind/ports/song_load.h"
#include "ui/scenes/song_load/song_load_scene.h"
#include "ui/shell/gesture.h"
#include <cstdint>
#include <cstdio>
#include <expected>
#include <optional>
#include <string>

using deluge::storage::load::recordLastOpened;
using deluge::storage::load::songLoader;
using deluge::storage::load::SongLoader;

using deluge::storage::save::documentSaver;
using deluge::storage::save::songSaver;

// The GUI headers above reach `third_party/printf/printf.h`, which soft-aliases `printf` to the embedded
// `printf_`. That implementation emits through `putchar_`, which the Rust BSP builds do not define --
// this harness links the Rust BSP and has no provider, so the alias turns every line this file
// writes into an undefined symbol at link time. Every one of those lines IS the gate's output.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(song_load_channel);

/// Drives the song save and load as the song browsers do: the save browser's ENTER hands the saver a request for the
/// typed name, and the load browser's ENTER hands the loader the song's path with the completion it gives a load.
/// Reads the loader's phase as a friend.
class SongLoadChannelProbe {
public:
	/// Put the save on a folder, with nothing typed yet.
	static bool openOn(const char* dir) {
		dir_ = dir;
		name_.clear();
		return true;
	}
	/// The save needs no listing: always false.
	static bool listingInProgress() { return false; }
	static void typeName(const char* name) { name_ = name; }
	/// What the save browser's ENTER starts, for the typed name.
	static void pressEnter() {
		songSaver.beginSave(
		    {
		        .mayOverwrite = false,
		        .collectingSamples = false,
		        .filePath =
		            dir_ + "/" + name_ + std::string{deluge::storage::extensionOf(deluge::storage::kSongSaveFormat)},
		        .enteredText = name_,
		        .dirPath = dir_,
		    },
		    nullptr);
	}
	/// The load browser's ENTER on the song at @p path: the gesture whose completion writes "last opened".
	static void pressLoadEnter(const char* path) { songLoader.beginLoad(path, recordLastOpened); }
	/// The load browser's BACK while its load stages: the load is asked to cancel.
	static void pressLoadBack() { (void)songLoader.cancelLoad(); }
	/// The path the load in flight stages.
	static const std::string& stagingPath() { return songLoader.stagingPath_; }

	/// Whether the song load is staging with its whole-file read outstanding: the byte channel holds the buffer.
	static bool stagingReadOutstanding() {
		return songLoader.loadPhase_ == SongLoader::LoadPhase::STAGE && songLoader.songStaging_.issued;
	}
	/// Whether the song load is past STAGE: BEGIN or later.
	static bool pastStaging() {
		return songLoader.loadPhase_ != SongLoader::LoadPhase::NONE
		       && songLoader.loadPhase_ != SongLoader::LoadPhase::STAGE
		       && songLoader.loadPhase_ != SongLoader::LoadPhase::LIST;
	}
	static int32_t phase() { return static_cast<int32_t>(songLoader.loadPhase_); }

private:
	static inline std::string dir_;
	static inline std::string name_;
};

namespace {

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

constexpr const char* kSaveDir = "SONGS";
constexpr const char* kSaveName = "SLTEST01";
/// The second song the next-song legs save beside the first, so the folder has a neighbour to step to.
constexpr const char* kNextName = "SLTEST02";
/// Where the setup's save lands: songs save in kSongSaveFormat.
const std::string kSavePathString =
    std::string{"SONGS/SLTEST01"} + std::string{deluge::storage::extensionOf(deluge::storage::kSongSaveFormat)};
const char* const kSavePath = kSavePathString.c_str();
const std::string kNextPathString =
    std::string{"SONGS/SLTEST02"} + std::string{deluge::storage::extensionOf(deluge::storage::kSongSaveFormat)};
const char* const kNextPath = kNextPathString.c_str();
/// The one sample the gate's song carries. Without it the load's sample passes walk a song that demands nothing,
/// and every leg about them would pass by having nothing asked of it (measured: the boot song is one instrument
/// clip and no audio clips at all).
constexpr const char* kSongSample = "SAMPLES/SL/SLSONG.WAV";

/// The value stamped into the song before saving, and required back after loading. Distinctive
/// enough that no default produces it.
constexpr int32_t kProbeMagnitude = 3;
/// Stamped over it AFTER the save and BEFORE the load, so a correct reading afterwards can only come
/// from bytes that were read and parsed -- not from the value simply never having been disturbed.
constexpr int32_t kDecoyMagnitude = -2;

enum class Stage : uint8_t {
	Fixture,
	FixtureWait,
	Mark,
	SaveWait,
	SaveCheck,
	Decoy,
	LoadBack,
	CancelStart,
	CancelWait,
	CancelAfter,
	RefuseStart,
	LoadBackWait,
	LastOpenedWait,
	ReportLoad,
	NextFixtureSave,
	NextFixtureSaveWait,
	NextFixtureLoad,
	NextFixtureLoadWait,
	NextFixtureList,
	NextList,
	NextListWait,
	NextListLoadWait,
	NextCancel,
	NextSelect,
	NextSelectWait,
	NextLanding,
	NextLandingWait,
	NextStemExport,
	NextStemExportWait,
	NextOtherAnimation,
	NextOtherAnimationWait,
	NextRename,
	NextRenameWait,
	NextStall,
	NextStallWait,
	NextYield,
	NextYieldBrowserWait,
	NextYieldLoadWait,
	NextUnsaved,
	NextClear,
	Final,
	Done,
};

Stage g_stage = Stage::Fixture;
bool g_stepDone = false;
bool g_summaryPrinted = false;
bool g_setupFailed = false;
ScenarioReport g_report{"SL"};
int32_t g_expectedMagnitude = 0;
/// Whether the fixture's sample bound before the save. A song saved without it proves nothing on the way back.
bool g_fixtureBound = false;

/// The load is staged across ticks and then parsed and swapped in phases on this tier; 200000 ticks
/// is far past any real completion and exists only so a wedge ends as a FAILURE with output rather
/// than as a silent timeout with none.
constexpr int32_t kMaxLoadTicks = 200000;
/// Ticks to wait for the save's file to appear before calling it absent.
constexpr int32_t kMaxSaveTicks = 20000;

/// The waits of the stage running (the save's file landing, the staging read being issued) and, kept apart because
/// SL-LOADED reports their sum, those of the load back: its browser's listing, its scroll-in, and the load itself.
Wait g_wait{g_report, "the save's file landing", kMaxSaveTicks};
Wait g_loadWait{g_report, "the load finishing", kMaxLoadTicks};

/// How long the byte channel holds each operation in the cancel-in-STAGE leg, so the staging read is still
/// outstanding when BACK is pressed. A tick is about a virtual millisecond.
constexpr uint32_t kHoldMs = 300;
/// Ticks the cancel-in-STAGE leg runs on after BACK, past every hold, to see that nothing of the dropped load comes
/// back. Not a wait: the property is that nothing of the dropped load comes back within this window, and no signal
/// says it will not.
constexpr int32_t kAfterTicks = 1000;
/// Ticks the completed load gets for its settings write to land. A fixed window: polling for the file would add card
/// reads to the step.
constexpr int32_t kSettingsTicks = 1000;

/// cancel_in_stage: the song and the UI in front before the load, and the staging buffers parked when BACK was pressed.
Song* g_songBefore = nullptr;
UI* g_uiBefore = nullptr;
int32_t g_orphansBefore = 0;
int32_t g_cancelTicks = 0;
/// cancel_after_begin: whether a cancel was tried past STAGE, and how it answered.
bool g_refuseTried = false;
/// Whether a next song held as the load began was still held when it finished.
bool g_nextHeldAfterLoad = false;
/// The next-song legs: their own wait (SL-LOADED reports `g_loadWait`'s ticks), the steps a listing took, the song
/// the folder's listing says follows SLTEST01, the lister that listed it, and the tier count before a leg.
Wait g_nextWait{g_report, "", kMaxLoadTicks};
int32_t g_nextSteps = 0;
uint64_t g_nextStartUs = 0;
std::string g_nextExpected;
deluge::ports::HostLister g_nextFixtureLister{deluge::ports::HostLister::Role::Walk};
deluge::storage::browse::NextSongListing g_nextFixtureListing;
int32_t g_tierBefore = 0;
/// How long the stall leg holds the listing's open: past the directory open's stall bound.
constexpr uint32_t kNextStallHoldMs = 30000;
/// NEXT-RENAME: the song's name before the leg renamed it.
std::string g_nameBefore;
/// Where the wait for a started load goes on to.
Stage g_afterSelect = Stage::NextLanding;
/// SL-NEXT-YIELD: the yields counted before it, and the error notices raised while it ran.
int32_t g_yieldsBefore = 0;
int32_t g_errorNotices = 0;
/// How long the directory channel holds each open in the next-song legs: long enough to see LIST waiting on it.
constexpr uint32_t kNextHoldMs = 200;
/// The virtual time a held listing must take at least: most of the hold.
constexpr uint64_t kNextHeldUs = 180'000;

/// The startup-song mode before the cancel-in-STAGE leg set LASTOPENED, put back after it.
StartupSongMode g_startupModeBefore = StartupSongMode::BLANK;

/// Where the settings that carry "last opened" live. A load that never happened must not write them.
constexpr const char* kSettingsPath = "SETTINGS/CommunityFeatures.XML";

bool fileExists(const char* path) {
	return deluge::io::File::open(path, DELUGE_FILE_READ).has_value();
}

void runTick() {
	switch (g_stage) {
	case Stage::Fixture: {
		// Start from a known-absent target so the save is genuinely the "free name" case.
		(void)deluge::io::mkdir(kSaveDir);
		(void)deluge::io::unlink(kSavePath);
		// The save pushes UIs that need a root UI beneath them; this harness boots without one. Session view
		// rather than arranger view because an AudioClip is about to become the current clip, and the clip
		// views dereference getCurrentInstrumentClip() unconditionally when they draw (a SIGSEGV inside
		// setKnobIndicatorLevels()).
		change_root(deluge::ui::scenes::root_kind::kSession);
		// Give the song its sample BEFORE the save, through the same gesture the session view's own
		// new-audio-clip does. The saved document then names the file, and loading it back has to bind it.
		if (auto* clip = static_cast<AudioClip*>(scenario_session::new_audio_clip(0)); clip != nullptr) {
			clip->sampleHolder.filePath = kSongSample;
			(void)clip->sampleHolder.loadFile(false, false, true);
			clip->syncSampleRecordFromEngine(); // the save writes the clip's record, not the holder
			g_fixtureBound = clip->sampleHolder.audioFile != nullptr;
		}
		(void)SongLoadChannelProbe::openOn(kSaveDir);
		g_stage = Stage::FixtureWait;
		break;
	}
	case Stage::FixtureWait: {
		if (!SongLoadChannelProbe::listingInProgress()) {
			g_stage = Stage::Mark;
		}
		break;
	}
	case Stage::Mark: {
		// Stamp the value, then save through the REAL ENTER gesture.
		{
			const deluge::project::DefaultWriteScope seed{
			    deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			deluge::project::SongSettings written = currentSong->settings();
			written.clock_scale = kProbeMagnitude;
			currentSong->writeSettings(written);
		}
		g_expectedMagnitude = currentSong->getInputTickMagnitude();
		SongLoadChannelProbe::typeName(kSaveName);
		SongLoadChannelProbe::pressEnter();
		g_stage = Stage::SaveWait;
		break;
	}
	case Stage::SaveWait: {
		// Wait for the save to FINISH, not merely for its file to appear. A song save writes its file,
		// then reads it back, then finishes, and a load begun before that finish would run beside the
		// save still in flight. The bound stays: a save that never lands must end the run with a report,
		// not a timeout.
		const bool saveIdle = !songSaver.collectInFlight() && !songSaver.docInFlight() && !documentSaver.inFlight();
		switch (g_wait.poll(saveIdle && fileExists(kSavePath))) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			g_stage = Stage::SaveCheck;
			break;
		case WaitState::Expired:
			// The decoy never gets stamped on this path, so the magnitude still reads correct and SL-LOADED below
			// would report a PASS for a load that never ran. Say so instead.
			g_setupFailed = true;
			g_stage = Stage::ReportLoad;
			break;
		}
		break;
	}
	case Stage::SaveCheck: {
		printf("SL-SETUP saved=%s magnitude=%d\n", kSavePath, g_expectedMagnitude);
		g_stage = Stage::Decoy;
		break;
	}
	case Stage::Decoy: {
		// Overwrite the value in memory. From here, reading it back correctly REQUIRES a real parse.
		{
			const deluge::project::DefaultWriteScope seed{
			    deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			deluge::project::SongSettings written = currentSong->settings();
			written.clock_scale = kDecoyMagnitude;
			currentSong->writeSettings(written);
		}
		g_stage = Stage::LoadBack;
		break;
	}
	case Stage::LoadBack: {
		currentSong->setSongFullPath(kSavePath);
		g_stage = Stage::CancelStart;
		break;
	}
	case Stage::CancelStart: {
		// cancel_in_stage: the song plays while the load stages, with the byte channel holding its read.
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		g_songBefore = currentSong;
		g_uiBefore = deluge::gui::ui::shellRuntime().currentHost();
		g_orphansBefore = StorageManager::orphanedStagingCount();
		// With LASTOPENED, a finished load records the song in the settings file. Start without one, so a write
		// for a load that never happened shows up as the file appearing.
		g_startupModeBefore = FlashStorage::defaultStartupSongMode;
		FlashStorage::defaultStartupSongMode = StartupSongMode::LASTOPENED;
		(void)deluge::io::unlink(kSettingsPath);
		deluge_file_bytes_set_latency_ms(kHoldMs);
		// The real ENTER, so the load carries the completion that gesture gives it.
		SongLoadChannelProbe::pressLoadEnter(kSavePath);
		g_wait = Wait{g_report, "the load issuing its staging read", kMaxLoadTicks};
		g_stage = Stage::CancelWait;
		break;
	}
	case Stage::CancelWait: {
		const bool outstanding = SongLoadChannelProbe::stagingReadOutstanding();
		if (!outstanding && !songLoader.loadInFlight()) {
			g_report.fail("CANCEL the load ended without reaching its staging read (phase=%d)",
			              SongLoadChannelProbe::phase());
			deluge_file_bytes_set_latency_ms(0);
			g_stage = Stage::ReportLoad;
			break;
		}
		const WaitState issued = g_wait.poll(outstanding);
		if (issued == WaitState::Pending) {
			break;
		}
		if (issued == WaitState::Expired) {
			deluge_file_bytes_set_latency_ms(0);
			g_stage = Stage::ReportLoad;
			break;
		}
		SongLoadChannelProbe::pressLoadBack();
		const bool dropped = !songLoader.loadInFlight();
		// A load cancelled while it stages has taken nothing down: what was in front of it still is.
		const bool browserStayed =
		    deluge::gui::ui::shellRuntime().currentHost() == g_uiBefore && deluge::ports::view::none_held();
		const bool songKept = currentSong == g_songBefore && currentSong->settings().clock_scale == kDecoyMagnitude;
		const bool playing = playbackHandler.isEitherClockActive();
		const bool animation = deluge::base::notify::working_up();
		const int32_t parked = StorageManager::orphanedStagingCount() - g_orphansBefore;
		printf("SL-CANCEL-BACK dropped=%d browserStayed=%d songKept=%d playing=%d animation=%d parked=%d\n",
		       dropped ? 1 : 0, browserStayed ? 1 : 0, songKept ? 1 : 0, playing ? 1 : 0, animation ? 1 : 0, parked);
		if (!dropped || !browserStayed) {
			g_report.fail("CANCEL BACK while the song load staged did not drop it and leave the browser where it was");
		}
		if (!songKept || !playing || animation) {
			g_report.fail("CANCEL the cancel did not leave the current song playing with nothing shown");
		}
		if (parked != 1) {
			g_report.fail("CANCEL the staging buffer the byte channel still writes was not parked");
		}
		deluge_file_bytes_set_latency_ms(0);
		g_cancelTicks = 0;
		g_stage = Stage::CancelAfter;
		break;
	}
	case Stage::CancelAfter: {
		if (++g_cancelTicks < kAfterTicks) {
			break;
		}
		const bool songKept = currentSong == g_songBefore && currentSong->settings().clock_scale == kDecoyMagnitude;
		const bool playing = playbackHandler.isEitherClockActive();
		const bool browserStayed = deluge::gui::ui::shellRuntime().currentHost() == g_uiBefore;
		const int32_t parked = StorageManager::orphanedStagingCount() - g_orphansBefore;
		const deluge::storage::CancelResult idle = songLoader.cancelLoad();
		printf("SL-CANCEL songKept=%d playing=%d browserStayed=%d inFlight=%d parked=%d idleCancel=%d\n",
		       songKept ? 1 : 0, playing ? 1 : 0, browserStayed ? 1 : 0, songLoader.loadInFlight() ? 1 : 0, parked,
		       static_cast<int>(idle));
		if (!songKept || !playing || !browserStayed || songLoader.loadInFlight()) {
			g_report.fail("CANCEL the cancelled load came back, or the current song stopped playing");
		}
		if (parked != 0) {
			g_report.fail("CANCEL the parked staging buffer was not freed once the byte channel let it go");
		}
		if (idle != deluge::storage::CancelResult::Stale) {
			g_report.fail("CANCEL a cancel with no load in flight was not Stale");
		}
		const bool settingsWritten = fileExists(kSettingsPath);
		printf("SL-CANCEL-LASTOPENED settingsWritten=%d\n", settingsWritten ? 1 : 0);
		if (settingsWritten) {
			g_report.fail("CANCEL the cancelled load recorded \"last opened\" for a song that never loaded");
		}
		playbackHandler.endPlayback();
		g_stage = Stage::RefuseStart;
		break;
	}
	case Stage::RefuseStart: {
		// cancel_after_begin: the load that brings the song back is asked to cancel once it is past STAGE. Through
		// the real ENTER as well, still with LASTOPENED: this load completes, and must record the song.
		// SL-NEXT: a next song a MIDI NEXT_SONG left held behind a take or a slice must not outlive the song the user
		// replaces; `main` loads a NEXT_SONG at once, so one never fires after a manual load.
		playbackHandler.nextSongPending_ = true;
		SongLoadChannelProbe::pressLoadEnter(kSavePath);
		g_loadWait = Wait{g_report, "the load finishing", kMaxLoadTicks};
		g_stage = Stage::LoadBackWait;
		break;
	}
	case Stage::LoadBackWait: {
		if (!g_refuseTried && SongLoadChannelProbe::pastStaging()) {
			g_refuseTried = true;
			const int32_t phase = SongLoadChannelProbe::phase();
			const deluge::storage::CancelResult result = songLoader.cancelLoad();
			const bool carriesOn = songLoader.loadInFlight() && SongLoadChannelProbe::pastStaging();
			printf("SL-REFUSED phase=%d result=%d carriesOn=%d\n", phase, static_cast<int>(result), carriesOn ? 1 : 0);
			if (result != deluge::storage::CancelResult::Refused || !carriesOn) {
				g_report.fail("REFUSED a cancel past STAGE was not refused, or stopped the load");
			}
		}
		// loadInFlight(), NOT isLoadingSong(): the latter is also true while the song browser is up, so
		// with a browser open it would never go false and this gate would hang rather than report.
		const WaitState finished = g_loadWait.poll(!songLoader.loadInFlight());
		if (finished == WaitState::Pending) {
			break;
		}
		if (finished == WaitState::Expired) {
			g_stage = Stage::ReportLoad;
			break;
		}
		g_nextHeldAfterLoad = playbackHandler.nextSongPending_;
		playbackHandler.nextSongPending_ = false;
		if (!g_refuseTried) {
			g_report.fail("REFUSED the load finished before a cancel past STAGE could be tried");
		}
		g_cancelTicks = 0;
		g_stage = Stage::LastOpenedWait;
		break;
	}
	case Stage::LastOpenedWait: {
		// The settings write is handed to the byte channel as the load ends; give it time to land.
		if (++g_cancelTicks < kSettingsTicks) {
			break;
		}
		const bool settingsWritten = fileExists(kSettingsPath);
		printf("SL-LOADED-LASTOPENED settingsWritten=%d\n", settingsWritten ? 1 : 0);
		if (!settingsWritten) {
			g_report.fail("LOADED the completed load did not record \"last opened\"");
		}
		FlashStorage::defaultStartupSongMode = g_startupModeBefore;
		g_stage = Stage::ReportLoad;
		break;
	}
	case Stage::ReportLoad: {
		const int32_t observed = (currentSong != nullptr) ? currentSong->getInputTickMagnitude() : 0;
		if (g_setupFailed) {
			// The decoy was never stamped, so `observed` proves nothing either way.
			printf("SL-LOADED skipped -- the setup never produced a song to load\n");
		}
		else {
			printf("SL-LOADED magnitude=%d wanted=%d ticks=%d\n", observed, g_expectedMagnitude, g_loadWait.ticks());
		}
		if (!g_setupFailed && observed != g_expectedMagnitude) {
			g_report.fail("LOADED the song did not come back off the card -- a value stamped over in "
			              "memory before the load was not restored by it");
		}
		// SL-ORDER. The song's sample is bound by the time the load ends -- the pass that binds it may move between
		// tiers, and what it achieves must not.
		int32_t audioClips = 0;
		int32_t boundHolders = 0;
		if (currentSong != nullptr) {
			for (Clip* clip : AllClips::everywhere(currentSong)) {
				if (clip->type == ClipType::AUDIO) {
					audioClips++;
					boundHolders += (((AudioClip*)clip)->sampleHolder.audioFile != nullptr) ? 1 : 0;
				}
			}
		}
		printf("SL-ORDER fixtureBound=%d audioClips=%d bound=%d\n", g_fixtureBound ? 1 : 0, audioClips, boundHolders);
		if (!g_fixtureBound || audioClips != 1 || boundHolders != 1) {
			g_report.fail("ORDER the song's sample did not come back bound");
		}
		printf("SL-NEXT heldAfterLoad=%d\n", g_nextHeldAfterLoad ? 1 : 0);
		if (g_nextHeldAfterLoad) {
			g_report.fail("NEXT a next song held before the load was still held after it");
		}
		g_stage = g_setupFailed ? Stage::Final : Stage::NextFixtureSave;
		break;
	}
	// ── The MIDI next song ──────────────────────────────────────────────────────────────────────────────────────────
	// NEXT_SONG lists the current song's folder through a lister that gives the channel to every other (LIST), then
	// checks again and starts the load. SLTEST01 is current here, loaded back by the legs above.
	case Stage::NextFixtureSave: {
		// A second song beside the first, so the folder holds a neighbour. A run that died may have left one, and the
		// save does not overwrite.
		(void)deluge::io::unlink(kNextPath);
		(void)SongLoadChannelProbe::openOn(kSaveDir);
		SongLoadChannelProbe::typeName(kNextName);
		SongLoadChannelProbe::pressEnter();
		g_nextWait = Wait{g_report, "the second song's save", kMaxSaveTicks};
		g_stage = Stage::NextFixtureSaveWait;
		break;
	}
	case Stage::NextFixtureSaveWait: {
		const bool saveIdle = !songSaver.collectInFlight() && !songSaver.docInFlight() && !documentSaver.inFlight();
		const WaitState saved = g_nextWait.poll(saveIdle && fileExists(kNextPath));
		if (saved == WaitState::Pending) {
			break;
		}
		g_stage = saved == WaitState::Met ? Stage::NextFixtureLoad : Stage::Final;
		break;
	}
	case Stage::NextFixtureLoad: {
		// The save made SLTEST02 the current song's name: load SLTEST01 back, so it is the song NEXT_SONG steps from.
		SongLoadChannelProbe::pressLoadEnter(kSavePath);
		g_nextWait = Wait{g_report, "SLTEST01 loading back", kMaxLoadTicks};
		g_stage = Stage::NextFixtureLoadWait;
		break;
	}
	case Stage::NextFixtureLoadWait: {
		const WaitState loaded = g_nextWait.poll(!songLoader.loadInFlight());
		if (loaded == WaitState::Pending) {
			break;
		}
		if (loaded == WaitState::Expired) {
			g_stage = Stage::Final;
			break;
		}
		// The card's SONGS is shared with other gates and may hold other songs: the neighbour is read off the folder,
		// through the same pick, not assumed.
		g_nextFixtureListing.arm(
		    g_nextFixtureLister, kSaveDir,
		    std::string{kSaveName} + std::string{deluge::storage::extensionOf(deluge::storage::kSongSaveFormat)}, 1);
		g_nextWait = Wait{g_report, "SONGS listed for the expected next song", kMaxLoadTicks};
		g_stage = Stage::NextFixtureList;
		break;
	}
	case Stage::NextFixtureList: {
		const WaitState listed = g_nextWait.poll(!g_nextFixtureListing.tick());
		if (listed == WaitState::Pending) {
			break;
		}
		g_nextExpected = g_nextFixtureListing.result().value_or("");
		printf("SL-NEXT-FIXTURE expected=%s\n", g_nextExpected.c_str());
		if (listed == WaitState::Expired || g_nextExpected.empty()) {
			g_report.fail("NEXT-FIXTURE SONGS gave no song after %s", kSaveName);
			g_stage = Stage::Final;
			break;
		}
		g_stage = Stage::NextList;
		break;
	}
	case Stage::NextList: {
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		deluge_file_directory_set_latency_ms(kNextHoldMs);
		g_tierBefore = deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Browser);
		currentSong->loadNextSong();
		const bool listing = songLoader.listingNextSong();
		// A second NEXT_SONG while the first lists is ignored, as during any load: the listing goes on unchanged.
		currentSong->loadNextSong();
		const bool stillListing = songLoader.listingNextSong();
		if (!stillListing) {
			g_report.fail("NEXT-LIST a second NEXT_SONG during the listing disturbed it");
		}
		const bool staging = songLoader.state() == SongLoader::State::Staging;
		const bool animation = deluge::base::notify::working_up();
		if (!listing || !staging || !animation) {
			g_report.fail("NEXT-LIST NEXT_SONG did not start listing as a Staging load with the animation up "
			              "(listing=%d staging=%d animation=%d)",
			              listing ? 1 : 0, staging ? 1 : 0, animation ? 1 : 0);
		}
		g_nextSteps = 0;
		g_nextStartUs = deluge::runtime::nowUs();
		g_nextWait = Wait{g_report, "NEXT_SONG's listing", kMaxLoadTicks};
		g_stage = Stage::NextListWait;
		break;
	}
	case Stage::NextListWait: {
		const WaitState listed = g_nextWait.poll(!songLoader.listingNextSong());
		if (listed == WaitState::Pending) {
			++g_nextSteps;
			break;
		}
		deluge_file_directory_set_latency_ms(0);
		const std::string want = std::string{kSaveDir} + "/" + g_nextExpected;
		const std::string& path = SongLoadChannelProbe::stagingPath();
		const int32_t tierDelta =
		    deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Browser) - g_tierBefore;
		const uint64_t heldUs = deluge::runtime::nowUs() - g_nextStartUs;
		printf("SL-NEXT-LIST steps=%d heldUs=%llu path=%s want=%s tierDelta=%d\n", g_nextSteps,
		       static_cast<unsigned long long>(heldUs), path.c_str(), want.c_str(), tierDelta);
		if (heldUs < kNextHeldUs || path != want || !songLoader.loadInFlight() || tierDelta != 0) {
			g_report.fail("NEXT-LIST NEXT_SONG's load did not wait for its listing, through the channel, and start on "
			              "the song after the current one");
		}
		// Stopped, so the load swaps in as soon as it is read rather than waiting for a launch.
		playbackHandler.endPlayback();
		g_nextWait = Wait{g_report, "NEXT_SONG's load", kMaxLoadTicks};
		g_stage = Stage::NextListLoadWait;
		break;
	}
	case Stage::NextListLoadWait: {
		const WaitState loaded = g_nextWait.poll(!songLoader.loadInFlight());
		if (loaded == WaitState::Pending) {
			break;
		}
		g_stage = Stage::NextCancel;
		break;
	}
	case Stage::NextCancel: {
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		deluge_file_directory_set_latency_ms(kNextHoldMs);
		const deluge::ui::shell::Gestures modeBefore = deluge::ports::view::gestures();
		currentSong->loadNextSong();
		const bool listing = songLoader.listingNextSong();
		const deluge::storage::CancelResult result = songLoader.cancelLoad();
		const bool dropped = !songLoader.loadInFlight() && !songLoader.listingNextSong();
		const bool animation = deluge::base::notify::working_up();
		printf("SL-NEXT-CANCEL listing=%d result=%d dropped=%d animation=%d\n", listing ? 1 : 0,
		       static_cast<int>(result), dropped ? 1 : 0, animation ? 1 : 0);
		if (!listing || result != deluge::storage::CancelResult::Cancelled || !dropped || animation
		    || deluge::ports::view::gestures() != modeBefore) {
			g_report.fail("NEXT-CANCEL a cancel while NEXT_SONG listed did not drop it with nothing shown");
		}
		deluge_file_directory_set_latency_ms(0);
		g_stage = Stage::NextSelect;
		break;
	}
	case Stage::NextSelect: {
		deluge_file_directory_set_latency_ms(kNextHoldMs);
		currentSong->loadNextSong();
		const bool listing = songLoader.listingNextSong();
		// The browser's Select, through the port the song load scene calls.
		const auto took = deluge::ports::song_load().begin(kSavePath);
		const bool onSelected = songLoader.loadInFlight() && !songLoader.listingNextSong()
		                        && SongLoadChannelProbe::stagingPath() == kSavePathString;
		printf("SL-NEXT-SELECT listing=%d took=%d onSelected=%d\n", listing ? 1 : 0, took.has_value() ? 1 : 0,
		       onSelected ? 1 : 0);
		if (!listing || !took.has_value() || !onSelected) {
			g_report.fail("NEXT-SELECT the browser's Select did not take over from NEXT_SONG's listing");
		}
		deluge_file_directory_set_latency_ms(0);
		playbackHandler.endPlayback(); // swapped in as soon as it is read
		g_nextWait = Wait{g_report, "the selected song's load", kMaxLoadTicks};
		g_stage = Stage::NextSelectWait;
		break;
	}
	case Stage::NextSelectWait: {
		const WaitState loaded = g_nextWait.poll(!songLoader.loadInFlight());
		if (loaded == WaitState::Pending) {
			break;
		}
		g_stage = g_afterSelect;
		break;
	}
	case Stage::NextLanding: {
		// The clock stops while the listing is out: in the same step, so no answer can land the listing first.
		if (!playbackHandler.isEitherClockActive()) {
			playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		}
		deluge_file_directory_set_latency_ms(kNextHoldMs);
		currentSong->loadNextSong();
		if (!songLoader.listingNextSong()) {
			g_report.fail("NEXT-LANDING NEXT_SONG did not start listing");
		}
		playbackHandler.endPlayback();
		g_nextWait = Wait{g_report, "NEXT_SONG's listing landing on a stopped clock", kMaxLoadTicks};
		g_stage = Stage::NextLandingWait;
		break;
	}
	case Stage::NextLandingWait: {
		const WaitState listed = g_nextWait.poll(!songLoader.listingNextSong());
		if (listed == WaitState::Pending) {
			break;
		}
		const bool dropped = !songLoader.loadInFlight();
		const bool animation = deluge::base::notify::working_up();
		printf("SL-NEXT-LANDING dropped=%d animation=%d\n", dropped ? 1 : 0, animation ? 1 : 0);
		if (!dropped || animation) {
			g_report.fail("NEXT-LANDING a listing that landed on a stopped clock still started a load");
		}
		deluge_file_directory_set_latency_ms(0);
		g_stage = Stage::NextStemExport;
		break;
	}
	case Stage::NextStemExport: {
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		deluge_file_directory_set_latency_ms(kNextHoldMs);
		currentSong->loadNextSong();
		if (!songLoader.listingNextSong()) {
			g_report.fail("NEXT-STEM NEXT_SONG did not start listing");
		}
		// A stem export begun while the listing is out: it holds what a swap would free.
		stemExport.processStarted = true;
		g_nextWait = Wait{g_report, "NEXT_SONG's listing landing under a stem export", kMaxLoadTicks};
		g_stage = Stage::NextStemExportWait;
		break;
	}
	case Stage::NextStemExportWait: {
		const WaitState listed = g_nextWait.poll(!songLoader.listingNextSong());
		if (listed == WaitState::Pending) {
			break;
		}
		const bool dropped = !songLoader.loadInFlight();
		stemExport.processStarted = false;
		printf("SL-NEXT-STEM dropped=%d\n", dropped ? 1 : 0);
		if (!dropped) {
			g_report.fail("NEXT-STEM a listing that landed under a stem export still started a load");
		}
		deluge_file_directory_set_latency_ms(0);
		g_stage = Stage::NextOtherAnimation;
		break;
	}
	case Stage::NextOtherAnimation: {
		// Another feature raises the working animation while the listing is out; the listing then ends with nothing
		// (the clock stops). The UI is live through LIST, so the animation is that feature's, and stays.
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		deluge_file_directory_set_latency_ms(kNextHoldMs);
		currentSong->loadNextSong();
		if (!songLoader.listingNextSong()) {
			g_report.fail("NEXT-ANIMATION NEXT_SONG did not start listing");
		}
		display->displayLoadingAnimationText("Working");
		playbackHandler.endPlayback();
		g_nextWait = Wait{g_report, "NEXT_SONG's listing ending under another animation", kMaxLoadTicks};
		g_stage = Stage::NextOtherAnimationWait;
		break;
	}
	case Stage::NextOtherAnimationWait: {
		const WaitState listed = g_nextWait.poll(!songLoader.listingNextSong());
		if (listed == WaitState::Pending) {
			break;
		}
		const bool kept = deluge::base::notify::working_up();
		printf("SL-NEXT-ANIMATION kept=%d loading=%d\n", kept ? 1 : 0, songLoader.loadInFlight() ? 1 : 0);
		if (!kept || songLoader.loadInFlight()) {
			g_report.fail("NEXT-ANIMATION a listing that ended with nothing took down another feature's animation");
		}
		display->removeWorkingAnimation();
		deluge_file_directory_set_latency_ms(0);
		g_stage = Stage::NextRename;
		break;
	}
	case Stage::NextRename: {
		// The current song is no longer the one the listing was asked over when it lands: nothing loads.
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		deluge_file_directory_set_latency_ms(kNextHoldMs);
		currentSong->loadNextSong();
		if (!songLoader.listingNextSong()) {
			g_report.fail("NEXT-RENAME NEXT_SONG did not start listing");
		}
		g_nameBefore = currentSong->project.metadata.name;
		currentSong->project.metadata.name = "SLRENAMED";
		g_nextWait = Wait{g_report, "NEXT_SONG's listing landing over another song", kMaxLoadTicks};
		g_stage = Stage::NextRenameWait;
		break;
	}
	case Stage::NextRenameWait: {
		const WaitState listed = g_nextWait.poll(!songLoader.listingNextSong());
		if (listed == WaitState::Pending) {
			break;
		}
		const bool dropped = !songLoader.loadInFlight();
		currentSong->project.metadata.name = g_nameBefore;
		printf("SL-NEXT-RENAME dropped=%d\n", dropped ? 1 : 0);
		if (!dropped) {
			g_report.fail("NEXT-RENAME a listing that landed over another song still started a load");
		}
		deluge_file_directory_set_latency_ms(0);
		g_stage = Stage::NextYield;
		break;
	}
	case Stage::NextStall: {
		// The card never answers the listing's open: it ends with the stall bound, silently, nothing loaded. Last of
		// the legs that list: the channel holds this open for its whole hold.
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		deluge_file_directory_set_latency_ms(kNextStallHoldMs);
		g_errorNotices = 0;
		deluge::base::notify::set_notice_observer(
		    [](const deluge::base::notify::Notice& n, deluge::base::notify::NoticeTurn turn) {
			    if (turn == deluge::base::notify::NoticeTurn::Pushed
			        && n.kind == deluge::base::notify::Notice::Kind::Error) {
				    ++g_errorNotices;
			    }
		    });
		currentSong->loadNextSong();
		if (!songLoader.listingNextSong()) {
			g_report.fail("NEXT-STALL NEXT_SONG did not start listing");
		}
		g_nextStartUs = deluge::runtime::nowUs();
		g_nextWait = Wait{g_report, "NEXT_SONG's listing giving up on a stalled card", kMaxLoadTicks};
		g_stage = Stage::NextStallWait;
		break;
	}
	case Stage::NextStallWait: {
		const WaitState listed = g_nextWait.poll(!songLoader.listingNextSong());
		if (listed == WaitState::Pending) {
			break;
		}
		deluge::base::notify::set_notice_observer(nullptr);
		const uint64_t tookUs = deluge::runtime::nowUs() - g_nextStartUs;
		const bool dropped = !songLoader.loadInFlight();
		const bool animation = deluge::base::notify::working_up();
		printf("SL-NEXT-STALL tookUs=%llu dropped=%d animation=%d errors=%d\n", static_cast<unsigned long long>(tookUs),
		       dropped ? 1 : 0, animation ? 1 : 0, g_errorNotices);
		if (!dropped || animation || g_errorNotices != 0 || tookUs < deluge::storage::kDirectoryStallUs) {
			g_report.fail("NEXT-STALL a listing on a stalled card did not end silently at the stall bound");
		}
		deluge_file_directory_set_latency_ms(0);
		playbackHandler.endPlayback();
		// After every leg whose listing must land: the channel still holds this open for the rest of its 30 s.
		g_stage = Stage::NextUnsaved;
		break;
	}
	case Stage::NextYield: {
		// The song browser opens and lists while NEXT_SONG asks: the next song's lister must give it the channel, so
		// the browser's listing lands unharmed and NEXT_SONG's after it.
		if (currentSong->project.metadata.name != kSaveName) {
			g_report.fail("NEXT-YIELD %s is not the current song", kSaveName);
		}
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		deluge_file_directory_set_latency_ms(kNextHoldMs);
		change_root(deluge::ui::scenes::root_kind::kSession); // the clip views draw the current audio clip as an
		                                                      // instrument clip
		(void)deluge::gui::ui::openSongBrowser(deluge::gui::ui::SongBrowser::Load);
		deluge::harness::guestTick();
		g_errorNotices = 0;
		deluge::base::notify::set_notice_observer(
		    [](const deluge::base::notify::Notice& n, deluge::base::notify::NoticeTurn turn) {
			    if (turn == deluge::base::notify::NoticeTurn::Pushed
			        && n.kind == deluge::base::notify::Notice::Kind::Error) {
				    ++g_errorNotices;
			    }
		    });
		g_yieldsBefore = deluge::ports::HostLister::yields();
		currentSong->loadNextSong();
		g_nextWait = Wait{g_report, "the song browser's listing beside NEXT_SONG's", kMaxLoadTicks};
		g_stage = Stage::NextYieldBrowserWait;
		break;
	}
	case Stage::NextYieldBrowserWait: {
		deluge::harness::guestTick();
		const WaitState listed = g_nextWait.poll(!deluge::ui::scenes::song_load::song_load_scene().defers_input());
		if (listed == WaitState::Pending) {
			break;
		}
		const bool browserUp = deluge::harness::guestTop(deluge::ui::scenes::song_load::kSongLoadSceneKind);
		const int32_t yields = deluge::ports::HostLister::yields() - g_yieldsBefore;
		printf("SL-NEXT-YIELD-BROWSER browserUp=%d errors=%d yields=%d\n", browserUp ? 1 : 0, g_errorNotices, yields);
		if (listed == WaitState::Expired || !browserUp || g_errorNotices != 0 || yields < 1) {
			g_report.fail("NEXT-YIELD the song browser's listing did not land unharmed while NEXT_SONG waited on it");
		}
		deluge::harness::guestClose();
		g_nextWait = Wait{g_report, "NEXT_SONG's listing after the browser's", kMaxLoadTicks};
		g_stage = Stage::NextYieldLoadWait;
		break;
	}
	case Stage::NextYieldLoadWait: {
		const WaitState listed = g_nextWait.poll(!songLoader.listingNextSong());
		if (listed == WaitState::Pending) {
			break;
		}
		const std::string want = std::string{kSaveDir} + "/" + g_nextExpected;
		const std::string& path = SongLoadChannelProbe::stagingPath();
		const bool started = songLoader.loadInFlight() && path == want;
		printf("SL-NEXT-YIELD started=%d path=%s want=%s errors=%d\n", started ? 1 : 0, path.c_str(), want.c_str(),
		       g_errorNotices);
		if (!started || g_errorNotices != 0) {
			g_report.fail("NEXT-YIELD NEXT_SONG's load did not start on the song after the current one once the "
			              "browser's listing had landed");
		}
		deluge::base::notify::set_notice_observer(nullptr);
		deluge_file_directory_set_latency_ms(0);
		playbackHandler.endPlayback(); // swapped in as soon as it is read
		g_nextWait = Wait{g_report, "NEXT_SONG's load after the browser", kMaxLoadTicks};
		g_stage = Stage::NextSelectWait;
		g_afterSelect = Stage::NextStall;
		break;
	}
	case Stage::NextUnsaved: {
		// Playing, so the refusal is the missing folder's and not the stopped clock's.
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		const std::string dirBefore = currentSong->project.metadata.dir_path;
		currentSong->project.metadata.dir_path.clear();
		currentSong->loadNextSong();
		const bool refused = !songLoader.loadInFlight() && !songLoader.listingNextSong();
		currentSong->project.metadata.dir_path = dirBefore;
		printf("SL-NEXT-UNSAVED refused=%d\n", refused ? 1 : 0);
		if (!refused) {
			g_report.fail("NEXT-UNSAVED NEXT_SONG over a song never saved did something");
		}
		g_stage = Stage::NextClear;
		break;
	}
	case Stage::NextClear: {
		// Last: the clear leaves a blank song and no playback.
		if (!playbackHandler.isEitherClockActive()) {
			playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		}
		deluge_file_directory_set_latency_ms(kNextHoldMs);
		currentSong->loadNextSong();
		const bool listing = songLoader.listingNextSong();
		deluge::storage::load::clearSong();
		const bool dropped = !songLoader.loadInFlight() && !songLoader.listingNextSong();
		printf("SL-NEXT-CLEAR listing=%d dropped=%d\n", listing ? 1 : 0, dropped ? 1 : 0);
		if (!listing || !dropped) {
			g_report.fail("NEXT-CLEAR Clear Song did not take over from NEXT_SONG's listing");
		}
		deluge_file_directory_set_latency_ms(0);
		g_stage = Stage::Final;
		break;
	}
	case Stage::Final: {
		printf("SL-SUMMARY served=%d channelTicks=%d\n", (int)StorageManager::stagingChannelServedOps(),
		       (int)AudioEngine::songStageTicks());
		// Leave the card as we found it. These harness images are keyed by fingerprint and SHARED with
		// other gates, so a song left behind here changes what THEIR browser listings see -- which is
		// exactly how this run broke save-roundtrip once, and the accumulation trap this project has
		// hit before with the streaming-scenario images.
		(void)deluge::io::unlink(kSavePath);
		(void)deluge::io::unlink(kNextPath);
		g_report.printResult();
		// The Rust runner ends a failing run with process::exit, which does NOT flush C stdio. These
		// lines ARE the gate's evidence, so losing them exactly when the gate fails is the one case
		// that must not happen.
		fflush(stdout);
		g_summaryPrinted = true;
		g_stage = Stage::Done;
		break;
	}
	case Stage::Done:
		break;
	}
}

} // namespace

extern "C" {

void deluge_scenario_song_load_channel_begin(void) {
	// Line-buffer stdout: piped into a script it is block-buffered by default, and the harness exits
	// without flushing C stdio, so every SL- line -- which IS this gate's output -- would be lost
	// exactly when the gate fails. Same reason save_roundtrip_scenario.cpp does it.
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Fixture;
	g_stepDone = false;
	g_summaryPrinted = false;
	g_setupFailed = false;
	g_report.reset();
	g_expectedMagnitude = 0;
	g_fixtureBound = false;
	g_songBefore = nullptr;
	g_orphansBefore = 0;
	g_cancelTicks = 0;
	g_refuseTried = false;
	g_nextHeldAfterLoad = false;
	g_startupModeBefore = StartupSongMode::BLANK;
	g_nextSteps = 0;
	g_nextExpected.clear();
	g_tierBefore = 0;
	g_nameBefore.clear();
	g_yieldsBefore = 0;
	g_errorNotices = 0;
	g_afterSelect = Stage::NextLanding;
}

bool deluge_scenario_song_load_channel_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_song_load_channel_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}
	g_stepDone = false;
	runTick();
	// Nothing this tick queued runs anywhere else: the step is done when the tick returns.
	g_stepDone = true;
}

bool deluge_scenario_song_load_channel_step_done(void) {
	return g_stepDone;
}

int32_t deluge_scenario_song_load_channel_failures(void) {
	return g_report.failures();
}

} // extern "C"
