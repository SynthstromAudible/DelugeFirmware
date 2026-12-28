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
/// @brief The pattern-load gate: a pattern file loaded through the real pattern browser, after boot.
///
/// The boot song's synth clip is given notes, written to a pattern file with the firmware's own pattern writer, and
/// cleared. The pattern browser is then opened the way the clip view's LOAD gesture opens it, once per leg: Enter,
/// a PLAY preview, a preview discarded by BACK, and Enter pressed over a preview still in flight. Each leg must leave
/// exactly the notes it should, and none may make a synchronous card call on the interaction tier: every byte of the
/// pattern has to arrive through the channels.
///
/// Gate pattern-load:
///     a pattern file, written from notes on the boot song's synth clip by the firmware's own pattern writer, must load
///     back through the real pattern browser with Enter, landing after the browser closes (PT-LOAD), and as a PLAY
///     preview (PT-PREVIEW), each putting back exactly the notes that were written onto a cleared clip. A preview
///     followed by BACK, pressed while the channel holds the preview's read, must paste nothing (PT-DISCARD), and Enter
///     pressed at that moment must land its own load (PT-SUPERSEDE). No leg may make a synchronous card call on the
///     interaction tier after boot (PT-TIER): the pattern's bytes must arrive through the channels.

#include "gui/ui/root_ui.h"
#include "scenarios/guest_drive.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "ui/scenes/root_kinds.h"

#include "definitions_cxx.hpp"
#include "gui/ui/load_browsers.h"
#include "gui/views/instrument_clip_root.h"
#include "io/file.hpp"
#include "libdeluge/file_bytes.h" // deluge_file_bytes_set_latency_ms
#include "libdeluge/tier.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/note_clipboard.h"
#include "ports/song_clip_timeline.h"
#include "storage/load/pattern_loader.h"
#include "storage/storage_manager.h"
#include "support/held_gestures.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/pattern_load/pattern_load_scene.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/shell/profile.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

import deluge.base.text.ascii;

// The headers above reach `third_party/printf/printf.h`, which soft-aliases `printf` to the embedded `printf_`. That
// implementation emits through `putchar_`, which the Rust BSP builds do not define -- this harness links the Rust BSP
// and has no provider, so the alias would turn every line this file writes into an undefined symbol at link time.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(pattern_load);

namespace {

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

constexpr const char* kFolder = "PATTERNS/MELODIC";
/// The fixture's name as the browser's entered text shows it, without its extension.
constexpr const char* kStem = "PT_TEST";
constexpr const char* kPath = "PATTERNS/MELODIC/PT_TEST.XML";
/// The rows the fixture writes notes on, as display rows of the clip: display rows are in the clip's scale by
/// construction, so the rows survive whatever scale the boot song is in.
constexpr int32_t kRows[] = {0, 2, 4};
/// The squares each row gets a note on. The pattern writer copies only what is on screen, so every note is on it.
constexpr int32_t kSquares[] = {0, 4, 8, 12};
constexpr int32_t kVelocity = 100;
/// How many ticks a leg is given to land its notes. A converted load stages the file over a handful of ticks; this is
/// far past that, and short enough that a load which never lands fails in seconds.
constexpr int32_t kLegTicks = 4000;
/// How long the byte channel holds each operation in the legs that act over a read the channel holds, in ms.
constexpr uint32_t kHoldMs = 20;

/// The legs, in order. Each starts from a cleared clip and a freshly opened browser.
enum class Leg : uint8_t {
	Load,      ///< Enter: the browser closes at once, and the notes land after it.
	Preview,   ///< PLAY: the notes land with the browser still open.
	Discard,   ///< PLAY, then BACK at once: the preview is discarded and lands nothing.
	Supersede, ///< PLAY, then Enter at once: Enter's load replaces the preview and lands after the browser closes.
	Count,
};

enum class Stage : uint8_t {
	Setup,
	Clear,
	Open,
	List,
	Act,
	Hold,
	Await,
	Report,
	Done,
};

Stage g_stage = Stage::Setup;
Leg g_leg = Leg::Load;
bool g_stepDone = false;
bool g_summaryPrinted = false;
ScenarioReport g_report{"PT"};
/// The wait of the stage in progress: the preview's read being held, then the leg's load settling.
Wait g_wait{g_report, "the preview's read held by the channel", kLegTicks};
InstrumentClip* g_clip = nullptr;
/// The notes the fixture wrote, as "yNote:pos:length:velocity" in row then position order.
std::vector<std::string> g_expected;
/// The meter's per-entry counts when the leg in progress began.
std::vector<uint32_t> g_entryBefore;
/// Each meter entry's synchronous calls during the legs' visits, summed over the legs (`accumulateTier`).
std::vector<uint32_t> g_entryDuringReads;

/// Every note in the clip, as "yNote:pos:length:velocity" in row then position order.
std::vector<std::string> notesOf(InstrumentClip* clip) {
	std::vector<std::string> out;
	for (NoteRow& row : clip->noteRows) {
		for (Note& note : row.notes) {
			out.push_back(std::to_string(row.y()) + ":" + std::to_string(note.pos) + ":" + std::to_string(note.length)
			              + ":" + std::to_string(note.getVelocity()));
		}
	}
	return out;
}

/// Put the fixture's notes on the clip, through the note-add entry point a pad press uses.
bool addFixtureNotes() {
	const deluge::ui::scenes::timeline::TimelineState timeline = deluge::ports::song_clip_timeline();
	const int32_t length = timeline.pos_from_square(1) - timeline.pos_from_square(0);
	if (length <= 0) {
		g_report.fail("the clip view shows no time: a square is zero ticks wide");
		return false;
	}
	for (int32_t yDisplay : kRows) {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* ms = currentSong->setupModelStackWithCurrentClip(memory);
		const int32_t yNote = g_clip->getYNoteFromYDisplay(yDisplay, currentSong);
		ModelStackWithNoteRow* rowStack = g_clip->getOrCreateNoteRowForYNote(yNote, ms);
		NoteRow* row = (rowStack != nullptr) ? rowStack->getNoteRowAllowNull() : nullptr;
		if (row == nullptr) {
			g_report.fail("no note row for a fixture note");
			return false;
		}
		for (int32_t square : kSquares) {
			(void)row->attemptNoteAdd(timeline.pos_from_square(square), length, kVelocity, row->getDefaultProbability(),
			                          row->getDefaultIterance(), row->getDefaultFill(rowStack), rowStack);
		}
	}
	return true;
}

/// Write the clip's on-screen notes to kPath with the pattern writer the save browser uses.
bool writePatternFile() {
	(void)deluge::io::mkdir("PATTERNS");
	(void)deluge::io::mkdir(kFolder);
	(void)deluge::io::unlink(kPath);
	Error error = StorageManager::createXMLFile(kPath, smSerializer, /*mayOverwrite=*/true, /*displayErrors=*/false);
	if (error != Error::NONE) {
		g_report.fail("the pattern file could not be created");
		return false;
	}
	if (deluge::ports::write_pattern(GetSerializer(), deluge::ports::shown_clip_window(), false)
	    != deluge::ui::scenes::bind::CopyResult::Copied) {
		g_report.fail("the clip's window was not copied");
		return false;
	}
	error = GetSerializer().closeFileAfterWriting(kPath, nullptr, nullptr);
	if (error != Error::NONE) {
		g_report.fail("the pattern file could not be written");
		return false;
	}
	return true;
}

/// Remove every note from the clip, as the clip's CLEAR gesture does.
void clearNotes() {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* ms = currentSong->setupModelStackWithCurrentClip(memory);
	g_clip->clear(nullptr, ms, /*clearAutomation=*/false, /*clearSequenceAndMPE=*/true);
}

/// Snapshot the meter's per-entry counts.
void snapshotTier() {
	g_entryBefore.clear();
	for (uint8_t e = 0; e < deluge_tier_sync_entries(); ++e) {
		g_entryBefore.push_back(deluge_tier_sync_count(e));
	}
}

/// Add the calls each meter entry made since `snapshotTier` to the legs' sum. The window is a leg's whole visit: from
/// the browser opening, its folder's listing included, to the leg's end.
void accumulateTier() {
	g_entryDuringReads.resize(deluge_tier_sync_entries(), 0);
	for (uint8_t e = 0; e < deluge_tier_sync_entries(); ++e) {
		g_entryDuringReads[e] += deluge_tier_sync_count(e) - ((e < g_entryBefore.size()) ? g_entryBefore[e] : 0);
	}
}

/// Whether the pattern load browser is up on the guest.
bool patternBrowserOnTop() {
	return deluge::harness::guestTop(deluge::ui::scenes::pattern_load::kPatternLoadSceneKind);
}

/// Open the pattern browser on the clip, as the clip view's LOAD gesture does.
bool openBrowser(const char* leg) {
	deluge::ui::scenes::spec::stage({});
	const bool opened = deluge::gui::ui::openPatternLoadBrowser(deluge::gui::ui::PatternPaste::Plain);
	deluge::harness::guestTick();
	printf("PT-OPEN leg=%s opened=%d browserOnTop=%d\n", leg, opened ? 1 : 0, patternBrowserOnTop() ? 1 : 0);
	if (!opened) {
		g_report.fail("the pattern browser could not be opened");
	}
	return opened;
}

/// Tick the guest while the browser's listing runs, as the guest's tick runs it on the device. True once it has
/// finished.
bool listingFinished() {
	if (deluge::ui::scenes::pattern_load::pattern_load_scene().listing_busy()) {
		deluge::harness::guestTick();
		return false;
	}
	return true;
}

/// Whether the listing left the fixture selected.
bool fixtureSelected(const char* leg) {
	const auto& browser = deluge::ui::scenes::pattern_load::pattern_load_scene();
	const std::string name{browser.entered_text()};
	const bool selected = browser.file_index() >= 0 && deluge::base::text::caseless_equal(name, kStem);
	printf("PT-LISTED leg=%s selected=%d name=%s\n", leg, selected ? 1 : 0, name.c_str());
	if (!selected) {
		g_report.fail("the listing did not select the fixture");
	}
	return selected;
}

const char* legName(Leg leg) {
	switch (leg) {
	case Leg::Load:
		return "load";
	case Leg::Preview:
		return "preview";
	case Leg::Discard:
		return "discard";
	case Leg::Supersede:
		return "supersede";
	default:
		return "?";
	}
}

/// Tick the guest while the browser is up. The pattern read runs on its own job, which the app loop runs when the read
/// is asked for and when the channel answers.
void tickLoad() {
	if (patternBrowserOnTop()) {
		deluge::harness::guestTick();
	}
}

/// Whether the leg has finished: no pattern read left in flight.
bool legSettled() {
	return !deluge::storage::load::patternLoader.inFlight();
}

void reportLeg() {
	const std::vector<std::string> notes = notesOf(g_clip);
	const bool wantNotes = (g_leg != Leg::Discard);
	const bool landed = wantNotes ? (notes == g_expected) : notes.empty();
	const bool browserOnTop = patternBrowserOnTop();
	// Enter closes the browser; a preview leaves it open.
	const bool browserRight = browserOnTop == (g_leg == Leg::Preview);
	const bool ok = landed && legSettled() && browserRight;
	printf("PT-%s ok=%d notes=%d want=%d ticks=%d browserOnTop=%d inFlight=%d\n",
	       g_leg == Leg::Load      ? "LOAD"
	       : g_leg == Leg::Preview ? "PREVIEW"
	       : g_leg == Leg::Discard ? "DISCARD"
	                               : "SUPERSEDE",
	       ok ? 1 : 0, static_cast<int>(notes.size()), wantNotes ? static_cast<int>(g_expected.size()) : 0,
	       g_wait.ticks(), browserOnTop ? 1 : 0, deluge::storage::load::patternLoader.inFlight() ? 1 : 0);
	if (!ok) {
		switch (g_leg) {
		case Leg::Load:
			g_report.fail("Enter did not load the pattern's notes after closing the browser");
			break;
		case Leg::Preview:
			g_report.fail("PLAY did not preview the pattern's notes");
			break;
		case Leg::Discard:
			g_report.fail("a preview discarded by BACK still pasted");
			break;
		default:
			g_report.fail("Enter over a preview in flight did not land its own load");
			break;
		}
	}
}

/// The press that lands on a preview whose read the channel holds: BACK discards it, Enter replaces it.
void actOverHeldRead() {
	using namespace deluge::hid::button;
	if (g_leg == Leg::Discard) {
		deluge::harness::guestPress(deluge::ui::shell::ButtonId::Back);
	}
	else {
		deluge::harness::guestPress(deluge::ui::shell::ButtonId::SelectEnc);
	}
}

/// Press the leg's buttons, as a user would, against the listing's selection.
void act() {
	using namespace deluge::hid::button;
	switch (g_leg) {
	case Leg::Load:
		deluge::harness::guestPress(deluge::ui::shell::ButtonId::SelectEnc);
		break;
	case Leg::Preview:
		// Press and release: the press previews, and each edge toggles playback, so the pair leaves it stopped.
		deluge::harness::guestPress(deluge::ui::shell::ButtonId::Play);
		break;
	case Leg::Discard:
	case Leg::Supersede:
		// The preview first; the second press waits in Stage::Hold until the channel holds the preview's buffer.
		deluge::harness::guestPress(deluge::ui::shell::ButtonId::Play);
		break;
	default:
		break;
	}
}

/// Whether @p name is a meter entry that reaches the card. `dir_read` and `dir_close` do not: they walk, and then drop,
/// the in-memory snapshot the directory channel's open already took, so a listing's enumeration is not card I/O.
bool touchesCard(const char* name) {
	return std::strcmp(name, "dir_read") != 0 && std::strcmp(name, "dir_close") != 0;
}

void report() {
	uint32_t total = 0;
	for (uint8_t e = 0; e < deluge_tier_sync_entries(); ++e) {
		const uint32_t n = (e < g_entryDuringReads.size()) ? g_entryDuringReads[e] : 0;
		if (n != 0) {
			printf("PT-TIER-AT entry=%s n=%u card=%d\n", deluge_tier_sync_name(e), n,
			       touchesCard(deluge_tier_sync_name(e)) ? 1 : 0);
		}
		if (touchesCard(deluge_tier_sync_name(e))) {
			total += n;
		}
	}
	printf("PT-TIER sync=%u\n", total);
	if (total != 0) {
		g_report.fail("the pattern legs made synchronous card calls on the interaction tier");
	}
	g_report.printResult();
	g_summaryPrinted = true;
}

void runTick() {
	switch (g_stage) {
	case Stage::Setup: {
		Clip* first = (std::ssize(currentSong->live.clips.session_clips) > 0) ? currentSong->live.clips.session_clips[0]
		                                                                      : nullptr;
		if (first == nullptr || first->type != ClipType::INSTRUMENT || first->output == nullptr
		    || first->output->type != OutputType::SYNTH) {
			g_report.fail("the boot song has no synth clip");
			g_stage = Stage::Report;
			break;
		}
		g_clip = static_cast<InstrumentClip*>(first);
		currentSong->setCurrentClip(g_clip);
		change_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		if (!addFixtureNotes() || !writePatternFile()) {
			g_stage = Stage::Report;
			break;
		}
		g_expected = notesOf(g_clip);
		clearNotes();
		const size_t cleared = notesOf(g_clip).size();
		printf("PT-SETUP notes=%d cleared=%d file=%s\n", static_cast<int>(g_expected.size()), static_cast<int>(cleared),
		       kPath);
		if (g_expected.size() != std::size(kRows) * std::size(kSquares) || cleared != 0) {
			g_report.fail("the fixture did not write, then clear, the notes it meant to");
			g_stage = Stage::Report;
			break;
		}
		g_leg = Leg::Load;
		g_stage = Stage::Open;
		break;
	}

	case Stage::Clear:
		if (playbackHandler.playbackState) {
			playbackHandler.endPlayback();
		}
		if (patternBrowserOnTop()) {
			deluge::harness::guestClose();
		}
		clearNotes();
		if (!notesOf(g_clip).empty()) {
			g_report.fail("the notes could not be cleared between legs");
			g_stage = Stage::Report;
			break;
		}
		g_stage = Stage::Open;
		break;

	case Stage::Open:
		// The leg's window opens before the browser does: its folder's listing is held to the channels too.
		snapshotTier();
		g_stage = openBrowser(legName(g_leg)) ? Stage::List : Stage::Report;
		break;

	case Stage::List:
		if (listingFinished()) {
			g_stage = fixtureSelected(legName(g_leg)) ? Stage::Act : Stage::Report;
		}
		break;

	case Stage::Act:
		if (g_leg == Leg::Discard || g_leg == Leg::Supersede) {
			// The read runs when its channel answers, so with no hold it can land before the next tick looks for it.
			deluge_file_bytes_set_latency_ms(kHoldMs);
		}
		act();
		if (g_leg == Leg::Discard || g_leg == Leg::Supersede) {
			g_wait = Wait{g_report, "the preview's read held by the channel", kLegTicks};
			g_stage = Stage::Hold;
		}
		else {
			g_wait = Wait{g_report, "the leg's load settling", kLegTicks};
			g_stage = Stage::Await;
		}
		break;

	case Stage::Hold: {
		// Ticked until the preview's read is issued, so the second press has to wait a held buffer out rather than
		// drop a read the channel has not started.
		tickLoad();
		const bool issued = deluge::storage::load::patternLoader.readIssued();
		if (!issued && !deluge::storage::load::patternLoader.inFlight()) {
			deluge_file_bytes_set_latency_ms(0);
			g_report.fail("the preview's load ended before its read was held");
			g_stage = Stage::Report;
			break;
		}
		switch (g_wait.poll(issued)) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			printf("PT-HELD leg=%s ticks=%d\n", legName(g_leg), g_wait.ticks());
			actOverHeldRead();
			deluge_file_bytes_set_latency_ms(0);
			g_wait = Wait{g_report, "the leg's load settling", kLegTicks};
			g_stage = Stage::Await;
			break;
		case WaitState::Expired:
			deluge_file_bytes_set_latency_ms(0);
			g_stage = Stage::Report;
			break;
		}
		break;
	}

	case Stage::Await:
		tickLoad();
		// An expired wait still reports the leg: its PT line is the evidence of how far the load got.
		if (g_wait.done(legSettled())) {
			accumulateTier();
			reportLeg();
			g_leg = static_cast<Leg>(static_cast<uint8_t>(g_leg) + 1);
			g_stage = (g_leg == Leg::Count) ? Stage::Report : Stage::Clear;
		}
		break;

	case Stage::Report:
		if (playbackHandler.playbackState) {
			playbackHandler.endPlayback();
		}
		if (patternBrowserOnTop()) {
			deluge::harness::guestClose();
		}
		report();
		g_stage = Stage::Done;
		break;

	case Stage::Done:
		break;
	}
}

} // namespace

extern "C" {

void deluge_scenario_pattern_load_begin(void) {
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Setup;
	g_leg = Leg::Load;
	g_stepDone = false;
	g_summaryPrinted = false;
	g_report.reset();
	g_wait = Wait{g_report, "the preview's read held by the channel", kLegTicks};
	g_clip = nullptr;
	g_expected.clear();
	g_entryBefore.clear();
}

bool deluge_scenario_pattern_load_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_pattern_load_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}
	g_stepDone = false;
	runTick();
	g_stepDone = true;
}

bool deluge_scenario_pattern_load_step_done(void) {
	return g_stepDone;
}

int32_t deluge_scenario_pattern_load_failures(void) {
	return g_report.failures();
}

} // extern "C"
