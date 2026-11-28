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
/// @brief Host-only C ABI for the song-save gate: build a song document in memory and place it on
///        the card through the channel, then require that what landed is a song and not merely
///        bytes.
///
/// ## Why the song has to be inflated first
///
/// The default song in this harness serialises to about 11.5 KB. The staging buffer starts at 32768
/// bytes, so saving that song never grows the buffer once, and every check about the growth path
/// would be running over code that cannot execute. `SS-GREW` reports the doubling count and fails
/// below two, so a fixture that quietly stops being big enough fails instead of passing.
///
/// ## The two checks worth their runtime
///
/// `SS-PARSES` loads the saved document back through the real loader. A staged write that produced
/// plausible bytes with a broken header or a missing closing tag would satisfy any comparison
/// between two staged builds -- both would be broken identically -- and only reading it back as a
/// song catches it.
///
/// `SS-INTACT` saves a second time over the first and requires that, when a save fails partway, the
/// song already on the card is still there and still loads. That is the property that justifies
/// writing to a temp name and renaming rather than writing straight over the target.
///
/// @note `DELUGE_HOST`-only, compiled into `deluge_app`. Inert unless called.

#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"

#include "gui/context_menu/overwrite_file.h"
#include "gui/ui/browser/browser.h"
#include "gui/ui/load/load_song_ui.h"
#include "gui/ui/save/save_song_ui.h"
#include "gui/ui/save/save_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/button.h"
#include "io/file.hpp"
#include "libdeluge/clock.h"
#include "libdeluge/file_bytes.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "storage/byte_channel.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include "util/string.h"
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The GUI headers reach `third_party/printf/printf.h`, which soft-aliases printf to an implementation this
// harness has no `putchar_` for -- every line below would become an undefined symbol at link time.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(song_save_channel);

/// Reaches the protected ENTER gesture. A save made by calling into the save machinery directly would not be
/// the save a user makes, and this gate exists to test the one they make.
class SongSaveChannelProbe {
public:
	static bool openOn(const char* dir) {
		Browser::currentDir = dir;
		Browser::enteredText.clear();
		if (!openUI(&saveSongUI)) {
			return false;
		}
		for (int32_t t = 0; Browser::isListingInProgress() && t < 200; t++) {
			saveSongUI.graphicsRoutine();
		}
		return !Browser::isListingInProgress();
	}
	/// Tick the browser just opened while its listing runs, and say whether it still is. Nothing else in the
	/// headless harness ticks a browser, and the listing runs on the browser's tick surface.
	static bool listingInProgress() {
		if (Browser::isListingInProgress()) {
			getCurrentUI()->graphicsRoutine();
		}
		return Browser::isListingInProgress();
	}
	static void typeName(const char* name) { Browser::enteredText = name; }
	static void pressEnter() { saveSongUI.enterKeyPress(); }
	static void pressBack() {
		(void)saveSongUI.buttonAction(deluge::hid::button::BACK, true);
		(void)saveSongUI.buttonAction(deluge::hid::button::BACK, false);
	}
	static bool overwritePromptOpen() { return getCurrentUI() == &deluge::gui::context_menu::overwriteFile; }
	static void confirmOverwrite() { (void)deluge::gui::context_menu::overwriteFile.acceptCurrentOption(); }
};

namespace {

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

constexpr const char* kSaveDir = "SONGS";
constexpr const char* kSaveName = "SSTEST01";
/// A song's path in the save directory, in the format songs are saved in.
std::string songPath(const char* name) {
	return std::string{"SONGS/"} + name + std::string{deluge::storage::extensionOf(deluge::storage::kSongSaveFormat)};
}
const std::string kSavePathString = songPath("SSTEST01");
const char* const kSavePath = kSavePathString.c_str();
/// The held leg's saves, both to new names so each takes the direct path and its file is the whole of what it wrote:
/// the reference, saved without a hold, and the held save of the same song, which must write the same bytes.
constexpr const char* kReferenceName = "SSTEST03";
const std::string kReferencePathString = songPath("SSTEST03");
const char* const kReferencePath = kReferencePathString.c_str();
constexpr const char* kHeldName = "SSTEST02";
const std::string kHeldPathString = songPath("SSTEST02");
const char* const kHeldPath = kHeldPathString.c_str();
/// The upgrade leg's song: loaded from an XML file saved before songs saved as JSON, then saved under the same name.
constexpr const char* kUpgradeName = "SSTEST04";
constexpr const char* kUpgradeXmlPath = "SONGS/SSTEST04.XML";
const std::string kUpgradePath = songPath(kUpgradeName);
/// What the XML file holds. The leg never loads it, only checks it is still there, unchanged.
constexpr std::string_view kUpgradeXmlBytes = "<song></song>\n";
/// Where "last opened" is recorded; the upgrade leg runs in that mode and requires the JSON copy recorded.
constexpr const char* kSettingsPath = "SETTINGS/CommunityFeatures.XML";
/// How many ticks the settings write handed to the byte channel at the end of the save gets to land: the channel going
/// idle.
constexpr int32_t kSettingsTicks = 200;
/// How long the byte channel holds the document write in the held leg, in virtual milliseconds. The save's own stall
/// bound is `SaveSongUI::documentStallLimitUs()`; the check measures how long the save actually spent on the held
/// write and requires more than that, rather than assuming it. Applied to document writes only
/// (`deluge_file_bytes_set_write_from_latency_ms`), so the existence checks before it and the read-back, unlink and
/// rename after it run at the card's own pace.
constexpr uint32_t kHeldLatencyMs = 10000;
/// How long the byte channel holds each operation while SS-BACKMIDSAVE presses BACK, in virtual milliseconds. The save
/// runs on its own job, as soon as the channel answers, so without a hold it can finish before the next scenario tick.
constexpr uint32_t kBackLatencyMs = 20;

/// Rows and notes per row. Sized so the document clears 65536 bytes -- two doublings of the 32768-byte
/// staging buffer -- with the default song's own ~11.5 KB underneath it: a note saves as about 30 bytes.
constexpr int32_t kNoteRows = 16;
constexpr int32_t kNotesPerRow = 220;

enum class Stage : uint8_t {
	Inflate,
	Fixture,
	FixtureWait,
	SaveFirst,
	SaveFirstBack,
	SaveFirstWait,
	SaveFirstCheck,
	ParseWait,
	ParseCheck,
	Reopen,
	SaveSecond,
	SaveSecondWait,
	SaveSecondCheck,
	Confirm,
	ConfirmWait,
	ConfirmCheck,
	IntactWait,
	IntactCheck,
	ReferenceOpen,
	ReferenceSave,
	ReferenceWait,
	ReferenceCheck,
	HeldOpen,
	HeldSave,
	HeldWait,
	HeldCheck,
	UpgradeOpen,
	UpgradeSave,
	UpgradeWait,
	UpgradeCheck,
	UpgradeSettingsCheck,
	Report,
	Done,
};

Stage g_stage = Stage::Inflate;
bool g_stepDone = false;
bool g_summaryPrinted = false;
ScenarioReport g_report{"SS"};
int32_t g_notesAdded = 0;
uint32_t g_crcFirst = 0;
size_t g_bytesFirst = 0;
int32_t g_heldCompletedBefore = 0;
/// The held leg's evidence that its write really was held: the document writes the byte channel had served before
/// the save, when the hold began (0 until the save reached its write), and how long after that the write landed (0
/// until it has).
int32_t g_heldWriteServedBefore = 0;
uint64_t g_heldStartUs = 0;
uint64_t g_heldWriteUs = 0;
/// The save's document-step ticks when the hold began, and how many it spent before the held write landed.
int32_t g_heldTicksBefore = 0;
int32_t g_heldTicks = 0;
uint32_t g_crcReference = 0;
size_t g_bytesReference = 0;
/// Whether the load a wait stage is driving has started, or is still waiting on the load browser's own listing.
bool g_loadBegun = false;
/// The startup-song mode before the upgrade leg set LASTOPENED, put back after it.
StartupSongMode g_startupModeBefore = StartupSongMode::BLANK;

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
		(void)opened->close();
		return false;
	}
	out.assign(*size, 0);
	auto read = opened->read(std::span<std::byte>(reinterpret_cast<std::byte*>(out.data()), *size));
	(void)opened->close();
	return read.has_value() && read->size() == *size;
}

/// Grow the song until its document outgrows the staging buffer at least twice over.
///
/// Notes are what make a song document big, so this adds them through the model rather than by
/// writing XML by hand. The target is expressed in DOUBLINGS rather than bytes because the buffer's
/// growth is what the fixture exists to exercise; the byte figure that satisfies it will drift as
/// the song format changes and the doubling count will not.
void inflateSong() {
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (clip == nullptr) {
		g_report.fail("SETUP there is no clip to add notes to");
		return;
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	const int32_t clipLength = clip->loopLength();
	if (clipLength <= 0) {
		g_report.fail("SETUP the clip has no length to place notes in");
		return;
	}

	// Notes that overlap are MERGED rather than added, which would silently produce a smaller
	// document than intended -- so they are spaced, and the count is reported either way.
	const int32_t noteLength = 1;
	const int32_t step = clipLength / kNotesPerRow > 0 ? clipLength / kNotesPerRow : 1;

	for (int32_t y = 0; y < kNoteRows; y++) {
		ModelStackWithNoteRow* rowStack = clip->getOrCreateNoteRowForYNote(60 + y, modelStack, nullptr);
		if (rowStack == nullptr) {
			continue;
		}
		NoteRow* row = rowStack->getNoteRowAllowNull();
		if (row == nullptr) {
			continue;
		}
		for (int32_t n = 0; n < kNotesPerRow; n++) {
			const int32_t pos = (n * step) % clipLength;
			if (row->attemptNoteAdd(pos, noteLength, 64, row->getDefaultProbability(), row->getDefaultIterance(),
			                        row->getDefaultFill(rowStack), rowStack, nullptr)
			    != 0) {
				g_notesAdded++;
			}
		}
	}
	printf("SS-SETUP notes=%d\n", g_notesAdded);
}

/// Whether every machine a song save runs on has gone quiet.
///
/// Three of them: the sample collection, the staged document write, and the staged-save machine the
/// base class drives. Reading the card while any is still running asks a question the save has not
/// answered yet.
bool saveMachineryIdle() {
	return !saveSongUI.collectInFlight() && !saveSongUI.docInFlight() && !SaveUI::saveInFlight();
}

/// The song beginSavedSongLoad() named, for the load savedSongLoadRunning() begins.
std::string g_loadPath;

/// Start loading the saved document back through the real loader.
///
/// Bytes that look plausible are not the claim; a song is. A staged write that produced a broken
/// header or lost its closing tag would satisfy any comparison between two staged builds, because
/// both would be broken identically.
///
/// Starting and waiting are separate STAGES rather than one blocking helper. A load is driven by the
/// harness's tick pump -- the channels and the repeating tasks run BETWEEN ticks -- so a helper that
/// spun here could never see one finish, however long it waited.
bool beginSavedSongLoad(const char* path) {
	currentSong->setSongFullPath(path);
	g_loadPath = path;
	g_loadBegun = false;
	return openUI(&loadSongUI);
}

/// Drive the load beginSavedSongLoad() opened, one tick at a time.
///
/// The load browser's own listing lands first, as a LOAD press waits for it: loading over a listing still suspended
/// would leave its machine active for the next browser to resume as its own. Only then does the load start, once.
/// @return Whether the load is still running.
bool savedSongLoadRunning() {
	if (!g_loadBegun) {
		if (Browser::isListingInProgress()) {
			loadSongUI.graphicsRoutine();
			return true;
		}
		songLoader.beginLoad(g_loadPath);
		g_loadBegun = true;
		return true;
	}
	return songLoader.isLoadingSong();
}

void runTick() {
	switch (g_stage) {
	case Stage::Inflate: {
		(void)deluge::io::unlink(kSavePath);
		// The card image is keyed by the fixture's fingerprint and SHARED between runs, so anything a
		// previous run left behind is still here. A save that abandons leaves its temp file, which
		// makes the next run's temp-name search take more attempts and its step count drift -- so the
		// run starts by clearing them rather than by hoping.
		for (int32_t t = 0; t < 16; t++) {
			std::string temp = "SONGS/TEMP";
			temp.append(deluge::string::fromInt(t, 4));
			temp.append(deluge::storage::extensionOf(deluge::storage::kSongSaveFormat));
			(void)deluge::io::unlink(temp);
		}
		inflateSong();
		g_stage = g_report.clean() ? Stage::Fixture : Stage::Report;
		break;
	}
	case Stage::Fixture: {
		// the save pushes the overwrite context menu with openUI(), which needs a root UI
		// beneath it -- this harness boots without one.
		changeRootUI(&arrangerView);
		(void)SongSaveChannelProbe::openOn(kSaveDir);
		g_stage = Stage::FixtureWait;
		break;
	}
	case Stage::FixtureWait: {
		if (!SongSaveChannelProbe::listingInProgress()) {
			g_stage = Stage::SaveFirst;
		}
		break;
	}
	case Stage::SaveFirst: {
		SongSaveChannelProbe::typeName(kSaveName);
		deluge_file_bytes_set_latency_ms(kBackLatencyMs);
		SongSaveChannelProbe::pressEnter();
		g_stage = Stage::SaveFirstBack;
		break;
	}
	case Stage::SaveFirstBack: {
		// SS-BACKMIDSAVE / SS-EXITMIDSAVE. Leave the save screen while the save is still running, both ways a
		// user can: a BACK press, and the long-press exit the BACK timer fires. A song save spans many ticks
		// with the UI live; this guards against leaving closing the save screen mid-save, which would leave the
		// save's own close() running against a UI stack it is no longer on and reading uiNavigationHierarchy[-1]
		// out of bounds.
		const bool inFlight = saveSongUI.collectInFlight() || saveSongUI.docInFlight() || SaveUI::saveInFlight();
		SongSaveChannelProbe::pressBack();
		const bool backBlocked = getCurrentUI() == &saveSongUI;
		printf("SS-BACKMIDSAVE inFlight=%d back=%d\n", (int)inFlight, (int)backBlocked);
		if (!inFlight) {
			g_report.fail("BACKMIDSAVE the save had already finished; nothing was pressed mid-save, so this proves "
			              "nothing");
		}
		else if (!backBlocked) {
			g_report.fail("BACKMIDSAVE BACK closed the save screen while the save was still running");
		}
		if (backBlocked) {
			(void)saveSongUI.exitUI();
			const bool exitBlocked = getCurrentUI() == &saveSongUI;
			printf("SS-EXITMIDSAVE exit=%d\n", (int)exitBlocked);
			if (!exitBlocked) {
				g_report.fail("EXITMIDSAVE a long-press exit closed the save screen while the save was running");
			}
		}
		else {
			printf("SS-EXITMIDSAVE exit=skipped\n");
		}
		deluge_file_bytes_set_latency_ms(0);
		g_wait = Wait{g_report, "the first save finishing", kMaxWaitTicks};
		g_stage = Stage::SaveFirstWait;
		break;
	}
	case Stage::SaveFirstWait: {
		switch (g_wait.poll(saveMachineryIdle())) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			g_stage = Stage::SaveFirstCheck;
			break;
		case WaitState::Expired:
			g_stage = Stage::Report;
			break;
		}
		break;
	}
	case Stage::SaveFirstCheck: {
		// SS-GREW first. If the fixture did not outgrow the buffer, every other check here is running
		// over a path that never grows the staged buffer, and saying so first is what stops a green run being
		// mistaken for a meaningful one.
		const int32_t doublings = SaveSongUI::stagedDocumentGrowths();
		printf("SS-GREW doublings=%d\n", doublings);
		if (doublings < 2) {
			g_report.fail("GREW the song did not outgrow the staging buffer twice; the growth path was"
			              " not exercised and the fixture needs to be bigger");
		}

		std::vector<uint8_t> bytes;
		if (!readWholeFile(kSavePath, bytes)) {
			g_report.fail("SAVED the save wrote no file at %s", kSavePath);
			g_stage = Stage::Report;
			break;
		}
		g_crcFirst = crc32(bytes.data(), bytes.size());
		g_bytesFirst = bytes.size();
		printf("SS-SAVED bytes=%zu crc=%08X\n", g_bytesFirst, g_crcFirst);

		// SS-VERIFIED. The read-back check runs INSIDE the save, and a save that fails it abandons --
		// after having already written the file. So the file being here says nothing; only the save
		// reaching its end does. Reporting the real count rather than a fixed string is the
		// difference between a check and a decoration.
		const int32_t completed = SaveSongUI::documentSavesCompleted();
		printf("SS-VERIFIED completedSaves=%d\n", completed);
		if (completed != 1) {
			g_report.fail("VERIFIED the save wrote a file but never completed; its read-back check"
			              " rejected what it had written");
		}

		if (!beginSavedSongLoad(kSavePath)) {
			g_report.fail("PARSES the saved document could not even be opened for loading");
			g_stage = Stage::Reopen;
			break;
		}
		g_wait = Wait{g_report, "the saved song loading", kMaxWaitTicks};
		g_stage = Stage::ParseWait;
		break;
	}
	case Stage::ParseWait: {
		switch (g_wait.poll(!savedSongLoadRunning())) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			g_stage = Stage::ParseCheck;
			break;
		case WaitState::Expired:
			g_stage = Stage::Reopen;
			break;
		}
		break;
	}
	case Stage::ParseCheck: {
		printf("SS-PARSES ok\n");
		g_stage = Stage::Reopen;
		break;
	}
	case Stage::Reopen: {
		// A successful save ENDS in close(), which pops the browser off the UI stack, so a second
		// save has to reach the save screen again exactly as the user would.
		changeRootUI(&arrangerView);
		(void)SongSaveChannelProbe::openOn(kSaveDir);
		// Typing happens on the NEXT tick: the listing this open starts is async, and when it settles
		// it picks a brand-new unused name, which would silently aim the second save at a free slot.
		g_stage = Stage::SaveSecond;
		break;
	}
	case Stage::SaveSecond: {
		SongSaveChannelProbe::typeName(kSaveName);
		SongSaveChannelProbe::pressEnter();
		g_wait = Wait{g_report, "the occupied save answering", kMaxWaitTicks};
		g_stage = Stage::SaveSecondWait;
		break;
	}
	case Stage::SaveSecondWait: {
		// The existence answer lands on a LATER tick than the key press, so this check must wait rather
		// than read the prompt on the same tick as the key press.
		switch (g_wait.poll(saveMachineryIdle())) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			g_stage = Stage::SaveSecondCheck;
			break;
		case WaitState::Expired:
			g_stage = Stage::Report;
			break;
		}
		break;
	}
	case Stage::SaveSecondCheck: {
		if (!SongSaveChannelProbe::overwritePromptOpen()) {
			g_report.fail("INTACT saving onto an existing song did not prompt");
			g_stage = Stage::Report;
			break;
		}
		g_stage = Stage::Confirm;
		break;
	}
	case Stage::Confirm: {
		SongSaveChannelProbe::confirmOverwrite();
		g_wait = Wait{g_report, "the confirmed overwrite finishing", kMaxWaitTicks};
		g_stage = Stage::ConfirmWait;
		break;
	}
	case Stage::ConfirmWait: {
		// Confirming STARTS the overwrite; it does not perform it.
		switch (g_wait.poll(saveMachineryIdle())) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			g_stage = Stage::ConfirmCheck;
			break;
		case WaitState::Expired:
			g_stage = Stage::Report;
			break;
		}
		break;
	}
	case Stage::ConfirmCheck: {
		// SS-INTACT. Whatever the overwrite did, a song must still be here and must still load. When
		// the save succeeds this is the new one; when it fails partway it is the old one, untouched,
		// which is the property that justifies writing to a temp name and renaming.
		std::vector<uint8_t> bytes;
		if (!readWholeFile(kSavePath, bytes)) {
			g_report.fail("INTACT nothing is left at %s after the overwrite", kSavePath);
		}
		else if (!beginSavedSongLoad(kSavePath)) {
			g_report.fail("INTACT what is left at %s could not be opened for loading", kSavePath);
		}
		else {
			g_bytesFirst = bytes.size();
			g_wait = Wait{g_report, "the surviving song loading", kMaxWaitTicks};
			g_stage = Stage::IntactWait;
			break;
		}
		g_stage = Stage::Report;
		break;
	}
	case Stage::IntactWait: {
		switch (g_wait.poll(!savedSongLoadRunning())) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			g_stage = Stage::IntactCheck;
			break;
		case WaitState::Expired:
			g_stage = Stage::Report;
			break;
		}
		break;
	}
	case Stage::IntactCheck: {
		printf("SS-INTACT bytes=%zu\n", g_bytesFirst);
		g_stage = Stage::ReferenceOpen;
		break;
	}
	case Stage::ReferenceOpen: {
		// SS-HELD's reference: the song as it stands now, saved without a hold. The earlier legs load songs back,
		// so the first save's bytes are not this song's.
		(void)deluge::io::unlink(kReferencePath);
		changeRootUI(&arrangerView);
		(void)SongSaveChannelProbe::openOn(kSaveDir);
		g_stage = Stage::ReferenceSave;
		break;
	}
	case Stage::ReferenceSave: {
		SongSaveChannelProbe::typeName(kReferenceName);
		SongSaveChannelProbe::pressEnter();
		g_wait = Wait{g_report, "the reference save finishing", kMaxWaitTicks};
		g_stage = Stage::ReferenceWait;
		break;
	}
	case Stage::ReferenceWait: {
		switch (g_wait.poll(saveMachineryIdle())) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			g_stage = Stage::ReferenceCheck;
			break;
		case WaitState::Expired:
			g_stage = Stage::Report;
			break;
		}
		break;
	}
	case Stage::ReferenceCheck: {
		std::vector<uint8_t> bytes;
		if (!readWholeFile(kReferencePath, bytes)) {
			g_report.fail("HELD the unheld reference save wrote no file");
			g_stage = Stage::Report;
			break;
		}
		g_crcReference = crc32(bytes.data(), bytes.size());
		g_bytesReference = bytes.size();
		(void)deluge::io::unlink(kReferencePath);
		g_stage = Stage::HeldOpen;
		break;
	}
	case Stage::HeldOpen: {
		// SS-HELD. A write the channel is still running cannot be cancelled, so a save must wait it out however
		// long the card takes: giving up releases the serialiser the write is still copying from.
		(void)deluge::io::unlink(kHeldPath);
		changeRootUI(&arrangerView);
		(void)SongSaveChannelProbe::openOn(kSaveDir);
		g_stage = Stage::HeldSave;
		break;
	}
	case Stage::HeldSave: {
		g_heldCompletedBefore = SaveSongUI::documentSavesCompleted();
		g_heldWriteServedBefore = SaveSongUI::documentWriteChannelServedOps();
		g_heldWriteUs = 0;
		g_heldStartUs = 0;
		SongSaveChannelProbe::typeName(kHeldName);
		// Only the document write is held: the steps before it may be given up on past the stall bound, and would
		// be. The save runs its steps on its own job, as soon as the channel answers, so the hold is set before the
		// save starts rather than when the write is observed about to issue -- no scenario tick falls in between.
		g_heldTicksBefore = SaveSongUI::channelDocumentTicks();
		deluge_file_bytes_set_write_from_latency_ms(kHeldLatencyMs);
		SongSaveChannelProbe::pressEnter();
		g_wait = Wait{g_report, "the held save finishing", kMaxWaitTicks};
		g_stage = Stage::HeldWait;
		break;
	}
	case Stage::HeldWait: {
		// The held save names a free target, so the document machine's first channel step is the write: the hold is
		// timed from the machine's start, not from Enter, which the existence check and collection come between.
		if (g_heldStartUs == 0 && saveSongUI.docInFlight()) {
			g_heldStartUs = deluge_clock_now();
		}
		if (g_heldStartUs != 0 && g_heldWriteUs == 0
		    && SaveSongUI::documentWriteChannelServedOps() > g_heldWriteServedBefore) {
			g_heldWriteUs = deluge_clock_now() - g_heldStartUs;
			g_heldTicks = SaveSongUI::channelDocumentTicks() - g_heldTicksBefore;
			deluge_file_bytes_set_write_from_latency_ms(0);
		}
		switch (g_wait.poll(saveMachineryIdle())) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			deluge_file_bytes_set_write_from_latency_ms(0);
			g_stage = Stage::HeldCheck;
			break;
		case WaitState::Expired:
			deluge_file_bytes_set_write_from_latency_ms(0);
			(void)deluge::io::unlink(kHeldPath);
			g_stage = Stage::Report;
			break;
		}
		break;
	}
	case Stage::HeldCheck: {
		const int32_t completed = SaveSongUI::documentSavesCompleted() - g_heldCompletedBefore;
		std::vector<uint8_t> bytes;
		const bool present = readWholeFile(kHeldPath, bytes);
		const uint32_t crc = present ? crc32(bytes.data(), bytes.size()) : 0;
		const auto heldUs = static_cast<long long>(g_heldWriteUs);
		const auto bound = static_cast<long long>(saveSongUI.documentStallLimitUs());
		printf("SS-HELD completed=%d present=%d bytes=%zu crc=%08X heldUs=%lld heldTicks=%d boundUs=%lld ticks=%d\n",
		       (int)completed, (int)present, bytes.size(), crc, heldUs, (int)g_heldTicks, bound, g_wait.ticks());
		if (heldUs <= bound) {
			g_report.fail("HELD the document write landed within the stall bound; nothing was held past it, so this "
			              "proves nothing");
		}
		else if (completed != 1) {
			g_report.fail("HELD a save whose write the channel held past the stall bound gave up");
		}
		else if (!present || bytes.size() != g_bytesReference || crc != g_crcReference) {
			g_report.fail("HELD the held save's file is not the document an unheld save of the same song writes "
			              "(%zu bytes, %08X)",
			              g_bytesReference, g_crcReference);
		}
		(void)deluge::io::unlink(kHeldPath);
		g_stage = Stage::UpgradeOpen;
		break;
	}
	case Stage::UpgradeOpen: {
		// SS-UPGRADE. The song in memory was loaded from an XML file; saving it under the same name writes the JSON
		// copy beside it and leaves the XML file as it was, and the song is then the JSON copy.
		(void)deluge::io::unlink(kUpgradePath);
		auto file = deluge::io::File::open(kUpgradeXmlPath, DELUGE_FILE_WRITE_CREATE);
		const bool written =
		    file.has_value()
		    && file->write(std::as_bytes(std::span{kUpgradeXmlBytes.data(), kUpgradeXmlBytes.size()})).has_value()
		    && file->close().has_value();
		if (!written) {
			g_report.fail("UPGRADE the XML song could not be written");
			g_stage = Stage::Report;
			break;
		}
		currentSong->setSongFullPath(kUpgradeXmlPath);
		g_startupModeBefore = FlashStorage::defaultStartupSongMode;
		FlashStorage::defaultStartupSongMode = StartupSongMode::LASTOPENED;
		(void)deluge::io::unlink(kSettingsPath);
		changeRootUI(&arrangerView);
		(void)SongSaveChannelProbe::openOn(kSaveDir);
		g_stage = Stage::UpgradeSave;
		break;
	}
	case Stage::UpgradeSave: {
		SongSaveChannelProbe::typeName(kUpgradeName);
		SongSaveChannelProbe::pressEnter();
		g_wait = Wait{g_report, "the upgrade save finishing", kMaxWaitTicks};
		g_stage = Stage::UpgradeWait;
		break;
	}
	case Stage::UpgradeWait: {
		switch (g_wait.poll(saveMachineryIdle())) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			g_stage = Stage::UpgradeCheck;
			break;
		case WaitState::Expired:
			g_stage = Stage::Report;
			break;
		}
		break;
	}
	case Stage::UpgradeCheck: {
		const bool prompted = SongSaveChannelProbe::overwritePromptOpen();
		std::vector<uint8_t> xml;
		std::vector<uint8_t> json;
		const bool kept = readWholeFile(kUpgradeXmlPath, xml) && xml.size() == kUpgradeXmlBytes.size()
		                  && std::memcmp(xml.data(), kUpgradeXmlBytes.data(), xml.size()) == 0;
		const bool saved = readWholeFile(kUpgradePath.c_str(), json);
		const std::string path = currentSong->getSongFullPath();
		printf("SS-UPGRADE prompted=%d kept=%d saved=%d path=%s\n", (int)prompted, (int)kept, (int)saved, path.c_str());
		if (prompted) {
			g_report.fail("UPGRADE saving over a song loaded from XML asked to overwrite");
			SongSaveChannelProbe::pressBack();
		}
		if (!kept) {
			g_report.fail("UPGRADE the XML song is gone or changed");
		}
		if (!saved) {
			g_report.fail("UPGRADE nothing was saved at %s", kUpgradePath.c_str());
		}
		if (path != kUpgradePath) {
			g_report.fail("UPGRADE the song is now %s, not %s", path.c_str(), kUpgradePath.c_str());
		}
		g_wait = Wait{g_report, "the settings write landing", kSettingsTicks};
		g_stage = Stage::UpgradeSettingsCheck;
		break;
	}
	case Stage::UpgradeSettingsCheck: {
		// With LASTOPENED, the song recorded must be the copy the save wrote: the XML beside it no longer has the
		// song's latest state.
		const WaitState landed = g_wait.poll(deluge::storage::bytes::idle());
		if (landed == WaitState::Pending) {
			break;
		}
		if (landed == WaitState::Met) {
			std::vector<uint8_t> settings;
			const bool read = readWholeFile(kSettingsPath, settings);
			const std::string text(settings.begin(), settings.end());
			const bool recorded = read && text.find(kUpgradePath) != std::string::npos;
			printf("SS-UPGRADE lastOpened recorded=%d\n", (int)recorded);
			if (!recorded) {
				g_report.fail("UPGRADE with LASTOPENED, the settings do not name %s after the save",
				              kUpgradePath.c_str());
			}
		}
		FlashStorage::defaultStartupSongMode = g_startupModeBefore;
		(void)deluge::io::unlink(kUpgradePath);
		(void)deluge::io::unlink(kUpgradeXmlPath);
		g_stage = Stage::Report;
		break;
	}
	case Stage::Report: {
		// Both arms are reported, and the gate holds them to account for every card step between
		// them: either number alone reads as a success on a build where half the steps quietly took
		// the other arm.
		printf("SS-SUMMARY served=%d inlineServed=%d channelTicks=%d steps=%d writeServed=%d\n",
		       (int)SaveSongUI::documentChannelServedOps(), (int)SaveSongUI::documentInlineServedOps(),
		       (int)SaveSongUI::channelDocumentTicks(), (int)SaveSongUI::documentSteps(),
		       (int)SaveSongUI::documentWriteChannelServedOps());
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

void deluge_scenario_song_save_channel_begin(void) {
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Inflate;
	g_stepDone = false;
	g_summaryPrinted = false;
	g_report.reset();
	g_notesAdded = 0;
	g_crcFirst = 0;
	g_bytesFirst = 0;
	g_heldCompletedBefore = 0;
	g_heldWriteServedBefore = 0;
	g_heldStartUs = 0;
	g_heldWriteUs = 0;
	g_heldTicksBefore = 0;
	g_heldTicks = 0;
	g_crcReference = 0;
	g_bytesReference = 0;
}

bool deluge_scenario_song_save_channel_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_song_save_channel_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}
	g_stepDone = false;
	runTick();
	// Nothing this tick queued runs anywhere else: the step is done when the tick returns.
	g_stepDone = true;
}

bool deluge_scenario_song_save_channel_step_done(void) {
	return g_stepDone;
}

int32_t deluge_scenario_song_save_channel_failures(void) {
	return g_report.failures();
}

} // extern "C"
