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
/// @brief Host-only C ABI for the sample-collect gate: save a song that references audio files with
///        collect-media on, and require both that the samples arrived and that the audio-file list
///        survived the journey.
///
/// ## The check this gate exists for
///
/// `audioFiles` is sorted by `filePath` and searched by bisection. Collecting media REWRITES some of
/// those paths. The transfers run a tick at a time, so something can look in between and see a
/// half-rewritten ordering.
///
/// `SC-ORDERED` is what says the list is still usable afterwards -- every file findable by
/// `searchForExactObject`, and the vector non-decreasing by path. Checking only that the files
/// arrived would miss the entire hazard the design was built to avoid.
///
/// @note `DELUGE_HOST`-only, compiled into `deluge_app`. Inert unless called.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "libdeluge/file_io.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "ui/scenes/root_kinds.h"

#include "io/file.hpp"
#include "storage/audio/audio_file.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/audio/audio_load_context.h"
#include "storage/document_format.h"
#include "storage/save/document_saver.h"
#include "storage/save/song_saver.h"
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <strings.h>
#include <vector>

using deluge::storage::save::documentSaver;
using deluge::storage::save::SongSaver;
using deluge::storage::save::songSaver;

// The GUI headers reach `third_party/printf/printf.h`, which soft-aliases printf to an implementation this
// harness has no `putchar_` for -- every line below would become an undefined symbol at link time.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(sample_collect);

/// Drives the song save as the save browser's ENTER does, with `collectingSamples` set, which is what makes this a
/// collect-media save rather than an ordinary one.
class SampleCollectProbe {
public:
	/// Put the save on a folder, with nothing typed and no media collection asked for.
	static bool openOn(const char* dir) {
		dir_ = dir;
		name_.clear();
		collecting_ = false;
		return true;
	}
	/// The save needs no listing: always false.
	static bool listingInProgress() { return false; }
	static void typeName(const char* name) { name_ = name; }
	static void collectMedia() { collecting_ = true; }
	/// What the save browser's ENTER starts, for the typed name.
	static void pressEnter() {
		songSaver.beginSave(
		    {
		        .mayOverwrite = false,
		        .collectingSamples = collecting_,
		        .filePath =
		            dir_ + "/" + name_ + std::string{deluge::storage::extensionOf(deluge::storage::kSongSaveFormat)},
		        .enteredText = name_,
		        .dirPath = dir_,
		    },
		    nullptr);
	}

private:
	static inline std::string dir_;
	static inline std::string name_;
	static inline bool collecting_{};
};

namespace {

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

constexpr const char* kSaveDir = "SONGS";
constexpr const char* kSaveName = "SCTEST01";
constexpr const char* kSampleA = "SAMPLES/COLL1.WAV";
constexpr const char* kSampleB = "SAMPLES/COLL2.WAV";
/// A RECORDING. The only shape of file a collect-media save renames, and therefore the only one
/// that can move within the audio-file vector -- which is what makes SC-ORDERED able to fail.
constexpr const char* kRecording = "SAMPLES/RECORD/REC12345.WAV";
/// Thirteen characters, so it is NOT renamed, and it sits between the recording's old name and its
/// new one under the case-insensitive ordering the vector uses. The rename has to move the
/// recording ACROSS it.
constexpr const char* kRecordingNeighbour = "SAMPLES/RECORD/REC123450.WAV";

enum class Stage : uint8_t { Residents, Fixture, FixtureWait, Save, SaveWait, Verify, Report, Done };

Stage g_stage = Stage::Residents;
bool g_stepDone = false;
bool g_summaryPrinted = false;
ScenarioReport g_report{"SC"};
int32_t g_resident = 0;
/// Ticks on which the audio-file vector was inspected mid-collection, and whether it was ever
/// caught broken. Counted so a run that never looked cannot report success.
int32_t g_inflightTicks = 0;
bool g_atomicBroken = false;
std::vector<AudioFile*> g_referenced;
/// Where each referenced file was BEFORE the save. A collected recording's `filePath` is rewritten,
/// so reading the source back through the AudioFile would open a name that never existed on the
/// card and silently skip the byte comparison.
std::vector<std::string> g_sourcePaths;

constexpr int32_t kMaxWaitTicks = 200000;

/// The wait of the stage running; each stage that waits starts its own.
Wait g_wait{g_report, "the save finishing", kMaxWaitTicks};

uint32_t crc32(const void* data, size_t len) {
	const auto* p = static_cast<const uint8_t*>(data);
	uint32_t crc = 0xFFFFFFFFu;
	for (size_t i = 0; i < len; i++) {
		crc ^= p[i];
		for (int32_t k = 0; k < 8; k++) {
			crc = (crc >> 1) ^ (0xEDB88320u & (~(crc & 1u) + 1u));
		}
	}
	return ~crc;
}

bool readWholeFile(const char* path, std::vector<uint8_t>& out) {
	auto opened = deluge::io::File::open(path, DELUGE_FILE_READ);
	if (!opened.has_value()) {
		return false;
	}
	auto size = opened->size();
	if (!size || *size == 0) {
		return false;
	}
	out.assign(*size, 0);
	auto read = opened->read(std::span<std::byte>(reinterpret_cast<std::byte*>(out.data()), *size));
	(void)opened->close();
	return read.has_value() && read->size() == *size;
}

/// Make a fixture WAV resident AND referenced: `isProjectReferenced()` is a lease count, and a save
/// only collects files the song is holding.
void makeReferenced(const char* path) {
	std::string fileName = path;
	Error error = Error::NONE;
	AudioFile* file = audioFileManager.getAudioFileFromFilename(
	    fileName, /*mayReadCard=*/true, &error, AudioFileType::SAMPLE,
	    /*makeWaveTableWorkAtAllCosts=*/false, deluge::storage::AsyncLoadMode::Blocking);
	if (file == nullptr) {
		g_report.fail("SETUP %s did not load (error %d)", path, static_cast<int>(error));
		return;
	}
	file->addReason();
	g_referenced.push_back(file);
	g_sourcePaths.push_back(file->filePath.c_str());
	++g_resident;
}

/// The property the whole snapshot design exists to provide: the vector is sorted by `filePath` and
/// bisected on it, so every resident file must still be findable and every neighbouring pair must
/// still be in order.
///
/// Run under two markers, and they are not the same claim. SC-ORDERED asks it once the save is over.
/// SC-ATOMIC asks it on EVERY tick while the collection is in flight -- which is the claim that
/// actually matters, because the hazard is another tier bisecting this vector between two transfers.
/// A mutation applied during the planning walk is invisible to SC-ORDERED: the apply pass removes
/// and reinserts the entry afterwards and, when its search happens to land, tidies the damage away
/// before anything asks. The window is the defect, so the window is what has to be watched.
///
/// Each finding is a failure of its own, printed under `stage` (a marker suffix: "ATOMIC", "ORDERED").
bool listOrdered(const char* stage) {
	bool ok = true;
	for (AudioFile* file : g_referenced) {
		if (audioFileManager.audioFiles.searchForExactObject(file) < 0) {
			g_report.fail("%s %s is resident but no longer findable in the list", stage, file->filePath.c_str());
			ok = false;
		}
	}
	for (size_t i = 1; i < audioFileManager.audioFiles.size(); i++) {
		const char* previous = audioFileManager.audioFiles[i - 1]->filePath.c_str();
		const char* current = audioFileManager.audioFiles[i]->filePath.c_str();
		if (strcasecmp(previous, current) > 0) {
			g_report.fail("%s the list is out of order at %zu: \"%s\" before \"%s\"", stage, i, previous, current);
			ok = false;
		}
	}
	return ok;
}

void runTick() {
	switch (g_stage) {
	case Stage::Residents: {
		makeReferenced(kSampleA);
		makeReferenced(kSampleB);
		makeReferenced(kRecording);
		makeReferenced(kRecordingNeighbour);
		printf("SC-SETUP resident=%d\n", g_resident);
		g_stage = g_report.clean() ? Stage::Fixture : Stage::Report;
		break;
	}
	case Stage::Fixture: {
		deluge::app::change_root(deluge::ui::scenes::root_kind::kArranger);
		(void)SampleCollectProbe::openOn(kSaveDir);
		g_stage = Stage::FixtureWait;
		break;
	}
	case Stage::FixtureWait: {
		if (!SampleCollectProbe::listingInProgress()) {
			g_stage = Stage::Save;
		}
		break;
	}
	case Stage::Save: {
		SampleCollectProbe::typeName(kSaveName);
		SampleCollectProbe::collectMedia();
		SampleCollectProbe::pressEnter();
		g_stage = Stage::SaveWait;
		break;
	}
	case Stage::SaveWait: {
		// SC-ATOMIC. The invariant is checked HERE, between ticks, because that is the only place the
		// hazard exists: the transfers park and resume, and anything else that bisects this vector
		// does so in the gaps. Asking once at the end cannot see a window that the apply pass closes
		// behind itself.
		if (songSaver.collectInFlight()) {
			g_inflightTicks++;
			if (!g_atomicBroken && !listOrdered("ATOMIC")) {
				g_atomicBroken = true;
			}
		}
		// Both machines: the collection parks between ticks, and the save around it does too.
		switch (g_wait.poll(!songSaver.collectInFlight() && !documentSaver.inFlight())) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			g_stage = Stage::Verify;
			break;
		case WaitState::Expired:
			g_stage = Stage::Report;
			break;
		}
		break;
	}
	case Stage::Verify: {
		// SC-COPIED: every referenced file arrived AT ITS DESTINATION, byte-identical to its source.
		//
		// The destination is the point. Checking `filePath` would pass by reading the ORIGINAL file,
		// which of course is still there -- a collect-media save that transferred nothing at all would
		// look perfect. `loadedFromAlternatePath` is where a collected file now lives, and its being
		// EMPTY after a collect-media save is itself the failure.
		for (size_t idx = 0; idx < g_referenced.size(); idx++) {
			AudioFile* file = g_referenced[idx];
			const std::string& sourcePath = g_sourcePaths[idx];

			// SC-RENAMED. Without at least one of these, SC-ORDERED is vacuous: nothing moved in the
			// vector, so no ordering could have been broken. A fixture that stops producing a rename
			// -- a changed name, a changed length rule -- would leave the ordering check passing
			// against code that never got the chance to break it.
			if (sourcePath != file->filePath.c_str()) {
				printf("SC-RENAMED from=%s to=%s\n", sourcePath.c_str(), file->filePath.c_str());
			}

			// Where the collected copy should be. It is COMPUTED the same way the save computes it,
			// and not read back off the AudioFile: `loadedFromAlternatePath` is only recorded for
			// RECORDINGS, which get a generated name. An ordinary sample is copied into the song's
			// folder without the file object remembering that, so asking the object would report
			// "never collected" for a collection that worked perfectly.
			std::string expected = deluge::storage::AudioLoadContext::alternateDirFor(kSaveDir, kSaveName);
			expected += "/";
			const int32_t dirLength = static_cast<int32_t>(expected.size());
			if (audioFileManager.setupAlternateAudioFilePath(expected, dirLength, file->filePath) != Error::NONE) {
				g_report.fail("COPIED could not build the collected path for %s", file->filePath.c_str());
				continue;
			}

			std::vector<uint8_t> source;
			std::vector<uint8_t> collected;
			// The ORIGINAL path, not the current one: a collected recording's filePath now names the
			// renamed copy, which was never written to the regular directory.
			const bool haveSource = readWholeFile(sourcePath.c_str(), source);
			if (!readWholeFile(expected.c_str(), collected)) {
				g_report.fail("COPIED %s was not collected to %s", file->filePath.c_str(), expected.c_str());
				continue;
			}
			const uint32_t collectedCrc = crc32(collected.data(), collected.size());
			printf("SC-COPIED to=%s bytes=%zu crc=%08X\n", expected.c_str(), collected.size(), collectedCrc);
			if (haveSource && crc32(source.data(), source.size()) != collectedCrc) {
				g_report.fail("COPIED the collected copy of %s differs from its source", file->filePath.c_str());
			}
		}
		if (g_atomicBroken) {
			// Already counted at the tick it broke; reported here so the marker is always present.
			printf("SC-ATOMIC broken ticks=%d\n", g_inflightTicks);
		}
		else {
			printf("SC-ATOMIC ok ticks=%d\n", g_inflightTicks);
		}
		if (listOrdered("ORDERED")) {
			printf("SC-ORDERED ok entries=%zu\n", audioFileManager.audioFiles.size());
		}
		g_stage = Stage::Report;
		break;
	}
	case Stage::Report: {
		// Both arms are reported, and the gate holds them to account for every transfer between
		// them: either number alone reads as a success on a build where half the files quietly took
		// the other arm.
		printf("SC-SUMMARY served=%d inlineServed=%d channelTicks=%d\n", (int)SongSaver::transferChannelServedOps(),
		       (int)SongSaver::transferInlineServedOps(), (int)SongSaver::channelTransferTicks());
		g_report.printResult();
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

void deluge_scenario_sample_collect_begin(void) {
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Residents;
	g_stepDone = false;
	g_summaryPrinted = false;
	g_report.reset();
	g_resident = 0;
	g_referenced.clear();
}

bool deluge_scenario_sample_collect_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_sample_collect_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}
	g_stepDone = false;
	runTick();
	// Nothing this tick queued runs anywhere else: the step is done when the tick returns.
	g_stepDone = true;
}

bool deluge_scenario_sample_collect_step_done(void) {
	return g_stepDone;
}

int32_t deluge_scenario_sample_collect_failures(void) {
	return g_report.failures();
}

} // extern "C"
