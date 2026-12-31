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
/// @brief Host-only C ABI for the save round-trip gate: save a song through the REAL song saver,
///        as the song save browser's ENTER starts it, load it back, save it again, and require the two written files to
///        be identical.
///
/// ## Why a round trip rather than a golden
///
/// The property that matters is that a saved song can be loaded and re-saved without losing
/// anything, and that is self-checking: nothing here is baselined, so there is no golden anyone can
/// quietly re-baseline into passing.
///
/// ## Why the second save overwrites the SAME name
///
/// a finished song save writes `currentSong->name = enteredText` as part of a successful save, so saving
/// the reloaded song under a DIFFERENT name would legitimately produce different bytes and the
/// comparison would fail for a reason that is not a defect. Overwriting the same name keeps every
/// name-derived field identical, so a difference can only come from the round trip losing something.
/// It also makes the second save the overwrite-prompt case, so one gesture covers both properties.
///
/// ## The seam is asserted by OUTCOME
///
/// Whether the overwrite prompt is due is read from the saver's own answer (its Exists event, on
/// which the song save browser asks to overwrite), not from a dispatch count. A count proves only
/// that an op was queued -- this gate exists to prove the save actually happened and the prompt
/// was actually called for.
///
/// @note Runs as a STEP MACHINE, because saving is staged across ticks: the gesture only STARTS
///       the save, whose card steps go through the channels and complete on later ticks, so every
///       check reads its result on a LATER tick than the gesture that caused it.
///
/// @note `DELUGE_HOST`-only, compiled into `deluge_app` (the harness directory is globbed into the
///       app's sources). Inert unless called.

#include "app/hosts.h"
#include "libdeluge/file_io.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "ui/scenes/root_kinds.h"

#include "io/file.hpp"
#include "model/song/song.h"
#include "storage/document_format.h"
#include "storage/load/song_loader.h"
#include "storage/save/document_saver.h"
#include "storage/save/song_saver.h"
#include "storage/save_dispatch.h"
#include "storage/storage_manager.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <vector>

using deluge::storage::load::songLoader;

using deluge::storage::save::documentSaver;
using deluge::storage::save::SongSaveEvent;
using deluge::storage::save::songSaver;

// The GUI headers above reach `third_party/printf/printf.h`, which soft-aliases `printf` to the embedded
// `printf_`. That implementation emits through `putchar_`, which the Rust BSP builds do not define --
// this harness links the Rust BSP and has no provider, so the alias turns every line this file
// writes into an undefined symbol at link time. Every one of those lines IS the gate's output.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(save_roundtrip);

/// Drives the song save as the song save browser does: ENTER hands the saver a request for the typed name, an
/// Exists answer is what puts the browser's overwrite prompt up, and the prompt's OK saves again allowed to
/// overwrite. The saver's events are heard here, as the browser hears them.
class SaveRoundtripProbe {
public:
	/// Put the save on a folder, with nothing typed yet.
	static bool openOn(const char* dir) {
		dir_ = dir;
		name_.clear();
		return true;
	}
	/// The save needs no listing: always false.
	static bool listingInProgress() { return false; }
	/// The name the user has typed, which is what the save is aimed at.
	static void typeName(const char* name) { name_ = name; }
	/// What an ENTER press starts.
	static void pressEnter() { save(false); }
	/// Whether the last save answered that its name is taken, and no save has landed since.
	static bool overwritePromptOpen() { return promptOpen_; }
	/// The overwrite prompt's OK: the same save, allowed to overwrite.
	static void confirmOverwrite() { save(true); }
	static const std::string& dir() { return dir_; }
	static const std::string& name() { return name_; }

private:
	static void save(bool mayOverwrite) {
		songSaver.beginSave(
		    {
		        .mayOverwrite = mayOverwrite,
		        .collectingSamples = false,
		        .filePath =
		            dir_ + "/" + name_ + std::string{deluge::storage::extensionOf(deluge::storage::kSongSaveFormat)},
		        .enteredText = name_,
		        .dirPath = dir_,
		    },
		    &heard);
	}
	static void heard(SongSaveEvent event, const deluge::storage::SaveRequest& /*request*/) {
		if (event == SongSaveEvent::Exists) {
			promptOpen_ = true;
		}
		else if (event == SongSaveEvent::Saved) {
			promptOpen_ = false;
		}
	}
	static inline std::string dir_;
	static inline std::string name_;
	static inline bool promptOpen_{};
};

namespace {

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

constexpr const char* kSaveDir = "SONGS";
constexpr const char* kSaveName = "SVTEST01";
/// Where the save lands: songs save in kSongSaveFormat.
const std::string kSavePathString =
    std::string{"SONGS/SVTEST01"} + std::string{deluge::storage::extensionOf(deluge::storage::kSongSaveFormat)};
const char* const kSavePath = kSavePathString.c_str();

enum class Stage : uint8_t {
	Fixture,
	FixtureWait,
	SaveFirst,
	SaveFirstWait,
	SaveFirstCheck,
	LoadBack,
	LoadBackWait,
	Reopen,
	SaveSecond,
	SaveSecondWait,
	SaveSecondCheck,
	Confirm,
	ConfirmWait,
	ConfirmCheck,
	Report,
	Done,
};

Stage g_stage = Stage::Fixture;
bool g_stepDone = false;
bool g_summaryPrinted = false;
ScenarioReport g_report{"SR"};
uint32_t g_crcFirst = 0;
uint32_t g_crcSecond = 0;
size_t g_bytesFirst = 0;
std::vector<uint8_t> g_first;

/// How long one save is given to finish before the run calls it wedged. A bound, not a timeout: an
/// unbounded wait presents as the harness hanging rather than as a failure anyone can read.
constexpr int32_t kMaxSaveWaitTicks = 200000;

/// The wait of the stage running; each stage that waits starts its own.
Wait g_wait{g_report, "the free save finishing", kMaxSaveWaitTicks};

/// Whether the save machinery has gone quiet.
///
/// A song save has not finished when `beginSave()` returns. It serialises, writes and finishes
/// across ticks, and collects samples on a second machine beside that. Reading back on the very next
/// tick would pass only if the save happened to finish inside the keypress.
bool saveMachineryIdle() {
	// Three machines: the sample collection, the staged document write the song save
	// runs on a machine of its own, and the staged-save machine the base class runs. Miss any one of
	// them and this reads the card while the save is still going.
	return !songSaver.collectInFlight() && !songSaver.docInFlight() && !documentSaver.inFlight();
}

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

/// Read a whole file. Returns false if it could not be opened -- which for this gate means the save
/// did not happen, and is the failure the whole scenario exists to surface.
bool readWholeFile(const char* path, std::vector<uint8_t>& out) {
	auto opened = deluge::io::File::open(path, DELUGE_FILE_READ);
	if (!opened.has_value()) {
		return false;
	}
	out.clear();
	uint8_t buf[512];
	while (true) {
		// read() returns the SUBSPAN actually filled, not a count: a short span is the end of file.
		auto read = opened->read(std::as_writable_bytes(std::span{buf, sizeof(buf)}));
		if (!read.has_value() || read->empty()) {
			break;
		}
		out.insert(out.end(), buf, buf + read->size());
	}
	(void)opened->close();
	return true;
}

/// The song file embeds a hex dump of `PadLEDs::imageStore` (`origin/main:src/deluge/hid/led/pad_leds.h`) as its
/// `preview` attribute -- 144 pads x 3 colours, the artwork the browser draws (song.cpp writes it right after
/// `previewNumPads`). That is live DISPLAY state, so it legitimately differs between two saves separated by a load, and
/// a byte-identity check over the whole file is asserting something the format does not promise.
///
/// So the round trip compares everything EXCEPT that one attribute's value, and asserts separately
/// that the attribute is still present and the right length -- skipping a region without checking it
/// is still there would let a save that dropped the artwork entirely pass.
constexpr const char* kPreviewTag = "preview";

/// @return the [start,end) byte range of the preview attribute's VALUE, or {0,0} if absent.
std::pair<size_t, size_t> previewValueRange(const std::vector<uint8_t>& bytes) {
	const std::string hay(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	// `previewNumPads` is written FIRST and contains "preview" as a prefix, so search past it --
	// matching it instead finds a 3-character value ("144") and silently compares the wrong field.
	size_t tag = hay.find(kPreviewTag);
	while (tag != std::string::npos) {
		const size_t after = tag + std::char_traits<char>::length(kPreviewTag);
		const char next = after < hay.size() ? hay[after] : '\0';
		if (!((next >= 'A' && next <= 'Z') || (next >= 'a' && next <= 'z'))) {
			break; // a real `preview` tag, not `previewNumPads`
		}
		tag = hay.find(kPreviewTag, after);
	}
	if (tag == std::string::npos) {
		return {0, 0};
	}
	// Past the character after the name -- XML's `=`, or the quote closing a JSON member's name -- to the value's
	// opening quote.
	const size_t open = hay.find('"', tag + std::char_traits<char>::length(kPreviewTag) + 1);
	if (open == std::string::npos) {
		return {0, 0};
	}
	const size_t close = hay.find('"', open + 1);
	if (close == std::string::npos) {
		return {0, 0};
	}
	return {open + 1, close};
}

/// Pull one integer attribute's value out of a saved song, for reporting what drifted.
int32_t attrValue(const std::vector<uint8_t>& bytes, const char* name) {
	const std::string hay(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	const size_t at = hay.find(name);
	if (at == std::string::npos) {
		return -9999;
	}
	// The value starts at the first digit or sign after the name: `name="7"` in XML, `"name": 7` in JSON.
	const size_t value = hay.find_first_of("-0123456789", at + std::strlen(name));
	if (value == std::string::npos) {
		return -9999;
	}
	return std::atoi(hay.c_str() + value);
}

/// Compare two saves ignoring only the preview artwork. Reports what it found either way.
bool sameIgnoringPreview(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
	const auto ra = previewValueRange(a);
	const auto rb = previewValueRange(b);
	if (ra.second == 0 || rb.second == 0) {
		printf("SR-ROUNDTRIP a save wrote no preview attribute at all\n");
		return false;
	}
	const size_t lena = ra.second - ra.first;
	const size_t lenb = rb.second - rb.first;
	// 144 pads * 3 colours * 2 hex chars. Pinned so a save that truncated the artwork still fails.
	if (lena != 864 || lenb != 864) {
		printf("SR-ROUNDTRIP preview length first=%zu second=%zu, wanted 864\n", lena, lenb);
		return false;
	}
	if (a.size() != b.size()) {
		return false;
	}
	for (size_t i = 0; i < a.size(); i++) {
		if (i >= ra.first && i < ra.second) {
			continue; // the artwork, which is display state
		}
		if (a[i] != b[i]) {
			printf("SR-ROUNDTRIP first difference outside the preview at offset %zu\n", i);
			char pre[65] = {0};
			char fa[49] = {0};
			char fb[49] = {0};
			const size_t back = i > 64 ? 64 : i;
			for (size_t k = 0; k < back; k++) {
				const uint8_t c = a[i - back + k];
				pre[k] = (c >= 32 && c < 127) ? (char)c : '.';
			}
			for (size_t k = 0; k < 48 && i + k < a.size(); k++) {
				fa[k] = (a[i + k] >= 32 && a[i + k] < 127) ? (char)a[i + k] : '.';
				fb[k] = (b[i + k] >= 32 && b[i + k] < 127) ? (char)b[i + k] : '.';
			}
			printf("SR-MAGNITUDE first=%d second=%d (song.cpp writes the SUM of\n"
			       "  insideWorldTickMagnitude + insideWorldTickMagnitudeOffsetFromBPM, but the load\n"
			       "  assigns it to insideWorldTickMagnitude ALONE and recomputes the offset)\n",
			       attrValue(a, "inputTickMagnitude"), attrValue(b, "inputTickMagnitude"));
			printf("SR-FIELD context=[%s]\n", pre);
			printf("SR-FIELD first =[%s]\n", fa);
			printf("SR-FIELD second=[%s]\n", fb);
			return false;
		}
	}
	return true;
}

void runTick() {
	switch (g_stage) {
	case Stage::Fixture: {
		// Start from a known-absent target so the first save is genuinely the "free name" case.
		(void)deluge::io::mkdir(kSaveDir);
		(void)deluge::io::unlink(kSavePath);
		// The save's popups and the load back draw over a root UI, and this harness boots without one.
		deluge::app::change_root(deluge::ui::scenes::root_kind::kArranger);
		(void)SaveRoundtripProbe::openOn(kSaveDir);
		g_stage = Stage::FixtureWait;
		break;
	}
	case Stage::FixtureWait: {
		if (!SaveRoundtripProbe::listingInProgress()) {
			g_stage = Stage::SaveFirst;
		}
		break;
	}
	case Stage::SaveFirst: {
		SaveRoundtripProbe::typeName(kSaveName);
		SaveRoundtripProbe::pressEnter();
		g_wait = Wait{g_report, "the free save finishing", kMaxSaveWaitTicks};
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
		// A free name must NOT prompt.
		if (SaveRoundtripProbe::overwritePromptOpen()) {
			g_report.fail("SEAM free name opened the overwrite prompt");
		}
		std::vector<uint8_t> bytes;
		if (!readWholeFile(kSavePath, bytes)) {
			g_report.fail("SEAM free prompted=0 created=0 -- the save wrote no file at %s", kSavePath);
		}
		else {
			g_crcFirst = crc32(bytes.data(), bytes.size());
			g_bytesFirst = bytes.size();
			g_first = bytes;
			printf("SR-SEAM free prompted=0 created=1 bytes=%zu\n", g_bytesFirst);
		}
		g_stage = Stage::LoadBack;
		break;
	}
	case Stage::LoadBack: {
		currentSong->setSongFullPath(kSavePath);
		songLoader.beginLoad(kSavePath);
		g_stage = Stage::LoadBackWait;
		break;
	}
	case Stage::LoadBackWait: {
		if (!songLoader.isLoadingSong()) {
			g_stage = Stage::Reopen;
		}
		break;
	}
	case Stage::Reopen: {
		// The save browser again, as the user reaches it for a second save; the name is typed on the next tick.
		(void)SaveRoundtripProbe::openOn(kSaveDir);
		g_stage = Stage::SaveSecond;
		break;
	}
	case Stage::SaveSecond: {
		// The SAME name, deliberately: a finished song save writes currentSong->name = enteredText, so saving
		// under a different name would differ for a reason that is not a defect. Overwriting keeps
		// every name-derived field identical, and makes this the occupied-prompt case too.
		SaveRoundtripProbe::typeName(kSaveName);
		SaveRoundtripProbe::pressEnter();
		g_wait = Wait{g_report, "the occupied save answering", kMaxSaveWaitTicks};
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
		if (!SaveRoundtripProbe::overwritePromptOpen()) {
			std::vector<uint8_t> probe;
			printf("SR-DIAG dir=%s entered=%s targetExists=%d\n", SaveRoundtripProbe::dir().c_str(),
			       SaveRoundtripProbe::name().c_str(), readWholeFile(kSavePath, probe) ? 1 : 0);
			g_report.fail("SEAM occupied prompted=0 -- an existing file did not prompt");
			g_stage = Stage::Report; // nothing to confirm; skip the confirmation case
			break;
		}
		printf("SR-SEAM occupied prompted=1\n");
		g_stage = Stage::Confirm;
		break;
	}
	case Stage::Confirm: {
		SaveRoundtripProbe::confirmOverwrite();
		g_wait = Wait{g_report, "the confirmed overwrite finishing", kMaxSaveWaitTicks};
		g_stage = Stage::ConfirmWait;
		break;
	}
	case Stage::ConfirmWait: {
		// Confirming the prompt STARTS the overwrite; it does not perform it.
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
		std::vector<uint8_t> bytes;
		if (!readWholeFile(kSavePath, bytes)) {
			g_report.fail("ROUNDTRIP the confirmed overwrite left no file at %s", kSavePath);
		}
		else {
			g_crcSecond = crc32(bytes.data(), bytes.size());
			printf("SR-ROUNDTRIP first=%08X second=%08X bytes=%zu\n", g_crcFirst, g_crcSecond, bytes.size());
			if (!sameIgnoringPreview(g_first, bytes)) {
				g_report.fail("ROUNDTRIP first=%08X second=%08X -- the round trip changed the song", g_crcFirst,
				              g_crcSecond);
				// Report WHERE they diverge: a field that legitimately varies looks very different
				// from a truncation, and the byte counts here are equal.
				size_t n = g_first.size() < bytes.size() ? g_first.size() : bytes.size();
				for (size_t d = 0; d < n; d++) {
					if (g_first[d] != bytes[d]) {
						char a[41] = {0};
						char b[41] = {0};
						for (size_t k = 0; k < 40 && d + k < n; k++) {
							a[k] = (g_first[d + k] >= 32 && g_first[d + k] < 127) ? (char)g_first[d + k] : '.';
							b[k] = (bytes[d + k] >= 32 && bytes[d + k] < 127) ? (char)bytes[d + k] : '.';
						}
						char pre[81] = {0};
						size_t back = d > 80 ? 80 : d;
						for (size_t k = 0; k < back; k++) {
							uint8_t c = g_first[d - back + k];
							pre[k] = (c >= 32 && c < 127) ? (char)c : '.';
						}
						printf("SR-DIFF context=[%s]\n", pre);
						printf("SR-DIFF at=%zu first=[%s]\n", d, a);
						printf("SR-DIFF at=%zu second=[%s]\n", d, b);
						break;
					}
				}
			}
		}
		if (SaveRoundtripProbe::overwritePromptOpen()) {
			g_report.fail("SEAM confirmed closed=0 -- the overwrite prompt is still up");
		}
		else {
			printf("SR-SEAM confirmed changed=1 closed=1\n");
		}
		g_stage = Stage::Report;
		break;
	}
	case Stage::Report: {
		g_stage = Stage::Done;
		g_report.printResult();
		fflush(stdout);
		g_summaryPrinted = true;
		break;
	}
	case Stage::Done:
		break;
	}
}

} // namespace

extern "C" {

void deluge_scenario_save_roundtrip_begin(void) {
	// Line-buffer stdout: piped into a script it is block-buffered by default, and the harness exits
	// without flushing C stdio, so every SR- line -- which IS this gate's output -- would be lost
	// while the run still reported success. Same reason audio_load_ab_scenario.cpp does it.
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Fixture;
	g_stepDone = false;
	g_summaryPrinted = false;
	g_report.reset();
	g_crcFirst = 0;
	g_crcSecond = 0;
	g_bytesFirst = 0;
}

bool deluge_scenario_save_roundtrip_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_save_roundtrip_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}
	g_stepDone = false;
	runTick();
	// Nothing this tick queued runs anywhere else: the step is done when the tick returns.
	g_stepDone = true;
}

bool deluge_scenario_save_roundtrip_step_done(void) {
	return g_stepDone;
}

int32_t deluge_scenario_save_roundtrip_failures(void) {
	return g_report.failures();
}

} // extern "C"
