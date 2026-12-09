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
/// @brief Host-only C ABI for the path-operations gate.
///
/// ## Two halves, two kinds of evidence
///
/// `PO-SYSEX` is the round trip: a real SysEx request for each covered verb must still produce its
/// `^verb` reply carrying the right `err`. It passes whichever tier does the I/O, which is the point —
/// it is what catches a change that moved the I/O and broke the protocol.
///
/// `PO-TIER` is the browser half's evidence: folder creation begun on the interaction tier, required
/// zero. **`smsysex` has no equivalent**: it never begins a blocking operation after boot, so its tier
/// count reads zero whichever way its I/O runs and `PO-CHANNEL served=` is the whole of its proof.
///
/// ## Replies are captured, not inferred
///
/// A loopback `MIDICable` records what `sendMsg` sent. Asserting the filesystem effect instead would
/// pass for a request path that stopped replying altogether, which is exactly the failure deferring a
/// reply risks.

#include "scenarios/guest_drive.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "scenarios/support/tier_window.h"

#include "libdeluge/file_directory.h"
#include "libdeluge/file_io.h"

#include "base/notify/notice_queue.h"
#include "gui/ui/browser_host.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/song_browsers.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "hid/button.h"
#include "io/file.hpp"
#include "io/midi/midi_device.h"
#include "libdeluge/file_bytes.h"
#include "libdeluge/tier.h"
#include "model/song/song.h"
#include "storage/byte_channel.h"
#include "storage/smsysex.h"
#include "storage/storage_manager.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/save/save_scene.h"
#include "util/string.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

// The headers above reach `third_party/printf/printf.h`, which soft-aliases `printf` to the embedded `printf_`.
// That implementation emits through `putchar_`, which the Rust BSP builds do not define -- this harness
// links the Rust BSP and has no provider, so the alias turns every line this file writes into an
// undefined symbol at link time. Every one of those lines IS the gate's output.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(path_operations);

/// The delete stages' hold on the song save browser, on the guest as SAVE opens it over the view: the browser whose
/// Shift+SAVE opens the delete menu, which the browser host's deleter then performs.
class PathOperationsBrowserProbe {
public:
	/// @name The delete stages
	/// @{
	/// Open the song save browser over the arranger, listing `dir`: a save browser lists the song's own folder, so the
	/// song is pointed at `dir` first.
	static bool openSaveBrowserOn(const char* dir) {
		changeRootUI(&arrangerView);
		currentSong->project.metadata.dir_path = dir;
		const bool opened = deluge::gui::ui::openSongBrowser(deluge::gui::ui::SongBrowser::Save);
		deluge::harness::guestTick();
		return opened;
	}
	/// Tick the guest while the browser's listing runs, and say whether it still is.
	static bool listingInProgress() {
		if (deluge::ui::scenes::save::save_scene().listing_busy()) {
			deluge::harness::guestTick();
		}
		return deluge::ui::scenes::save::save_scene().listing_busy();
	}
	/// The folder the browser lists.
	static std::string currentDir() { return std::string{deluge::ui::scenes::save::save_scene().current_dir()}; }
	/// Whether a file named `name` is in the listing.
	static bool listed(const char* name) {
		auto& browser = deluge::ui::scenes::save::save_scene();
		for (int32_t i = 0; i < browser.entry_count(); ++i) {
			const auto entry = browser.entry_at(i);
			if (entry.has_value() && deluge::string::caselessEquals(entry->name, name)) {
				return true;
			}
		}
		return false;
	}
	/// Turn the browser onto the listed file named `name`, extension included. False when it is not listed or the
	/// browser does not land on it.
	static bool select(const char* name) {
		auto& browser = deluge::ui::scenes::save::save_scene();
		for (int32_t attempt = 0; attempt < 4; ++attempt) {
			int32_t target = -1;
			for (int32_t i = 0; i < browser.entry_count(); ++i) {
				const auto entry = browser.entry_at(i);
				if (entry.has_value() && deluge::string::caselessEquals(entry->name, name)) {
					target = i;
				}
			}
			if (target < 0) {
				return false;
			}
			const int32_t at = deluge::ui::scenes::save::save_scene().file_index();
			if (at == target) {
				return true;
			}
			shellHostUI.selectEncoderAction(
			    static_cast<int8_t>(std::clamp<int32_t>(target - (at < 0 ? -1 : at), -63, 63)));
			deluge::harness::guestTick();
		}
		return false;
	}
	/// The delete menu on the selected file, opened as the save browser's Shift+SAVE arm opens it (that arm has its own
	/// spec, `save_scene_spec`): these stages are about how the deleter ends on the card.
	static bool openDeleteMenu() {
		namespace cm = deluge::ui::scenes::context_menu;
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports = deluge::gui::shell_host::host_ports();
		cm::context_menu_scene().open(ctx);
		(void)shellHostUI.shell().stack().push(
		    deluge::ui::shell::SceneId{cm::kContextMenuSceneKind, std::to_underlying(cm::DescriptorId::DeleteFile)});
		deluge::harness::guestTick();
		return deleteMenuOpen();
	}
	/// Accept the delete menu, as the select button does.
	static void acceptDelete() { deluge::harness::guestSelect(); }
	/// Whether the delete menu is on top.
	static bool deleteMenuOpen() {
		return deluge::harness::guestTop(deluge::ui::scenes::context_menu::kContextMenuSceneKind)
		       && deluge::ui::scenes::context_menu::context_menu_scene().descriptor_id()
		              == deluge::ui::scenes::context_menu::DescriptorId::DeleteFile;
	}
	/// @}
};

namespace {
/// Each leg's browser, from its open to its first folder landed.
deluge::harness::TierWindow g_listingTier;
} // namespace

namespace {

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

/// The meter's count for the entry named @p name, or UINT32_MAX when no entry has that name.
uint32_t tierSyncCount(const char* name) {
	for (uint8_t e = 0; e < deluge_tier_sync_entries(); ++e) {
		if (std::strcmp(deluge_tier_sync_name(e), name) == 0) {
			return deluge_tier_sync_count(e);
		}
	}
	return UINT32_MAX;
}

/// A `MIDICable` that keeps what was sent to it instead of putting it on a wire.
///
/// `sendSysex` is pure virtual, which is what makes this possible at all. The other five pure
/// virtuals get minimal bodies -- except `sendBufferSpace`, whose return value matters: a zero would
/// have the SysEx path decline to send and the gate would read "no reply" for a reply that was never
/// attempted.
class LoopbackCable final : public MIDICable {
public:
	void writeToFlash(uint8_t* /*memory*/) override {}
	char const* getDisplayName() override { return "PO-LOOPBACK"; }
	void sendMessage(deluge::midi::Message /*message*/) override {}

	void sendSysex(const uint8_t* data, int32_t len) override {
		lastReply.assign(reinterpret_cast<const char*>(data), static_cast<size_t>(len));
		// Kept in ARRIVAL order, beside `lastReply`: `sysex_queue_drains` (below) queues several
		// requests before any of them is answered, and the job answering them may now run several in
		// a row -- reactively, not on this gate's own tick -- before the gate looks again. `lastReply`
		// alone would have already been overwritten by the time that happens; the history has not.
		history.push_back(lastReply);
		replies++;
	}

	/// Nonzero deliberately -- see the class doc.
	[[nodiscard]] size_t sendBufferSpace() const override { return 1024; }
	void writeReferenceAttributesToFile(Serializer& /*writer*/) override {}

	std::string lastReply;
	std::vector<std::string> history;
	int32_t replies = 0;
};

LoopbackCable g_cable;

/// The four verbs this gate drives, with the request each sends and the reply tag it must get back.
///
/// Real requests through `smSysex::sysexReceived`, not calls to the handlers underneath: the subject
/// is whether the PROTOCOL still answers, and a gate that reached past the dispatcher would keep
/// testing something else.
struct VerbCase {
	const char* name;
	const char* json;
	const char* replyTag;
	/// Whether the reply's `err` must be zero. **This is what makes the reply's STATUS testable**, not
	/// merely its arrival: a handler that replied before collecting would report success it has not
	/// obtained, which only a case expected to FAIL can distinguish.
	bool expectOk;
};

constexpr VerbCase kVerbs[] = {
    {"delete", R"({"delete":{"path":"PO_TEST/gone.txt"}})", "^delete", true},
    {"mkdir", R"({"mkdir":{"path":"PO_TEST/MADE","date":0,"time":0}})", "^mkdir", true},
    {"rename", R"({"rename":{"from":"PO_TEST/a.txt","to":"PO_TEST/b.txt"}})", "^rename", true},
    {"utime", R"({"utime":{"path":"PO_TEST/MADE","date":0,"time":0}})", "^utime", false},
    // Deliberately doomed: the path is not there. Its reply must carry a NON-zero err, which a reply
    // sent before its operation completed cannot do -- that one reports the success it assumed.
    {"delete-missing", R"({"delete":{"path":"PO_TEST/never-existed.txt"}})", "^delete", false},
};
constexpr int32_t kVerbCount = static_cast<int32_t>(sizeof(kVerbs) / sizeof(kVerbs[0]));

/// How many ticks one verb gets to produce its reply before the gate calls it wedged.
///
/// Comfortably above the handler's own worst case once it is resumable and its channel arm has a
/// stall bound. A cap below that would report a legitimate slow fallback as a wedge.
constexpr int32_t kMaxVerbTicks = 5000;

/// `sysex_queue_drains`: the sequence numbers of three `ping` requests queued back-to-back, before any
/// of them is handled -- as three messages arriving within one midi-routine run would be. `ping` has no
/// path operation, so this isolates the queue drain itself from the resumable-handler machinery the
/// verb stages above already cover. Distinct from the verb stages' 1..5 so a mixed-up reply is obvious.
constexpr uint8_t kQueueSeqs[] = {21, 22, 23};
constexpr int32_t kQueueCount = static_cast<int32_t>(sizeof(kQueueSeqs) / sizeof(kQueueSeqs[0]));

/// How many ticks the three queued pings have to all come back before the gate calls it wedged.
constexpr int32_t kMaxQueueTicks = 5000;

/// The nested path the mkdir_all stage creates. None of its three segments exists at the start, which
/// is what makes it a test of the WALK rather than of one mkdir.
constexpr const char* kNestedPath = "PO_TEST/A/B";

/// How long the nested creation gets to land before the gate calls it missing. Above the seam's own
/// stall bound, so a fallback that does eventually happen is not reported as a failure to happen.
constexpr int32_t kMaxNestedTicks = 900;

/// The delete stages: the folder they list and the file each deletes. `.XML` because the save browser lists nothing
/// else.
constexpr const char* kDeleteDir = "PO_TEST/DELETE";
/// PO-MKFOLDER: the folder CREATE FOLDER asked for, whether the browser deferred input as it asked, and the channel's
/// served count before it.
std::string g_madeFolder;
bool g_madeDeferred = false;
bool g_madeDone = false;
/// PO-LISTING: how long the directory channel holds the save browser's opening listing, and the ticks it waited.
constexpr uint32_t kListingHoldMs = 40;
int32_t g_listingWaits = 0;
int32_t g_madeServedBefore = 0;
constexpr const char* kDeleteA = "DELA.XML";
constexpr const char* kDeleteB = "DELB.XML";
constexpr const char* kDeleteC = "DELC.XML";
constexpr const char* kDeleteAPath = "PO_TEST/DELETE/DELA.XML";
constexpr const char* kDeleteBPath = "PO_TEST/DELETE/DELB.XML";
constexpr const char* kDeleteCPath = "PO_TEST/DELETE/DELC.XML";
constexpr const char* kDeletePaths[] = {kDeleteAPath, kDeleteBPath, kDeleteCPath};

/// How long the byte channel holds PO-DELETE's removal, so the delete is seen pending and input is sent while it is.
/// Measured in this harness's virtual time: a hold of H ms stays pending for about H/2 steps, and holds up to 1600 ms
/// all finished as removals, so 100 ms is about 50 steps pending and a sixteenth of the longest hold that did not
/// stall.
constexpr uint32_t kPendingHoldMs = 100;

/// How long PO-DELETE-STALL's removal is held: far past the stall bound, as startup-failsafe holds its first request.
constexpr uint32_t kStallHoldMs = 30000;

/// How long PO-LISTING-STALL waits for the save browser's opening listing to give up: the directory open's stall bound
/// (`storage::kDirectoryStallUs`, 9 s) is about 4500 steps here, so this is about 1.8 times that.
constexpr int32_t kMaxListStallTicks = 8000;
/// PO-LISTING-MOUNT: the card's mount notices before the listing that finds it unmounted.
uint32_t g_mountNoticesBefore = 0;
/// PO-LISTING-STALL: the card errors shown while the stalled listing ran.
int32_t g_sdCardErrors = 0;

/// How long a delete stage waits for a listing or an answer before calling it wedged.
constexpr int32_t kMaxDeleteTicks = 5000;

/// How long PO-DELETE-STALL waits for the delete to give up. Measured: the channel gave up on a 30 s hold after 1797
/// steps (3.6 s virtual), so this is about 2.8 times that, and 10 s of the run's 60 s virtual budget.
constexpr int32_t kMaxStallTicks = 5000;

enum class Stage : uint8_t {
	Fixture,
	FixtureCheck,
	Verb,
	VerbCheck,
	QueueBurst,
	QueueCheck,
	Nested,
	NestedCheck,
	DeleteOpen,
	DeleteList,
	DeleteListWait,
	DeleteAccept,
	DeleteRefuse,
	DeleteWait,
	DeleteCheck,
	AbsentRemove,
	AbsentRemoveWait,
	AbsentAccept,
	AbsentWait,
	AbsentCheck,
	StallAccept,
	StallWait,
	StallCheck,
	MakeFolder,
	MakeFolderWait,
	MakeFolderBack,
	DeleteClose,
	ListMount,
	ListMountWait,
	ListStall,
	ListStallWait,
	Report,
	Summary,
	Done,
};

Stage g_stage = Stage::Fixture;
bool g_stepDone = false;
bool g_summaryPrinted = false;
ScenarioReport g_report{"PO"};
/// The wait of the stage running; each stage that waits starts its own.
Wait g_wait{g_report, "the verb's reply", kMaxVerbTicks};
int32_t g_verbIndex = 0;
int32_t g_repliesBefore = 0;
int32_t g_nestedCreated = -1;
int32_t g_nestedIdempotent = -1;

/// `sysex_queue_drains` state: how many of `g_cable.replies` predate the burst, how many ticks it has
/// waited, and the sequence number out of each reply as it arrives, in the order they arrived.
int32_t g_queueRepliesBefore = 0;
uint8_t g_queueOrder[kQueueCount] = {0};
int32_t g_queueOrderCount = 0;

/// What a delete stage reads, taken before it starts so each stage sees only its own delete.
struct DeleteCounts {
	int32_t removed;
	int32_t missing;
	int32_t failed;
	int32_t served;
};

DeleteCounts deleteCountsNow() {
	const deluge::gui::ui::FileDeleteTally tally = deluge::gui::ui::fileDeleteTally();
	return {tally.removed, tally.missing, tally.failed, deluge::storage::bytes::channelServedOps()};
}

DeleteCounts deleteCountsSince(const DeleteCounts& before) {
	const DeleteCounts now = deleteCountsNow();
	return {now.removed - before.removed, now.missing - before.missing, now.failed - before.failed,
	        now.served - before.served};
}

DeleteCounts g_deleteBefore{};
bool g_sawPending = false;
bool g_listedWhilePending = false;
/// The song's folder before the delete stages pointed it at theirs; put back when they end.
std::string g_songDirBefore;

/// Pull the `err` attribute out of a captured reply, or -1 if it has none.
///
/// The reply is JSON with an `"err":N` member. Scanned rather than parsed because the scenario needs
/// one number out of it and a deserializer here would be more machinery than the check is worth.
int32_t replyErr(const std::string& reply) {
	const size_t at = reply.find("\"err\"");
	if (at == std::string::npos) {
		return -1;
	}
	const size_t colon = reply.find(':', at);
	if (colon == std::string::npos) {
		return -1;
	}
	return static_cast<int32_t>(strtol(reply.c_str() + colon + 1, nullptr, 10));
}

/// Whether `path` names a directory that is there.
bool directoryExists(const char* path) {
	auto dir = deluge::io::Directory::open(path);
	return dir.has_value();
}

/// Feed one verb's request in as a real SysEx message.
///
/// `data[1]` is the message sequence number the reply is addressed with, and the JSON starts at
/// `data[2]` -- see `smSysex::sysexReceived` and `processFrontSysEx`.
void sendVerb(const VerbCase& verb) {
	uint8_t buffer[512];
	const size_t jsonLen = strlen(verb.json);
	buffer[0] = 0;
	buffer[1] = static_cast<uint8_t>(1 + g_verbIndex); // a distinct sequence number per verb
	memcpy(buffer + 2, verb.json, jsonLen);
	smSysex::sysexReceived(g_cable, buffer, static_cast<int32_t>(jsonLen + 2));
}

/// Feed a `ping` request in as a real SysEx message carrying `seq`, which the reply echoes back
/// unchanged (see `smSysex::startReply`) -- the one piece of evidence `sysex_queue_drains` needs to
/// recover the order replies came back in.
void sendPing(uint8_t seq) {
	uint8_t buffer[16];
	const char* json = R"({"ping":{}})";
	const size_t jsonLen = strlen(json);
	buffer[0] = 0;
	buffer[1] = seq;
	memcpy(buffer + 2, json, jsonLen);
	smSysex::sysexReceived(g_cable, buffer, static_cast<int32_t>(jsonLen + 2));
}

/// Whether `path` names a file that is there. The gate's own check, made with the synchronous API.
bool fileOnCard(const char* path) {
	auto file = deluge::io::File::open(path, DELUGE_FILE_READ);
	if (!file.has_value()) {
		return false;
	}
	(void)file->close();
	return true;
}

/// Hold every byte-channel operation for `ms` before it reaches the card. The knob exists only on the host.
void setChannelHold(uint32_t ms) {
	deluge_file_bytes_set_latency_ms(ms);
}

/// Select `name`, open the real delete menu on it, hold the channel for `holdMs`, and accept the menu. The counts are
/// taken first, and the stage's wait for the delete to end starts. False, with the stage's failure printed, when the
/// menu could not be reached.
/// @param stage The stage's name, without the prefix ("DELETE-ABSENT").
/// @param what What the stage then waits for, as its failure names it.
bool startDelete(const char* stage, const char* name, uint32_t holdMs, const char* what, int32_t waitTicks) {
	g_deleteBefore = deleteCountsNow();
	g_wait = Wait{g_report, what, waitTicks};
	if (!PathOperationsBrowserProbe::select(name)) {
		g_report.fail("%s fixture: %s is not listed", stage, name);
		return false;
	}
	if (!PathOperationsBrowserProbe::openDeleteMenu()) {
		g_report.fail("%s the delete menu did not open on %s", stage, name);
		return false;
	}
	setChannelHold(holdMs);
	PathOperationsBrowserProbe::acceptDelete();
	return true;
}

void runTick() {
	switch (g_stage) {
	case Stage::Fixture: {
		// The delete and rename verbs need something to act on, and the mkdir_all stage needs its
		// nested path absent. Built with the synchronous API deliberately: this is the gate's own
		// setup, not the code under test.
		(void)deluge::io::mkdir("PO_TEST");
		auto seed = deluge::io::File::open("PO_TEST/gone.txt", DELUGE_FILE_WRITE_CREATE);
		if (seed.has_value()) {
			(void)seed->close();
		}
		auto seed2 = deluge::io::File::open("PO_TEST/a.txt", DELUGE_FILE_WRITE_CREATE);
		if (seed2.has_value()) {
			(void)seed2->close();
		}
		(void)deluge::io::unlink("PO_TEST/b.txt");
		(void)deluge::io::unlink(kNestedPath);
		(void)deluge::io::unlink("PO_TEST/A");
		// One file per delete stage.
		(void)deluge::io::mkdir(kDeleteDir);
		for (const char* path : kDeletePaths) {
			auto file = deluge::io::File::open(path, DELUGE_FILE_WRITE_CREATE);
			if (file.has_value()) {
				(void)file->close();
			}
		}
		g_stage = Stage::FixtureCheck;
		break;
	}

	case Stage::FixtureCheck:
		g_stage = Stage::Verb;
		break;

	case Stage::Verb:
		g_repliesBefore = g_cable.replies;
		g_wait = Wait{g_report, "the verb's reply", kMaxVerbTicks};
		sendVerb(kVerbs[g_verbIndex]);
		g_stage = Stage::VerbCheck;
		break;

	case Stage::VerbCheck: {
		// The handler becomes resumable, so one tick is not enough: wait for the reply, bounded so a
		// wedged handler fails the gate rather than hanging it.
		const WaitState reply = g_wait.poll(g_cable.replies != g_repliesBefore);
		if (reply == WaitState::Pending) {
			break;
		}
		const VerbCase& verb = kVerbs[g_verbIndex];
		const bool replied = reply == WaitState::Met;
		const bool tagged = replied && g_cable.lastReply.find(verb.replyTag) != std::string::npos;
		const int32_t err = replied ? replyErr(g_cable.lastReply) : -1;
		const bool okAsExpected = verb.expectOk ? (err == 0) : (err > 0);
		printf("PO-SYSEX verb=%s replied=%d tagged=%d err=%d\n", verb.name, replied ? 1 : 0, tagged ? 1 : 0, err);
		if (replied && !tagged) {
			g_report.fail("SYSEX %s replied without its %s tag", verb.name, verb.replyTag);
		}
		else if (replied && !okAsExpected) {
			// The status the reply CARRIES, not merely that one arrived. A handler that replied before
			// its operation finished reports a status it never obtained, and this is what sees it.
			g_report.fail("SYSEX %s err=%d, expected %s", verb.name, err, verb.expectOk ? "zero" : "non-zero");
		}
		g_verbIndex++;
		g_stage = (g_verbIndex < kVerbCount) ? Stage::Verb : Stage::QueueBurst;
		break;
	}

	case Stage::QueueBurst:
		g_queueRepliesBefore = static_cast<int32_t>(g_cable.history.size());
		g_wait = Wait{g_report, "the three queued pings answered", kMaxQueueTicks};
		g_queueOrderCount = 0;
		// All three queued before this tick's `handleNextSysEx` call has a chance to run again -- the
		// gate for `sysex_queue_drains`: messages that arrive together must still each get answered, in
		// the order they arrived, not just the first. The job may now answer all three reactively,
		// before this scenario's own tick looks again -- see `LoopbackCable::history`.
		for (uint8_t seq : kQueueSeqs) {
			sendPing(seq);
		}
		g_stage = Stage::QueueCheck;
		break;

	case Stage::QueueCheck: {
		const int32_t gained = static_cast<int32_t>(g_cable.history.size()) - g_queueRepliesBefore;
		while (g_queueOrderCount < gained && g_queueOrderCount < kQueueCount) {
			const std::string& reply = g_cable.history[g_queueRepliesBefore + g_queueOrderCount];
			g_queueOrder[g_queueOrderCount] = static_cast<uint8_t>(static_cast<unsigned char>(reply[6]));
			g_queueOrderCount++;
		}
		if (g_wait.poll(g_queueOrderCount >= kQueueCount) == WaitState::Pending) {
			break;
		}
		const bool allReplied = g_queueOrderCount == kQueueCount;
		bool inOrder = allReplied;
		for (int32_t i = 0; allReplied && i < kQueueCount; i++) {
			inOrder = inOrder && (g_queueOrder[i] == kQueueSeqs[i]);
		}
		printf("PO-QUEUE replied=%d order=%d\n", allReplied ? 1 : 0, inOrder ? 1 : 0);
		if (allReplied && !inOrder) {
			g_report.fail("QUEUE replies came back out of order");
		}
		g_stage = Stage::Nested;
		break;
	}

	case Stage::Nested:
		// Through the byte channel, where every caller makes folders after boot. Its three segments are all absent,
		// so this exercises the walk.
		if (!deluge::storage::bytes::submitMkdirAll(kNestedPath)) {
			g_report.fail("NESTED the byte channel refused the folders");
		}
		g_wait = Wait{g_report, "the nested folders created", kMaxNestedTicks};
		g_stage = Stage::NestedCheck;
		break;

	case Stage::NestedCheck: {
		// Wait for it, bounded. After boot the creation lands on a later tick through the channel, so
		// checking one tick later would report "not created" for a folder that does arrive. A channel
		// that accepts and never answers is given up on only after the seam's stall bound, and creates
		// nothing; the wait outlasts that bound, so a dead channel is reported here as well as on
		// PO-CHANNEL, which is the precise signal.
		if (g_wait.poll(directoryExists(kNestedPath)) == WaitState::Pending) {
			break;
		}
		g_nestedCreated = directoryExists(kNestedPath) ? 1 : 0;
		// Called a second time on a path that now exists: "make sure this is there" must be success,
		// not EXISTS. Every caller of this relies on that, since the folders usually already exist.
		(void)deluge::storage::bytes::submitMkdirAll(kNestedPath);
		g_nestedIdempotent = directoryExists(kNestedPath) ? 1 : 0;
		g_stage = Stage::DeleteOpen;
		break;
	}

	case Stage::DeleteOpen:
		g_wait = Wait{g_report, "the delete folder listed", kMaxDeleteTicks};
		g_songDirBefore = currentSong->project.metadata.dir_path;
		g_listingTier.open();
		// The directory channel holds the opening listing's open, so the browser is seen waiting on it while it ticks.
		deluge_file_directory_set_latency_ms(kListingHoldMs);
		if (!PathOperationsBrowserProbe::openSaveBrowserOn(kDeleteDir)) {
			g_report.fail("DELETE fixture: the save browser did not open");
			g_stage = Stage::DeleteClose;
			break;
		}
		g_stage = Stage::DeleteList;
		break;

	case Stage::DeleteList: {
		// The browser lists the song's folder, which DeleteOpen pointed at the delete folder.
		const WaitState listed = g_wait.poll(!PathOperationsBrowserProbe::listingInProgress());
		if (listed == WaitState::Pending) {
			g_listingWaits++;
			break;
		}
		deluge_file_directory_set_latency_ms(0);
		if (listed == WaitState::Expired) {
			g_stage = Stage::DeleteClose;
			break;
		}
		g_wait = Wait{g_report, "the delete folder listed and the byte channel idle", kMaxDeleteTicks};
		g_stage = Stage::DeleteListWait;
		break;
	}

	case Stage::DeleteListWait: {
		// The channel idle too: an operation an earlier stage left in flight would otherwise be collected inside the
		// delete's window and counted as the delete's.
		const WaitState settled =
		    g_wait.poll(!PathOperationsBrowserProbe::listingInProgress() && deluge::storage::bytes::idle());
		if (settled == WaitState::Pending) {
			break;
		}
		if (settled == WaitState::Expired) {
			g_stage = Stage::DeleteClose;
			break;
		}
		g_listingTier.close(); // the save browser's opening listing has landed
		printf("PO-LISTING waits=%d holdMs=%u\n", g_listingWaits, kListingHoldMs);
		if (g_listingWaits == 0) {
			g_report.fail("LISTING the save browser's listing never waited on the directory channel");
		}
		if (!PathOperationsBrowserProbe::listed(kDeleteA) || !PathOperationsBrowserProbe::listed(kDeleteB)
		    || !PathOperationsBrowserProbe::listed(kDeleteC)) {
			g_report.fail("DELETE fixture: the listing of %s lacks a delete file (listing %s)", kDeleteDir,
			              PathOperationsBrowserProbe::currentDir().c_str());
			g_stage = Stage::DeleteClose;
			break;
		}
		g_stage = Stage::DeleteAccept;
		break;
	}

	case Stage::DeleteAccept:
		// PO-DELETE. The channel holds the removal long enough to see it pending, and well short of its stall bound.
		g_stage = startDelete("DELETE", kDeleteA, kPendingHoldMs, "the delete ending", kMaxDeleteTicks)
		              ? Stage::DeleteRefuse
		              : Stage::AbsentRemove;
		break;

	case Stage::DeleteRefuse:
		// A step after the accept, the removal is still held: the delete is pending, and DELA still listed until the
		// card answers.
		g_sawPending = deluge::gui::ui::fileDeletePending();
		g_listedWhilePending = PathOperationsBrowserProbe::listed(kDeleteA);
		g_wait = Wait{g_report, "the delete ending", kMaxDeleteTicks};
		g_stage = Stage::DeleteWait;
		break;

	case Stage::DeleteWait:
		if (g_wait.poll(!deluge::gui::ui::fileDeletePending()) == WaitState::Pending) {
			break;
		}
		setChannelHold(0);
		g_stage = Stage::DeleteCheck;
		break;

	case Stage::DeleteCheck: {
		const DeleteCounts d = deleteCountsSince(g_deleteBefore);
		const bool onCard = fileOnCard(kDeleteAPath);
		const bool listed = PathOperationsBrowserProbe::listed(kDeleteA);
		const bool open = PathOperationsBrowserProbe::deleteMenuOpen();
		printf("PO-DELETE pending=%d listedWhilePending=%d removed=%d missing=%d failed=%d onCard=%d listed=%d open=%d "
		       "served=%d holdMs=%u\n",
		       g_sawPending ? 1 : 0, g_listedWhilePending ? 1 : 0, d.removed, d.missing, d.failed, onCard ? 1 : 0,
		       listed ? 1 : 0, open ? 1 : 0, d.served, kPendingHoldMs);
		if (!g_sawPending) {
			g_report.fail("DELETE the delete was never pending: nothing was handed to the byte channel");
		}
		else if (!g_listedWhilePending) {
			g_report.fail("DELETE the list changed while the delete was pending");
		}
		if (d.removed != 1 || d.missing != 0 || d.failed != 0) {
			g_report.fail("DELETE the delete did not end as removed");
		}
		if (onCard || listed || open) {
			g_report.fail("DELETE after the delete, DELA is still on the card or listed, or the menu is still open");
		}
		if (d.served < 1) {
			g_report.fail("DELETE the byte channel served nothing for the delete");
		}
		g_stage = Stage::AbsentRemove;
		break;
	}

	case Stage::AbsentRemove:
		// PO-DELETE-ABSENT. Remove DELB behind the listing's back, through the channel with no callback, as the MIDI
		// device table removes its file.
		g_wait = Wait{g_report, "the byte channel idle", kMaxDeleteTicks};
		if (!deluge::storage::bytes::submitUnlink(kDeleteBPath)) {
			g_report.fail("DELETE-ABSENT fixture: the byte channel refused DELB's removal");
			g_stage = Stage::StallAccept;
			break;
		}
		g_stage = Stage::AbsentRemoveWait;
		break;

	case Stage::AbsentRemoveWait: {
		const WaitState idle = g_wait.poll(deluge::storage::bytes::idle());
		if (idle == WaitState::Pending) {
			break;
		}
		if (idle == WaitState::Expired) {
			g_stage = Stage::StallAccept;
			break;
		}
		if (fileOnCard(kDeleteBPath)) {
			g_report.fail("DELETE-ABSENT fixture: DELB is still on the card after its removal");
			g_stage = Stage::StallAccept;
			break;
		}
		g_stage = Stage::AbsentAccept;
		break;
	}

	case Stage::AbsentAccept:
		// DELB is still in the listing, which was read before it went: the delete finds nothing to remove.
		g_stage = startDelete("DELETE-ABSENT", kDeleteB, 0, "the delete ending", kMaxDeleteTicks) ? Stage::AbsentWait
		                                                                                          : Stage::StallAccept;
		break;

	case Stage::AbsentWait:
		if (g_wait.poll(!deluge::gui::ui::fileDeletePending()) == WaitState::Pending) {
			break;
		}
		g_stage = Stage::AbsentCheck;
		break;

	case Stage::AbsentCheck: {
		const DeleteCounts d = deleteCountsSince(g_deleteBefore);
		const bool listed = PathOperationsBrowserProbe::listed(kDeleteB);
		const bool open = PathOperationsBrowserProbe::deleteMenuOpen();
		printf("PO-DELETE-ABSENT removed=%d missing=%d failed=%d listed=%d open=%d served=%d\n", d.removed, d.missing,
		       d.failed, listed ? 1 : 0, open ? 1 : 0, d.served);
		if (d.missing != 1 || d.removed != 0 || d.failed != 0) {
			g_report.fail("DELETE-ABSENT a delete of a file already gone did not end as missing");
		}
		if (!listed) {
			g_report.fail("DELETE-ABSENT DELB left the list: a plain file already gone stays listed");
		}
		if (open) {
			g_report.fail("DELETE-ABSENT the menu is still open after the delete ended");
		}
		g_stage = Stage::StallAccept;
		break;
	}

	case Stage::StallAccept:
		// PO-MKFOLDER first, while the channel is free: the stall leg leaves its worker asleep on the held removal.
		if (!g_madeDone) {
			g_madeDone = true;
			g_stage = Stage::MakeFolder;
			break;
		}
		// PO-DELETE-STALL. The channel sits on the removal far past its stall bound.
		g_stage = startDelete("DELETE-STALL", kDeleteC, kStallHoldMs, "the stalled delete giving up", kMaxStallTicks)
		              ? Stage::StallWait
		              : Stage::DeleteClose;
		break;

	case Stage::StallWait:
		if (g_wait.poll(!deluge::gui::ui::fileDeletePending()) == WaitState::Pending) {
			break;
		}
		setChannelHold(0);
		g_stage = Stage::StallCheck;
		break;

	case Stage::StallCheck: {
		const DeleteCounts d = deleteCountsSince(g_deleteBefore);
		const bool pending = deluge::gui::ui::fileDeletePending();
		const bool listed = PathOperationsBrowserProbe::listed(kDeleteC);
		const bool open = PathOperationsBrowserProbe::deleteMenuOpen();
		printf("PO-DELETE-STALL ticks=%d pending=%d removed=%d missing=%d failed=%d listed=%d open=%d holdMs=%u\n",
		       g_wait.ticks(), pending ? 1 : 0, d.removed, d.missing, d.failed, listed ? 1 : 0, open ? 1 : 0,
		       kStallHoldMs);
		if (d.failed != 1 || d.removed != 0 || d.missing != 0) {
			g_report.fail("DELETE-STALL a delete the channel never answered did not end as failed");
		}
		if (!listed) {
			g_report.fail("DELETE-STALL DELC left the list after a delete that failed");
		}
		if (open) {
			g_report.fail("DELETE-STALL the menu is still open after the delete gave up");
		}
		g_stage = Stage::DeleteClose;
		break;
	}

	case Stage::MakeFolder: {
		// PO-MKFOLDER. CREATE FOLDER from the save browser: the folder of the entered name is made through the byte
		// channel while the browser waits with input held, and the browser goes into it once it is made.
		auto& browser = deluge::ui::scenes::save::save_scene();
		g_madeFolder = std::string{browser.current_dir()} + "/" + std::string{browser.entered_text()};
		g_madeServedBefore = deluge::storage::bytes::channelServedOps();
		(void)browser.option_chosen(deluge::ui::scenes::save::SaveOption::CreateFolder);
		g_madeDeferred = browser.defers_input();
		g_wait = Wait{g_report, "the folder made and listed", kMaxDeleteTicks};
		g_stage = Stage::MakeFolderWait;
		break;
	}

	case Stage::MakeFolderWait: {
		auto& browser = deluge::ui::scenes::save::save_scene();
		deluge::harness::guestTick();
		const WaitState done = g_wait.poll(!browser.defers_input() && !browser.listing_busy());
		if (done == WaitState::Pending) {
			break;
		}
		const bool made = directoryExists(g_madeFolder.c_str());
		const bool into = PathOperationsBrowserProbe::currentDir() == g_madeFolder;
		const int32_t served = deluge::storage::bytes::channelServedOps() - g_madeServedBefore;
		printf("PO-MKFOLDER deferred=%d made=%d into=%d served=%d\n", g_madeDeferred ? 1 : 0, made ? 1 : 0,
		       into ? 1 : 0, served);
		if (!g_madeDeferred) {
			g_report.fail("MKFOLDER the browser did not wait for the folder it asked for");
		}
		if (!made || !into) {
			g_report.fail("MKFOLDER %s was not made and gone into (now in %s)", g_madeFolder.c_str(),
			              PathOperationsBrowserProbe::currentDir().c_str());
		}
		if (served <= 0) {
			g_report.fail("MKFOLDER the byte channel served nothing for the folder");
		}
		// Back up to the delete folder for the stall leg.
		if (into) {
			deluge::harness::guestBack();
		}
		g_wait = Wait{g_report, "the delete folder listed again", kMaxDeleteTicks};
		g_stage = Stage::MakeFolderBack;
		break;
	}

	case Stage::MakeFolderBack: {
		const WaitState back = g_wait.poll(!PathOperationsBrowserProbe::listingInProgress()
		                                   && PathOperationsBrowserProbe::currentDir() == kDeleteDir);
		if (back == WaitState::Pending) {
			break;
		}
		g_stage = back == WaitState::Met ? Stage::StallAccept : Stage::DeleteClose;
		break;
	}

	case Stage::DeleteClose:
		// Leave the UI stack as the delete stages found it. A failed stage may have left the menu over the browser.
		deluge::harness::guestClose();
		currentSong->project.metadata.dir_path = g_songDirBefore;
		g_stage = Stage::ListMount;
		break;

	case Stage::ListMount:
		// PO-LISTING-MOUNT. The filesystem unmounted: mounting is real card I/O, so it is the channel's driver's, not
		// the interaction tier's. The listing must land anyway, and the unmounted-to-mounted edge must reach the
		// storage manager exactly once, though nothing in C++ mounted the card.
		g_mountNoticesBefore = StorageManager::cardMountNotices();
		deluge_efatfs_unmount();
		g_songDirBefore = currentSong->project.metadata.dir_path;
		g_wait = Wait{g_report, "the save browser listing the unmounted card", kMaxDeleteTicks};
		if (!PathOperationsBrowserProbe::openSaveBrowserOn(kDeleteDir)) {
			g_report.fail("LISTING-MOUNT the save browser did not open");
			g_stage = Stage::ListStall;
			break;
		}
		g_stage = Stage::ListMountWait;
		break;

	case Stage::ListMountWait: {
		const WaitState listed = g_wait.poll(!PathOperationsBrowserProbe::listingInProgress());
		if (listed == WaitState::Pending) {
			break;
		}
		const bool open = deluge::harness::guestTop(deluge::ui::scenes::save::kSaveSceneKind);
		const int32_t entries = deluge::ui::scenes::save::save_scene().entry_count();
		// One notice, not zero and not two: zero would leave the card mounted with nothing told, two would be the
		// driver's mount and another reader both noticing it.
		const uint32_t notices = StorageManager::cardMountNotices() - g_mountNoticesBefore;
		printf("PO-LISTING-MOUNT open=%d entries=%d notices=%u\n", open ? 1 : 0, static_cast<int>(entries), notices);
		if (!open || entries < 1) {
			g_report.fail("LISTING-MOUNT the save browser did not list %s from an unmounted card", kDeleteDir);
		}
		if (notices != 1) {
			g_report.fail("LISTING-MOUNT the mount edge fired %u times, wanted exactly 1", notices);
		}
		deluge::harness::guestClose();
		g_stage = Stage::ListStall;
		break;
	}

	case Stage::ListStall:
		// PO-LISTING-STALL. The browser opened with the channel holding every open far past the stall bound: the
		// listing that opens it has nothing to fall back to, so it gives up with the card error and the browser closes.
		g_sdCardErrors = 0;
		deluge::base::notify::set_notice_observer([](const deluge::base::notify::Notice& n,
		                                             deluge::base::notify::NoticeTurn turn) {
			if (turn == deluge::base::notify::NoticeTurn::Pushed && n.kind == deluge::base::notify::Notice::Kind::Error
			    && n.error_code == static_cast<int16_t>(Error::SD_CARD)) {
				++g_sdCardErrors;
			}
		});
		deluge_file_directory_set_latency_ms(kStallHoldMs);
		g_wait = Wait{g_report, "the stalled listing giving up", kMaxListStallTicks};
		if (!PathOperationsBrowserProbe::openSaveBrowserOn(kDeleteDir)) {
			g_report.fail("LISTING-STALL the save browser did not open");
			g_stage = Stage::ListStallWait;
			break;
		}
		g_stage = Stage::ListStallWait;
		break;

	case Stage::ListStallWait: {
		const WaitState ended = g_wait.poll(!PathOperationsBrowserProbe::listingInProgress());
		if (ended == WaitState::Pending) {
			break;
		}
		deluge_file_directory_set_latency_ms(0);
		deluge::base::notify::set_notice_observer(nullptr);
		const bool closed = !deluge::harness::guestTop(deluge::ui::scenes::save::kSaveSceneKind);
		printf("PO-LISTING-STALL errors=%d closed=%d ticks=%d\n", g_sdCardErrors, closed ? 1 : 0, g_wait.ticks());
		if (g_sdCardErrors != 1 || !closed) {
			g_report.fail("LISTING-STALL a listing the channel never answered must show one card error and close the "
			              "browser (errors=%d closed=%d)",
			              g_sdCardErrors, closed ? 1 : 0);
		}
		deluge::harness::guestClose();
		currentSong->project.metadata.dir_path = g_songDirBefore;
		g_stage = Stage::Report;
		break;
	}

	case Stage::Report: {
		printf("PO-MKDIRALL created=%d idempotent=%d\n", g_nestedCreated, g_nestedIdempotent);
		if (g_nestedCreated != 1) {
			g_report.fail("MKDIRALL the nested path was not created");
		}
		if (g_nestedIdempotent != 1) {
			g_report.fail("MKDIRALL a second creation of an existing path did not succeed");
		}

		// Reported, never asserted here: a build without the channel honestly answers zero, and failing
		// on it would fail that build for doing exactly what it is supposed to do.
		// `tests/integration/checks/path_operations.py` is what requires this to be non-zero.
		printf("PO-CHANNEL served=%d\n", deluge::storage::bytes::channelServedOps());

		const int32_t violations = deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Browser);
		printf("PO-TIER violations=%d\n", violations);
		if (violations != 0) {
			// Browser folder creation and deletion run off the interaction tier; a non-zero count is a
			// regression.
			g_report.fail("TIER a browser folder creation or delete ran on the interaction tier");
		}

		const int32_t illegal = deluge::storage::bytes::illegalInline();
		printf("PO-ILLEGAL illegal=%d\n", illegal);
		if (illegal != 0) {
			g_report.fail("ILLEGAL a folder creation or delete was refused for want of a legal place to run");
		}

		// The synchronous-call meter's positive control: one deliberate synchronous open, after boot, on the
		// interaction tier (this scenario's own tick). Whether the file exists does not matter -- the open is counted
		// on entry. Reported, not failed here: tests/integration/checks/path_operations.py requires n=1.
		const uint32_t before = tierSyncCount("file_open");
		(void)deluge::io::File::open("PO_TEST/TIER_SYNC_PROBE.TXT", DELUGE_FILE_READ);
		printf("TIER-SYNC-PROBE n=%u\n", static_cast<unsigned>(tierSyncCount("file_open") - before));
		g_stage = Stage::Summary;
		break;
	}

	case Stage::Summary:
		// PO-LISTING-TIER: the save browser, from its open to its first folder landed, made no card call on the
		// interaction tier.
		if (g_listingTier.report("PO-LISTING") != 0) {
			g_report.fail(
			    "LISTING-TIER the save browser's listing made synchronous card calls on the interaction tier");
		}
		g_report.printResult();
		// Piped into a script stdout is block-buffered and the harness exits without flushing C
		// stdio, so without this the entire gate output vanishes while the run reports success.
		fflush(stdout);
		g_summaryPrinted = true;
		g_stage = Stage::Done;
		break;

	case Stage::Done:
		break;
	}
}

} // namespace

extern "C" {

void deluge_scenario_path_operations_begin(void) {
	// Line-buffer stdout: piped into a script it is block-buffered by default. See the flush above.
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Fixture;
	g_stepDone = false;
	g_summaryPrinted = false;
	g_report.reset();
	g_verbIndex = 0;
	g_repliesBefore = 0;
	g_nestedCreated = -1;
	g_nestedIdempotent = -1;
	g_deleteBefore = {};
	g_sawPending = false;
	g_listedWhilePending = false;
	g_cable.replies = 0;
	g_cable.lastReply.clear();
}

bool deluge_scenario_path_operations_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_path_operations_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}
	g_stepDone = false;
	// No direct call to smSysex::handleNextSysEx() here, deliberately: this harness's `app_loop` task
	// (src/platform/device/src/app_loop.rs) already drives the real job, and `sysex_queue_drains` (below)
	// exists to prove THAT path -- a message queued via sysexReceived must make the job ask for its
	// own run, or nothing would ever process it. A direct call here would make every request below
	// pass even with that self-request deleted, which is exactly the regression this gate exists to
	// catch.
	runTick();
	// Nothing this tick queued runs anywhere else: the step is done when the tick returns.
	g_stepDone = true;
}

bool deluge_scenario_path_operations_step_done(void) {
	return g_stepDone;
}

int32_t deluge_scenario_path_operations_failures(void) {
	return g_report.failures();
}

} // extern "C"
