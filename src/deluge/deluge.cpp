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

#include "deluge.h"
#include "app/hosts.h"
#include "base/notify/dirty_set.h"
#include "base/notify/message.h"
#include "boot_log.h"
#include "definitions_cxx.hpp"
#include "io/debug/event_drain.h"
#include "io/debug/halt_hook.h"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/midi/midi_settings_app.h"
#include "io/midi/midi_settings_files.h"
#include "io/usb/usb_audio.h"
#include "libdeluge/app.h"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/action/reversion.h"
#include "model/fx/chain_params.h"
#include "model/project_bridge/lane_write_hooks.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "ports/automation_view.h"
#include "ports/instrument_clip_view.h"
#include "ports/session_root.h"
#include "ports/shell_action_dispatch.h"
#include "ports/song_browsers.h"
#include "ports/view.h"
#include "project/edit_keep_alive.h"
#include "storage/browse/folder_import.h"
#include "storage/browse/sample_claim.h"
#include "storage/load/instrument_load.h"
#include "storage/load/pattern_loader.h"
#include "storage/load/song_loader.h"
#include "storage/save/save_job.h"
#include "ui/scenes/bind/ports/root_views.h"
import std.compat;
import deluge.base.log;
import deluge.base.contract;

using namespace deluge::site::literals;
#include <printf/printf.h> // IWYU pragma: keep this over rides printf with a non allocating version
#if DELUGE_STREAM_BENCH
#include "bench/stream_bench.h"
#endif
#if DELUGE_WAVETABLE_LOAD_BENCH
#include "bench/wavetable_load_bench.h"
#endif
#include "board_layout.hpp" // kNumericDisplayLength
#include "libdeluge/board.h"
#include "libdeluge/control_surface.h"
#include "libdeluge/display.h"
#include "libdeluge/signals.h"
#include "memory/general_memory_allocator.h"
#include "memory/memory_report.h"
#include "memory/plugin_memory.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/favourite/favourite_manager.h"
#include "model/output.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/render_requests.h"
#include "ports/ports.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "processing/players/player_block.h"
#include "processing/recording/foreground_recording.h"
#include "processing/stem_export/stem_export.h"
#include "runtime/app_loop.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/byte_channel.h"
#include "storage/flash_storage.h"
#include "storage/smsysex.h"
#include "storage/startup_song.h"
#include "storage/storage_manager.h"
#include "util/notify.h"
#include <stdlib.h>

#include "app/composition.h"
#include "app/entry.h"
#include "app/pad_timing.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/topology/topology_publication.h"
#include "model/topology/track_table.h"
#include "ports/shell_guest_services.h"
#include "ports/shell_slice_ops.h"
#include "runtime_log.h"
#include "ui/scenes/registry.h"

using deluge::runtime_log;

using deluge::storage::load::songLoader;

Song* currentSong = nullptr;
Song* preLoadedSong = nullptr;
std::atomic<bool> preLoadedSongIsComplete{false};

uint32_t timeNextGraphicsTick = 0;

int32_t voltageReadingLastTime = 65535 * 3300;
// The battery's level: 0 low, 1 on battery, 2 charged. The shell's battery LED shows it (`GlobalControls::leds`).
uint8_t batteryCurrentRegion = 2;
uint16_t batteryMV;

void inputRoutine() {
	// Check if mono output cable plugged in
	bool outputPluggedInL = deluge_signal_read(DELUGE_SIGNAL_LINE_OUT_DETECT_L);
	bool outputPluggedInR = deluge_signal_read(DELUGE_SIGNAL_LINE_OUT_DETECT_R);

	bool headphoneNow = deluge_signal_read(DELUGE_SIGNAL_HEADPHONE_DETECT);
	if (headphoneNow != AudioEngine::headphonesPluggedIn) {
		runtime_log::debug("headphone {}"_f, headphoneNow);
		AudioEngine::headphonesPluggedIn = headphoneNow;
	}

	// Mic detect is active-low on this board.
	bool micNow = !deluge_signal_read(DELUGE_SIGNAL_MIC_DETECT);
	if (micNow != AudioEngine::micPluggedIn) {
		runtime_log::debug("mic {}"_f, micNow);
		AudioEngine::micPluggedIn = micNow;
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
	}

	bool speakerOn = (!AudioEngine::headphonesPluggedIn && !outputPluggedInR && !outputPluggedInL);
	deluge_signal_write(DELUGE_SIGNAL_SPEAKER_ENABLE, speakerOn);

	AudioEngine::renderInStereo =
	    (AudioEngine::headphonesPluggedIn || outputPluggedInR || AudioEngine::isAnyInternalRecordingHappening());

	bool lineInNow = deluge_signal_read(DELUGE_SIGNAL_LINE_IN_DETECT);
	if (lineInNow != AudioEngine::lineInPluggedIn) {
		runtime_log::debug("line in {}"_f, lineInNow);
		AudioEngine::lineInPluggedIn = lineInNow;
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
	}

	// Battery voltage
	// If analog read is ready...

	uint16_t batteryADCReading;
	if (deluge_battery_read_raw(&batteryADCReading)) {
		int32_t numericReading = batteryADCReading;
		// Apply LPF
		int32_t voltageReading = numericReading * 3300;
		int32_t distanceToGo = voltageReading - voltageReadingLastTime;
		voltageReadingLastTime += distanceToGo >> 4;

		// We only >> by 15 so that we intentionally double the value, because the incoming voltage is halved by a
		// resistive divider already
		batteryMV = (voltageReadingLastTime) >> 15;

		// The level moves past a threshold only, with hysteresis between neighbours.
		const uint8_t was = batteryCurrentRegion;
		if (batteryCurrentRegion == 0) {
			if (batteryMV > 2950) {
				batteryCurrentRegion = 1;
			}
		}
		else if (batteryCurrentRegion == 1) {
			if (batteryMV < 2900) {
				batteryCurrentRegion = 0;
			}
			else if (batteryMV > 3300) {
				batteryCurrentRegion = 2;
			}
		}
		else if (batteryMV < 3200) {
			batteryCurrentRegion = 1;
		}
		if (batteryCurrentRegion != was) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::BatteryLed);
		}
	}

	// Set up for next analog read
	deluge_battery_start_conversion();

	MIDIDeviceManager::slowRoutine();
}

bool alreadyDoneScroll = false;

namespace {
/// When the console-text quiet window ends, in µs on the BSP clock: one second after boot, then
/// wherever setTimeUSBInitializationEnds moves it.
deluge::runtime::Micros usbInitializationEndsUs = 1'000'000;
} // namespace

extern "C" {
void setTimeUSBInitializationEnds(int32_t timeFromNow) {
	usbInitializationEndsUs =
	    deluge::runtime::nowUs() + static_cast<deluge::runtime::Micros>(timeFromNow) * 1'000'000 / kSampleRate;
}

bool usbInitializationPeriodComplete() {
	return deluge::runtime::nowUs() >= usbInitializationEndsUs;
}
}

uint32_t picFirmwareVersion = 0;
bool picSaysOLEDPresent = false;

namespace Deluge {
void factoryReset() {
	deluge::base::notify::notice(deluge::base::notify::Message::FactoryReset);
	FlashStorage::factoryReset();
	runtimeFeatureSettings.factoryReset();
	deluge::midi::settings::factory_reset();
}
} // namespace Deluge

bool isShortPress(uint32_t pressTime) {
	return ((int32_t)(AudioEngine::audioSampleTimer - pressTime) < FlashStorage::holdTime);
}

void setUIForLoadedSong(Song* song) {
	namespace kinds = deluge::ui::scenes::root_kind;
	deluge::ports::view::RootKind kind = kinds::kSession;
	Clip* currentClip = song->getCurrentClip();
	// If in a Clip-minder view
	if (currentClip && song->runtimeView.inClipMinderViewOnLoad) {
		if (currentClip->onAutomationClipView) {
			kind = kinds::kAutomation;
		}
		else if (currentClip->type == ClipType::INSTRUMENT) {
			kind = ((InstrumentClip*)currentClip)->onKeyboardScreen ? kinds::kKeyboard : kinds::kInstrumentClip;
		}
		else {
			kind = kinds::kAudioClip;
		}
	}

	// Otherwise we're in session or arranger view
	else if (song->persistentView.lastClipInstanceEnteredStartPos != -1) {
		kind = kinds::kArranger;
	}

	(void)deluge::app::change_root(kind);
	deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
}

void setUIForNewSong(Song* song) {
	// The automation view's arrangement context belongs to the song it was entered on: a song that comes in starts
	// the view on its clip. A failed load's surviving song keeps it (setUIForLoadedSong alone).
	automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
	setUIForLoadedSong(song);
}

void setupBlankSong() {
	void* songMemory = deluge::memory::alloc_fast(sizeof(Song));
	// No RAM for even a blank Song. This is the last-resort fallback (we get here when we have no song at all), so
	// there's nothing left to do but fail loudly with a code rather than placement-new a Song into a null pointer.
	deluge::contract::check(songMemory != nullptr, "E454"_f);
	preLoadedSong = new (songMemory) Song();

	preLoadedSong->paramManager.setupUnpatched(); // TODO: error checking
	deluge::model::initGlobalParams(&preLoadedSong->paramManager);
	preLoadedSong->setupDefault();

	preLoadedSong->ensureAtLeastOneSessionClip();

	deluge::bridge::discardPendingMappingOps();      // the table writes the render held were for the song going
	preLoadedSong->live.rows.settle(*preLoadedSong); // its rows, as the render plays them from the swap on
	(void)deluge::modulation::publishSongLanes(*preLoadedSong);
	(void)deluge::bridge::publish_incoming(*preLoadedSong); // the render reads its outputs from the swap on
	{
		AudioExcludedSection section; // the render's song and its snapshot change together
		currentSong = preLoadedSong;
		deluge::model::promote_incoming(*currentSong);
		playbackHandler.adopt_clock(*currentSong);
	}
	preLoadedSong = nullptr;
	MIDIDeviceManager::forgetHeldNotes(); // the notes the cables hold were for no song
	deluge::markSongChanged();            // the index and the takeover states are the current song's

	// Its reverb's knobs, pan and sidechain came with its settings part at the promote; the model is rebuilt here
	AudioEngine::setReverbModel(static_cast<deluge::effects::ReverbModel>(currentSong->settings().reverb.model));

	setUIForNewSong(currentSong);
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	deluge::storage::load::instrumentLoad.songMadeCurrent();
}

// Which conditional task fires once the SD card is ready. Normally the settings prelude, which
// reads the three settings files through the channel and THEN arms the startup-song loader above;
// headless hosts override this before deluge_app_init() runs (see deluge_startup_skip_settings_prelude()).
// A plain firmware or interactive-host build never touches it, so behaviour is unchanged on-device.
void (*startupConditionalTask)() = deluge::storage::armStartupSettings;

/// @brief Opt a non-Deluge host out of the boot-settings prelude, leaving only the startup song.
///
/// A host that drives its own scenario and never services the byte channel cannot complete work
/// submitted to it: the prelude's reads (and, when MIDI_FOLLOW.XML is absent, the write its
/// `onAbsent` performs) sit in the single-slot channel forever and wedge whatever else needs it.
/// Measured: the offline stem drain hung for 900s against a cold card image, and finished in 37s
/// with nothing submitted.

extern "C" void deluge_startup_skip_settings_prelude() noexcept {
	startupConditionalTask = deluge::storage::armStartupSong;
}

namespace {
using deluge::runtime::appLoop;
using deluge::runtime::kNever;
using deluge::runtime::Micros;

constexpr Micros us(double seconds) {
	return static_cast<Micros>(seconds * 1'000'000.0);
}

deluge::runtime::JobId startupJob = deluge::runtime::kNoJob;

#if !DELUGE_STREAM_BENCH && !DELUGE_WAVETABLE_LOAD_BENCH
/// Jobs whose worst run is at least this long are reported: this long is how late a single run
/// can make every other job, the playback and MIDI routines included.
constexpr Micros kReportRunAtLeast = 1000;

/// Prints each job whose worst run since the last report reached kReportRunAtLeast or that threw,
/// then starts a new window: a statistics line, so debug even when it counts failures. Registered only where the
/// runtime channel compiles debug lines in.
void reportJobStats() {
	for (deluge::runtime::JobId id = 0; id < appLoop.size(); ++id) {
		const auto s = appLoop.stats(id);
		if (s.maxRun >= kReportRunAtLeast || s.failures != 0) {
			runtime_log::debug("job {}: worst {} us over {} runs, {} failed (last {} us)"_f, s.name,
			                   static_cast<unsigned long long>(s.maxRun), static_cast<unsigned long>(s.runs),
			                   static_cast<unsigned long>(s.failures), static_cast<unsigned long long>(s.lastRun));
		}
	}
	appLoop.resetStats();
}
#endif

/// Polls for the card, then runs the startup task once.
void startupWhenCardReady() {
	if (isCardReady()) {
		startupConditionalTask();
		appLoop.cancel(startupJob);
	}
}
} // namespace

// The app's jobs, which the BSP's app loop runs (runtime/app_loop.h): in registration order, one at a
// time. A job runs when its gap has passed since its last run ended, or when a reason it listens for
// arrives. The render is not a job: the BSP's audio tier drives it (deluge_app_audio_tick).
void registerJobs() {
	// The UI: the board's input lowered into the shell and its tick, when input arrives or the shell asks.
	deluge::app::register_ui_job();
	// Updates MIDI and clock.
	appLoop.add("playback routine", [] { playbackHandler.routine(); }, us(0.0015), 0);
	appLoop.add("midi routine", [] { playbackHandler.midiRoutine(); }, us(0.0015), 0);
	// Named "slow" but isn't: it handles audio recording setup.
	appLoop.add("audio slow", &AudioEngine::slowRoutine, us(0.006), 0);
	// Frees what deleted outputs and drums handed to the render, once it has run two blocks past them. Runs when
	// something is handed over, and again while anything is still waiting -- see AudioEngine::reclaimRoutine.
	AudioEngine::reclaimJob = appLoop.add("reclaim retired", &AudioEngine::reclaimRoutine, kNever, 0);
	// Anything handed over before the job existed asked for nobody's run.
	appLoop.request(AudioEngine::reclaimJob);
	// Keeps the host's render memory: lends the tapes' arena a region when its margin runs short, and tops up and trims
	// the block pools. Runs when the render's takes leave a margin short.
	deluge::memory::registerRenderMemoryJob();
	deluge::app::register_pending_ui_job();
	// The MIDI debug cable's read of the event ring, when a host has turned it on; nothing to do otherwise.
	appLoop.add("event drain", [] { deluge::debug::drainEvents(); }, us(0.02), 0);
	// Logs heap and stack occupancy on a run whose debugger painted the stack (tools/device_check.py); a plain run
	// pays one compare.
	appLoop.add("memory report", &deluge::memory::reportMemoryIfPainted, us(2.0), 0);

	// Advances a song load past a wait it has finished. Cheap when no load is in flight. It runs one phase of the
	// load and returns; the load's card I/O goes through the channels. It runs when a load begins, when a storage
	// channel answers, and at the time the phase it is parked in asks for -- see SongLoader::armNextRun.
	songLoader.jobId = appLoop.add("song load", [] { songLoader.loadRoutine(); }, kNever, DELUGE_WAKE_STORAGE);
	// A song is "being loaded" while its browser is up, too.
	songLoader.setBrowserUp(&deluge::gui::ui::songLoadBrowserIsUp);
	// The startup song's load can begin before the job exists.
	appLoop.request(songLoader.jobId);

	// A staged document save builds itself on this tier and then stores it in one operation. Like the
	// song load above, it parks between steps and needs something to bring it back -- and returning to
	// the run loop is the only reason the storage driver can make progress at all.
	// It runs when a save starts, when the channel answers, and at the stall bound's deadline of the wait it is on --
	// see deluge::storage::save::saveJob.
	deluge::storage::save::saveJob =
	    appLoop.add("document save", [] { deluge::storage::save::saveRoutine(); }, kNever, DELUGE_WAKE_STORAGE);
	// The sample browser's claim is a phase machine on this tier, and like the save above it waits between steps and
	// needs something to bring it back, whichever UI is on top. It runs when a claim is asked for, when a storage
	// channel answers, and at the time its wait asks for -- see SampleClaim::armNextRun.
	deluge::storage::browse::sampleClaim.jobId = appLoop.add(
	    "sample claim", [] { deluge::storage::browse::sampleClaim.routine(); }, kNever, DELUGE_WAKE_STORAGE);
	// The browser's folder import is the same kind of machine, and its context menu is on top while it runs, so it has
	// no graphics routine of its own to be ticked from either. It runs when an import is asked for, when a storage
	// channel answers, and at the time its wait asks for -- see FolderImport::armNextRun.
	deluge::storage::browse::folderImport.jobId = appLoop.add(
	    "folder import", [] { deluge::storage::browse::folderImport.routine(); }, kNever, DELUGE_WAKE_STORAGE);
	// The preset browser's own loads are the same kind of machine; the clone menu can be on top while one is out.
	// Undo and redo are the same kind of machine: the reversion's samples are loaded here before it runs. It runs when
	// a reversion is asked for, when a storage channel answers, and at its pre-load's next tick -- see
	// Reversion::routine.
	deluge::model::reversion.jobId =
	    appLoop.add("reversion", [] { deluge::model::reversion.routine(); }, kNever, DELUGE_WAKE_STORAGE);
	// The pattern browser's reads are the same kind of machine, and a load from Enter lands after the browser has
	// closed. They share this job: one job per UI surface. It runs when either is asked for a load, when a storage
	// channel answers, and at the time their waits ask for -- see InstrumentLoad::armNextRun and
	// PatternLoader::routine.
	deluge::storage::load::instrumentLoad.jobId = appLoop.add(
	    "instrument load",
	    [] {
		    deluge::storage::load::instrumentLoad.routine();
		    deluge::storage::load::patternLoader.routine();
	    },
	    kNever, DELUGE_WAKE_STORAGE);
	deluge::storage::load::patternLoader.jobId = deluge::storage::load::instrumentLoad.jobId;
	// The boot song is built before the job exists, and a blank one asks for its first preset from the job's run.
	deluge::storage::load::instrumentLoad.songMadeCurrent();
	// Drives whatever a settings read or write handed to the byte channel: a request/collect state machine whose
	// caller returned long ago, with no UI tick of its own to resume from. It runs when a submission asks for it, when
	// the channel answers, and at its stall bound's deadline -- see deluge::storage::bytes::serviceJob.
	deluge::storage::bytes::serviceJob = appLoop.add(
	    "settings io",
	    [] {
		    deluge::storage::bytes::serviceRoutine();
		    // The favourites bank rides the same channel and applies what an operation produced on THIS tier, so
		    // it runs straight after the channel has been driven.
		    favouritesManager.serviceRoutine();
		    // The MIDI settings files ride the same channel, one operation at a time.
		    deluge::midi::settings::service();
		    // A staged document released mid-read is parked until the byte channel lets go of it, which wakes
		    // this job; free it then.
		    StorageManager::reapOrphanedStaging();
	    },
	    kNever, DELUGE_WAKE_STORAGE);
	// A submission made before the job existed asked for nobody's run.
	appLoop.request(deluge::storage::bytes::serviceJob);

	// Advances the startup fail-safe's phases. Beside the two above for the same reason: it is a
	// request/collect state machine whose caller returned long ago, and it has no UI tick of its own
	// to resume from. Cheap and reentrant once the machine reaches Done.
	deluge::storage::startupSongJob =
	    appLoop.add("startup failsafe", [] { deluge::storage::startupSongRoutine(); }, kNever, DELUGE_WAKE_STORAGE);

	// Same shape for stem export: each pass runs one phase of the export and returns, so the
	// UI keeps running for the whole export - which is what makes cancelling it possible at all.
	// It runs when an export starts or is aborted, when a storage channel answers or the streaming loader drains, and
	// at the time the phase it is parked in asks for: at once while an offline render has blocks to go and is not
	// waiting on the card -- see StemExport::armNextRun.
	stemExport.jobId = appLoop.add("stem export", [] { stemExport.exportRoutine(); }, kNever, DELUGE_WAKE_STORAGE);

	// Runs only when a SysEx message is queued, when a storage channel answers (a path operation or directory open
	// it waits on), or when the job itself asks for another run (a back-off, or the deadline of the wait it is on): see
	// smSysex::sysexReceived and smSysex::handleNextSysEx.
	smSysex::jobId =
	    appLoop.add("Handle pending SysEx traffic.", [] { smSysex::handleNextSysEx(); }, kNever, DELUGE_WAKE_STORAGE);

	// these ones are actually "slow" -> file manager just checks if an sd card has been inserted, audio recorder checks
	// if recordings are finished
	appLoop.add("audio file slow", [] { audioFileManager.slowRoutine(); }, us(0.2), 0);
	// The jacks, the battery and the MIDI devices' slow work, polled every 100 ms.
	appLoop.add("input signals", &inputRoutine, us(0.1), 0);
	// It can call finishRecording(), which frees the SampleRecorder. Jobs run one at a time on this tier, so no other
	// job is part-way through using that recorder when it does.
	appLoop.add("audio recorder slow", [] { deluge::recording::slowRoutine(); }, us(0.1), 0);
	// Actions undo/redo MIDI commands that had to wait for the card. Requested where a command is made to wait, and
	// again while the card is busy -- see PlaybackHandler::slowRoutine.
	playbackHandler.slowJob = appLoop.add("playback slow routine", [] { playbackHandler.slowRoutine(); }, kNever, 0);
	// The shell's tick and the graphics routine, in one job after the jobs above: a run for either serves both when
	// both are due. Its first run is asked for here; each run asks for the next.
	appLoop.request(deluge::app::register_ui_tick_job());
	startupJob = appLoop.add("startup/render", &startupWhenCardReady, us(0.004), 0);
#if DELUGE_STREAM_BENCH
	// The benchmark zeroes and reads the job stats itself, per phase.
	deluge::bench::registerStreamBench();
#elif DELUGE_WAVETABLE_LOAD_BENCH
	deluge::bench::registerWavetableLoadBench();
#else
	if constexpr (runtime_log::kFloor <= deluge::log::Level::Debug) {
		appLoop.add("job stats", &reportJobStats, us(10.0), 0);
	}
#endif
}
// Show "OLED" on a 7-segment panel and halt for good. This firmware does not support 7-segment hardware: this exists
// only so a user who flashes it onto a 7SEG unit sees why it stopped, rather than concluding they bricked the device.
// It is not a display driver (no layers, popups, blinking, scrolling or localization).
//
// Segment bits, as the 7-segment driver numbers them:
//
//  -1-
// |   |
// 6   2
// |   |
//  -7-
// |   |
// 5   3
// |   |
//  -4-  .0
[[noreturn]] static void show_oled_required_and_halt() {
	constexpr std::array<uint8_t, kNumericDisplayLength> kOledRequired = {
	    0x1D, // O
	    0x0E, // L
	    0x4F, // E
	    0x3D, // D
	};
	deluge_display_write_seven_segment(kOledRequired.data(), kOledRequired.size());
	// The PIC latches the segment data on flush, so keep flushing: a single flush can be dropped if the PIC is not yet
	// ready to take it.
	while (true) {
		deluge_control_flush();
	}
}

// One-time bring-up: everything up to (but not including) registering the tasks.
static void deluge_boot(const DelugeBoard* board) {
	(void)board;
	// Before anything that can check: from here a violation fades, reports and shows its site.
	deluge::debug::install_halt_hook();

	if (!deluge_board_probe_oled()) {
		// This firmware does not support 7-segment hardware. Tell the user and stop,
		// before we bring up audio, SD, or the task manager.
		deluge_control_init();
		show_oled_required_and_halt();
	}

	// Give the control surface its startup configuration.
	deluge_control_enable_oled();

	deluge_control_init();

	// The refresh time the pads start at; the app's pad timing holds it from its construction.
	deluge_control_set_refresh_time(deluge::app::PadTiming::kDefaultRefreshTime);

	deluge_control_flush();

	currentPlaybackMode = &session;

	// One-time board bring-up: GPIO directions + initial state, and (on the
	// 7-segment variant) the SPI chip-select. The CV DAC and its shared SPI bus are
	// already up: the Rust runtime starts them before the executor runs.
	deluge_board_init_early(true);

	deluge_display_init(); // Set up OLED now

	// Setup audio output on SSI0
	deluge_board_init_audio();

#if RECORD_TEST_MODE == 1
	makeTestRecording();
#endif

#if TEST_GENERAL_MEMORY_ALLOCATION
	GeneralMemoryAllocator::get().test();
#endif

	// Setup for gate output
	cvEngine.init();

	// Wait for PIC Uart to flush out. Could this help Ron R with his Deluge sometimes not booting? (No probably wasn't
	// that.) Otherwise didn't seem necessary.
	deluge_control_wait_for_flush();

	deluge_control_setup_for_pads();
	deluge_signal_write(DELUGE_SIGNAL_CODEC_ENABLE, true); // Enable codec

	AudioEngine::init();

	audioFileManager.init();

	// The cluster slab and the resource manager, sized by the Cluster::size init() just set.
	GeneralMemoryAllocator::get().initClusterSystem();

	// Storage-phase board bring-up (SPIBSC). Must run only now that everything
	// else is up, because the graphics and audio routines are injected into the
	// SPIBSC wait routines, so those have to be running.
	deluge_board_init_storage();

	// Read the PIC firmware version + OLED-present bit, and check whether the user
	// is holding the select knob for a factory reset. The BSP drains the boot
	// response burst; the app reacts.
	DelugeBootInfo bootInfo;
	deluge_control_read_boot_info(&bootInfo);
	picFirmwareVersion = bootInfo.pic_firmware_version;
	picSaysOLEDPresent = bootInfo.oled_present;
	runtime_log::debug("pic firmware version {}"_f, picFirmwareVersion);

	if (bootInfo.factory_reset_requested) {
		Deluge::factoryReset();
	}

	FlashStorage::readSettings();

	runtimeFeatureSettings.init();

	// Assign each ConnectedUSBMIDIDevice its boundary MIDI port and initialise the
	// MIDI transport before the USB stack can drive any MIDI transfers.
	MIDIDeviceManager::init();

	// Only now does the device go on the bus: whether it offers USB audio is a setting, and the host reads the
	// configuration once, when it enumerates us.
	deluge::usb_audio::startDevice();

	// The three settings files are NOT read here. They are read by the settings prelude
	// (storage/startup_song.h) behind the same card-ready trigger as the startup song, through the
	// byte channel. Boot therefore touches the card not at all, and the UI starts without waiting
	// for it -- which is what lets the reads' blocking arms be deleted, and with them the boot
	// window that `deluge::boot::finished()` names.
	// The scenes' ports before any root view opens: a root view's opening, focus and frames are its scene's, which
	// reach the host through them.
	deluge::ports::install_scene_ports();
	setupBlankSong(); // we always need to do this

#ifdef TEST_VECTOR
	NoteVector noteVector;
	noteVector.test();
#endif

#ifdef TEST_VECTOR_SEARCH_MULTIPLE
	NoteVector noteVector;
	noteVector.testSearchMultiple();
#endif

#ifdef TEST_VECTOR_DUPLICATES
	NoteVector noteVector;
	noteVector.testDuplicates();
#endif

	inputRoutine();

	deluge::app::start_graphics_routine(50);

	// ---- Boot wiring for the UI (`src/ui/scenes/registry.h`'s boot-wiring note) --------------------
	//
	// Settings the scenes and the guest's `Shell` cannot read for themselves. Each is pushed beside its writer, since
	// a boot call alone goes stale the moment the user changes the setting; where the writer is the flash read itself,
	// the push is also below.
	//
	//   * **The screensaver's mode and timeout** are pushed by `gui::ui::pushShellScreensaver`, from the device port's
	//     store for either row, a settings reset and the call below.
	//   * **The shortcut layout** (flash byte 60) needs no push: the scenes read `FlashStorage::shortcutsVersion`
	//     through the device port's `pads/shortcutsVersion` row where they select a layout.
	//   * **The menu highlighting** (flash byte 175) is pushed by `gui::ui::pushShellHighlighting`, from the
	//     settings item, a factory reset, the device port's store for the `ui/menuHighlighting` row and the call
	//     below.
	//   * **The play-cursor flash** (flash byte 36) needs no push: the scenes read `FlashStorage::flashCursor` through
	//     the device port's `pads/playCursor` row where they draw it.

	// Number the menu tree. Idempotent (a function-local static), and normally already done by
	// the UI host's construction (`deluge::app::ui_host()`) through `ui::scenes::scene_registry()`; called anyway
	// because that is the order of first use rather than a guarantee, and `MenuScene::save_state`,
	// `restore_state` and the shortcut-pad jump silently do nothing on an unnumbered tree.
	(void)deluge::ui::scenes::assigned_node_ids();

	// Install the slicer's host: `SlicerScene`'s slices, performed with `SliceCore`.
	deluge::gui::ui::wireShellSliceOps();

	// Install the audio clip clone follower: a cloned clip's marker-editor view starts as the original's.
	deluge::gui::ui::wireShellClipCloneViews();

	// Compose the application: its services read `currentSong`, which exists only after `setupBlankSong()` above.
	// `Guest::opened()` wires them again on every open, to read the song again.
	deluge::app::compose();
	// The pads take the stored brightness from the app's pad timing, which exists from here. Nothing has lit them yet:
	// the graphics routine started above first runs from the main loop.
	deluge::app::application().pad_timing().set_brightness_level(FlashStorage::defaultPadBrightness);

	// The UI is up: the screensaver takes the card's timeout, and its idle countdown starts.
	deluge::gui::ui::pushShellScreensaver();

	// The guest's panels take the card's menu highlighting; its writers push it again on every change.
	deluge::gui::ui::pushShellHighlighting();
	// And the card's sticky-shift setting, which the board's SHIFT follows from its first press; the settings item sets
	// it again on every change.
	deluge::app::application().shell().lowering().set_shift_is_sticky(
	    runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::ShiftIsSticky));

	{
		using namespace deluge::log::literals;
		deluge::boot_log::info("BOOT-MAIN-LOOP"_f);
	}
	deluge_board_unlock_data_cache();
	// (The SD-routine reentrancy flag is scheduler-owned and starts clear; no reset needed here.)
}

// libdeluge entry (app.h). The platform calls deluge_app_init() once at startup. When it returns, the
// BSP's audio tier starts calling deluge_app_audio_tick() and its app loop deluge_app_service(),
// which runs the jobs registerJobs() added.
extern "C" void deluge_app_init(const DelugeBoard* board) noexcept {
	try {
		deluge::bridge::install_lane_write_hooks();
		deluge_boot(board);
		registerJobs();
		// The BSP's audio tier starts rendering once this returns.
		AudioEngine::renderDrivenByTier.store(true, std::memory_order_release);
	} catch (...) {
		// A boot that ran out of memory cannot go on; halt with a code rather than terminate silently. The halt hook
		// draws its screen from a frame of its own, so a throw before the shell exists still shows it.
		deluge::contract::fail("BOOT"_f);
	}
}

extern "C" uint64_t deluge_app_service(uint64_t now_us, DelugeWake reasons) noexcept {
	try {
		// Before any job reads interaction-owned state the render's work changes: do what it asked for since the last
		// job.
		deluge::playback::applyRenderRequests();
		// What the render recorded since the last job, into the model the jobs read
		if (currentSong != nullptr) {
			deluge::modulation::commitBeforeJob(*currentSong);
		}
		const uint64_t next = appLoop.service(now_us, reasons);
		// The lanes the jobs changed, published for the render now the jobs are done with them
		deluge::modulation::publishDirtyLanes(true);
#ifdef DELUGE_HOST
		// Every instance write the jobs made rebuilt the track table: held to the store before the refresh below
		// rebuilds it anyway
		if (currentSong != nullptr) {
			deluge::model::check_track_shadow(*currentSong);
		}
#endif
		// The topology the jobs (and the render, since the last job) changed, into the model; its snapshot and track
		// table wait for the batch below
		deluge::bridge::refresh_topology_if_dirty();
		// The rows the jobs (and the drain) changed, with that snapshot and table, as one batch the render takes at
		// the top of a block: a block sees the pass's rows, lists and tracks together
		if (currentSong != nullptr) {
			static_cast<void>(currentSong->live.rows.publish(*currentSong));
		}
		if (currentSong != nullptr) {
			deluge::players::reserveExpressionRoom(*currentSong); // room for the rows a launch may bind on the render
		}
		// No gesture holds an undo step between jobs: a history a failed record broke is dropped here
		actionLogger.settle();
		return next;
	} catch (...) {
		// appLoop.service() already catches a throwing job's own body, so this is something else --
		// e.g. a bad reasons value hitting undefined behaviour above the job loop. There is no job to
		// charge the failure to, so just keep the clock moving: ask for another pass right away rather
		// than leave the app loop stalled.
		return now_us;
	}
}

// Card-detect is pull-based: AudioFileManager::slowRoutine() polls
// deluge_block_poll_card_event() instead of the BSP calling up into the app.

extern "C" void setNumeric(char* text) {
}

extern "C" void setNumericNumber(int32_t number) {
}

void deleteOldSongBeforeLoadingNew() {

	currentSong->stopAllAuditioning();

	// Kept although the render's let-go of the song below ends its Sounds' voices: this also cuts the sound of the
	// song's audio outputs (AudioOutput::cutAllSound()), which that let-go does not touch.
	AudioEngine::killAllVoices(true);

	deluge::project::edit_keep_alive().forget_all();
	deluge::base::notify::raise(deluge::base::notify::Dirty::ModTarget);

	// The old song's stutter ends and its tape goes back before the song is let go.
	if (currentSong != nullptr) {
		currentSong->live.stutter.end();
	}

	// Hand the old song to the render, then wait -- bounded, on the render -- until it has been freed, so the new song
	// is built in the memory it gave back. Its model payloads are let go of as it is freed: they wait two render blocks
	// more, for the reclaim job, which runs between the loader's jobs. currentSong stays null until the swap: the song
	// loader reads the new song over many jobs, and every other job that runs between them must find no song, not the
	// freed one.
	Song* toDelete = currentSong;
	if (toDelete != nullptr) {
		toDelete->live.rows.settle_staged(*toDelete); // its waiting batch leaves the slots before the song goes
	}
	deluge::bridge::discardPendingMappingOps(); // the table writes the render held were for the song going
	currentSong = nullptr;
	deluge::markSongChanged(); // the index and the takeover states are the current song's
	// MIDI follow remembers the clip each held note went to, for its note-off. The swap forgets the outgoing song's;
	// here that song is freed long before the swap.
	midiFollow.forgetClipsNotOfCurrentSong();
	deluge::bridge::mark_topology_dirty();
	deluge::model::clear_published_topology(); // it names the going song's objects
	AudioEngine::retire(toDelete);
	AudioEngine::awaitRetired();
}
