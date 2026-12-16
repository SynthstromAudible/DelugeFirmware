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
/// @brief Drives a card ejection and re-insertion with samples STILL RESIDENT, and pins what
///        `AudioFileManager::cardReinserted()`'s walk does to each of them.
///
/// No other scenario covers that walk. `audio-load-ab` drives the same eject/re-insert
/// edges, but reaches `cardReinserted()` twice with `residents=0 samples=0 referenced=0` — the edges
/// fire and the loop body never runs. This scenario exists to give the walk something to walk, with
/// samples actually resident for it to act on.
///
/// @note `DELUGE_HOST`-only, compiled into `deluge_app` (the harness directory is globbed into the
///       app's sources).

#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "session_clips.h"
#include "support/sound_fixtures.h"

#include "definitions_cxx.hpp"
#include "gui/ui/load/instrument_load.h"
#include "gui/views/session_root.h"
#include "io/file.hpp"
#include "libdeluge/app.h"
#include "model/clip/audio_clip.h"
#include "model/sample/sample.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_instrument.h"
#include "storage/audio/audio_file.h"
#include "storage/audio/audio_file_holder.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/multi_range/multi_range.h"
#include "storage/storage_manager.h"

#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>
#include <vector>

// The GUI headers above reach `third_party/printf/printf.h`, which soft-aliases printf to an implementation this
// harness has no `putchar_` for -- every line below would become an undefined symbol at link time.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(card_reinsert);

namespace {

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

// ── The fixture ─────────────────────────────────────────────────────────────
//
// Three residents, in the three states `cardReinserted()`'s walk distinguishes. All three must be
// RESIDENT at the moment of the swap, which is the whole thing `audio-load-ab` lacks.

/// Referenced by the song, and its file is still there after the swap. Must stay loadable.
constexpr const char* kSurvivePath = "SAMPLES/CRSURV.WAV";
/// Referenced by the song, and its file is REMOVED before the re-insert. Must be marked unloadable.
constexpr const char* kLostPath = "SAMPLES/CRLOST.WAV";
/// Loaded and then released, so it is resident but referenced by nothing. Must be evicted.
constexpr const char* kEvictPath = "SAMPLES/CREVICT.WAV";

/// Ticks the boot's sample loads are given to land before the residents are counted. A count to elapse rather than a
/// wait: no accessor says the loads landed, and the residents counted next are the evidence.
constexpr int32_t kSettleTicks = 64;
/// Ticks the blank song's preset request is given to land before the scenario acts on the boot clip.
constexpr int32_t kBootSettleTicks = 2000;
/// Ticks the re-insert is given to run. `cardEjected` is private, so there is no condition to poll; the fates reported
/// afterwards are themselves the evidence that the walk ran. Far more than the queue-then-run round trip needs.
constexpr int32_t kReinsertTicks = 256;

enum class Stage : uint8_t {
	Build,
	Settle,
	Snapshot,
	Eject,
	Mutate,
	Reinsert,
	Report,
	Done,
};

Stage g_stage = Stage::Build;
bool g_stepDone = false;
bool g_summaryPrinted = false;
ScenarioReport g_report{"CR"};
/// The boot song's preset request landing; polled by the Build stage.
Wait g_bootWait{g_report, "the blank song's preset request landing", kBootSettleTicks};
int32_t g_waitTicks = 0;

/// Residents counted at Snapshot, before anything is ejected.
int32_t g_samplesBefore = 0;
int32_t g_referencedBefore = 0;

/// The resident `AudioFile` at @p path, or nullptr when it is no longer in memory.
AudioFile* residentAt(const char* path) {
	for (int32_t i = 0; i < static_cast<int32_t>(audioFileManager.audioFiles.size()); i++) {
		AudioFile* file = audioFileManager.audioFiles[i];
		if (file != nullptr && file->filePath == path) {
			return file;
		}
	}
	return nullptr;
}

/// Count the resident samples, and how many of them a project still holds.
void countResidents(int32_t& samples, int32_t& referenced) {
	samples = 0;
	referenced = 0;
	for (int32_t i = 0; i < static_cast<int32_t>(audioFileManager.audioFiles.size()); i++) {
		AudioFile* file = audioFileManager.audioFiles[i];
		if (file == nullptr || file->type != AudioFileType::SAMPLE) {
			continue;
		}
		samples++;
		if (file->isProjectReferenced()) {
			referenced++;
		}
	}
}

AudioFileHolder* firstHolder(Sound& sound, int32_t s) {
	MultiRange* range = sound.getOrCreateFirstRange(s);
	return (range != nullptr) ? range->getAudioFileHolder() : nullptr;
}

/// Fixture builds a tick asked for, run when the runner next asks whether the step is done: one virtual
/// millisecond after the tick, matching the pacing the gates are already tuned to. Builds are queued here
/// rather than run inside the tick, to keep that order.
std::vector<void (*)()> g_pendingFixtures{};

/// Queue a fixture build for the end of this step. See g_pendingFixtures.
void buildFixture(void (*fn)()) {
	g_pendingFixtures.push_back(fn);
}

/// Run the next build this step queued, if any: one per call, so each build gets a poll of its own.
/// @return Whether a build ran -- the step is not done on a call that ran one.
bool runPendingFixture() {
	if (g_pendingFixtures.empty()) {
		return false;
	}
	void (*fn)() = g_pendingFixtures.front();
	g_pendingFixtures.erase(g_pendingFixtures.begin());
	fn();
	return true;
}

/// Put the two referenced samples in the song, and leave the third resident but unheld.
bool buildFixture() {
	SoundInstrument* synth = nullptr;
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == OutputType::SYNTH) {
			synth = static_cast<SoundInstrument*>(output);
			break;
		}
	}
	if (synth == nullptr) {
		g_report.fail("the boot song has no synth");
		return false;
	}
	deluge::test::setOscType(*synth, 0, OscType::Sample);
	AudioFileHolder* surviveHolder = firstHolder(*synth, 0);
	if (surviveHolder == nullptr) {
		g_report.fail("the synth's source has no range");
		return false;
	}
	surviveHolder->filePath = kSurvivePath;
	(void)synth->loadAllAudioFiles(true);

	Clip* lostClipBase = scenario_session::new_clip(OutputType::AUDIO, 1);
	if (lostClipBase == nullptr || lostClipBase->type != ClipType::AUDIO) {
		g_report.fail("no audio clip could be created for the lost sample");
		return false;
	}
	auto* lostClip = static_cast<AudioClip*>(lostClipBase);
	lostClip->sampleHolder.filePath = kLostPath;
	lostClip->loadSample(true);

	// The evicted one: loaded through a clip, then released, so it stays in `audioFiles` with nothing
	// holding it. That is precisely the state the walk's `!isProjectReferenced()` branch prunes.
	Clip* evictClipBase = scenario_session::new_clip(OutputType::AUDIO, 2);
	if (evictClipBase == nullptr || evictClipBase->type != ClipType::AUDIO) {
		g_report.fail("no audio clip could be created for the evicted sample");
		return false;
	}
	auto* evictClip = static_cast<AudioClip*>(evictClipBase);
	evictClip->sampleHolder.filePath = kEvictPath;
	evictClip->loadSample(true);
	evictClip->sampleHolder.setAudioFile(nullptr);

	printf("CR-SETUP survive=%d lost=%d evict=%d\n", residentAt(kSurvivePath) != nullptr ? 1 : 0,
	       residentAt(kLostPath) != nullptr ? 1 : 0, residentAt(kEvictPath) != nullptr ? 1 : 0);
	return true;
}

void runTick() {
	switch (g_stage) {

	case Stage::Build:
		// The boot song starts on the built-in default synth and asks InstrumentLoad for the first SYNTHS preset on the
		// interaction tier; acting on the boot clip before that landed would work on an Instrument about to be
		// replaced, whose sources are still range-less.
		if (currentSong != nullptr) {
			const bool landed = !currentSong->blankPresetPending && !deluge::gui::instrumentLoad.inFlight();
			switch (g_bootWait.poll(landed)) {
			case WaitState::Pending:
				return;
			case WaitState::Met:
				break;
			case WaitState::Expired:
				g_stage = Stage::Report;
				return;
			}
		}
		buildFixture([] {
			if (!buildFixture()) {
				g_stage = Stage::Report;
			}
		});
		if (g_stage == Stage::Report) {
			return;
		}
		g_waitTicks = 0;
		g_stage = Stage::Settle;
		return;

	case Stage::Settle:
		// Loads span ticks; let them land before anything is counted.
		AudioEngine::routine();
		if (++g_waitTicks < kSettleTicks) {
			return;
		}
		g_stage = Stage::Snapshot;
		return;

	case Stage::Snapshot: {
		countResidents(g_samplesBefore, g_referencedBefore);
		// CR-RESIDENTS is not ceremony. A gate can stay green because the thing
		// under test never ran; this line is what makes that visible here.
		AudioFile* survivorBefore = residentAt(kSurvivePath);
		const int32_t survivorUnloadableBefore =
		    (survivorBefore != nullptr && survivorBefore->type == AudioFileType::SAMPLE)
		        ? (static_cast<Sample*>(survivorBefore)->unloadable ? 1 : 0)
		        : -1;
		printf("CR-RESIDENTS samples=%d referenced=%d survivorUnloadableBefore=%d\n", (int)g_samplesBefore,
		       (int)g_referencedBefore, (int)survivorUnloadableBefore);
		g_stage = Stage::Eject;
		return;
	}

	case Stage::Eject:
		audioFileManager.setCardEjected();
		g_stage = Stage::Mutate;
		return;

	case Stage::Mutate: {
		// The swap is a file change at a path, not a block-device exchange: the host BSP opens ONE
		// backing file for the process lifetime behind a OnceLock with is_inserted() hard-coded true,
		// so there is no image to exchange. What the code under test sees is identical either way --
		// the file at a path it recorded is now gone. See audio_load_ab_scenario.cpp for the same
		// limitation stated at length.
		const bool removed = deluge::io::unlink(kLostPath).has_value();
		if (!removed) {
			g_report.fail("the lost sample's file could not be removed");
		}
		g_waitTicks = 0;
		g_stage = Stage::Reinsert;
		return;
	}

	case Stage::Reinsert:
		// Through slowRoutine(), NOT reinitEjectedCard() directly: slowRoutine is the path the device takes.
		audioFileManager.slowRoutine();
		AudioEngine::routine();
		// Bounded rather than conditional: see kReinsertTicks.
		if (++g_waitTicks < kReinsertTicks) {
			return;
		}
		g_stage = Stage::Report;
		return;

	case Stage::Report: {
		AudioFile* survivor = residentAt(kSurvivePath);
		AudioFile* lost = residentAt(kLostPath);
		AudioFile* evicted = residentAt(kEvictPath);

		const int32_t survivorUnloadable = (survivor != nullptr && survivor->type == AudioFileType::SAMPLE)
		                                       ? (static_cast<Sample*>(survivor)->unloadable ? 1 : 0)
		                                       : -1;
		const int32_t lostUnloadable = (lost != nullptr && lost->type == AudioFileType::SAMPLE)
		                                   ? (static_cast<Sample*>(lost)->unloadable ? 1 : 0)
		                                   : -1;

		printf("CR-SURVIVE ok=%d unloadable=%d resident=%d\n", (int)(survivorUnloadable == 0), (int)survivorUnloadable,
		       (int)(survivor != nullptr));
		printf("CR-LOST ok=%d unloadable=%d resident=%d\n", (int)(lostUnloadable == 1), (int)lostUnloadable,
		       (int)(lost != nullptr));
		printf("CR-EVICT ok=%d stillResident=%d\n", (int)(evicted == nullptr), (int)(evicted != nullptr));

		if (g_samplesBefore <= 0) {
			g_report.fail("the walk had no resident samples to visit");
		}
		if (survivorUnloadable != 0) {
			g_report.fail("the intact sample did not survive the swap");
		}
		if (lostUnloadable != 1) {
			g_report.fail("the removed sample was not marked unloadable");
		}
		if (evicted != nullptr) {
			g_report.fail("the unreferenced resident was not evicted");
		}

		g_report.printResult();
		fflush(nullptr);
		g_summaryPrinted = true;
		g_stage = Stage::Done;
		return;
	}

	case Stage::Done:
		return;
	}
}

} // namespace

extern "C" {

void deluge_scenario_card_reinsert_begin(void) {
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Build;
	g_stepDone = false;
	g_summaryPrinted = false;
	g_report.reset();
	g_bootWait = Wait{g_report, "the blank song's preset request landing", kBootSettleTicks};
	g_waitTicks = 0;
	g_samplesBefore = 0;
	g_referencedBefore = 0;
}

bool deluge_scenario_card_reinsert_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_card_reinsert_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}
	g_stepDone = false;
	runTick();
	// Nothing this tick queued runs anywhere else: the step is done when the tick returns.
	g_stepDone = true;
}

bool deluge_scenario_card_reinsert_step_done(void) {
	if (runPendingFixture()) {
		return false;
	}
	return g_stepDone;
}

int32_t deluge_scenario_card_reinsert_failures(void) {
	return g_report.failures();
}

} // extern "C"
