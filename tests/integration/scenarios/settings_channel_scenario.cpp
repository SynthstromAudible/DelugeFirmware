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
/// @brief Host-only C ABI for the settings-channel gate: write a settings file through the REAL
///        consumer entry point, read it back, and require the value to survive -- while counting
///        every settings operation that began on the interaction tier.
///
/// ## Two halves
///
/// The round trip is the SAFETY half: it catches a change that moved the I/O and broke the settings
/// on the way. `SC-TIER` is the EVIDENCE half: it must be zero, and it is the only check that shows
/// where the I/O ran.
///
/// A round trip alone is not enough: it passes the same whichever tier did the I/O, so a gate with
/// only a round trip would report success with every settings operation still running on the
/// interaction tier.
///
/// ## Why the count and not a dispatch counter
///
/// A counter incremented at the point of dispatch proves that dispatch was reached, not that the
/// work moved. This one is incremented inside the consumer's own I/O path, from
/// `deluge::storage::bytes::noteIoTier()`, and it reads the tier it is actually standing
/// on -- so it cannot report success for an operation that dispatched and then ran inline anyway.
///
/// ## Stepped, not one blocking call
///
/// After boot settings operations are channel-backed, so the work is only ENQUEUED when the entry
/// point runs. A same-tick read would prove nothing, so each stage has
/// a `*Check` successor a tick later.

#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"

#include "gui/ui/shell_host/performance_layouts.h"
#include "io/file.hpp"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_settings_app.h"
#include "io/midi/midi_settings_files.h"
#include "io/stall_bound.h"
#include "libdeluge/file_bytes.h"
#include "libdeluge/file_io.h"
#include "model/settings/runtime_feature_settings.h"
#include "project/midi_settings_codec.h"
#include "project/midi_settings_store.h"
#include "runtime/app_loop.h"
#include "serialization/parse_json.h"
#include "storage/byte_channel.h"
#include "ui/scenes/bind/ports/performance_layouts.h"
#include "ui/scenes/performance/performance_state.h"

#include "plugin/types/param.h"
#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "serialization/schema/extras.h"
#include "ui/scenes/bind/ports/performance_layouts.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// The GUI headers above reach `third_party/printf/printf.h`, which soft-aliases `printf` to the embedded
// `printf_`. That implementation emits through `putchar_`, which the Rust BSP builds do not define -- this
// harness links the Rust BSP and has no provider, so the alias turns every line this file writes
// into an undefined symbol at link time. Every one of those lines IS the gate's output.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(settings_channel);

/// The gate's view into state the settings consumers keep private, befriended by each consumer it reaches. Every
/// check still drives the consumer's real entry point; the probe only arranges and observes.
struct SettingsChannelProbe {
	static void addUnknownSetting(std::string name, uint32_t value) {
		runtimeFeatureSettings.unknownSettings.push_back(UnknownSetting{.name = std::move(name), .value = value});
	}
	static size_t unknownSettingCount() { return runtimeFeatureSettings.unknownSettings.size(); }
	/// How many kept unknown settings, from index @p from on, have this name and value.
	static size_t unknownSettingsNamed(size_t from, std::string_view name, uint32_t value) {
		size_t n = 0;
		const auto& unknown = runtimeFeatureSettings.unknownSettings;
		for (size_t i = from; i < unknown.size(); i++) {
			n += static_cast<size_t>(unknown[i].name == name && unknown[i].value == value);
		}
		return n;
	}
	static void truncateUnknownSettings(size_t count) { runtimeFeatureSettings.unknownSettings.resize(count); }
	/// Everything a factory reset throws away, so the scenario can put it back for the gates that read the card image
	/// after it.
	struct Saved {
		decltype(runtimeFeatureSettings.values) values;
		std::string startupSong;
		decltype(runtimeFeatureSettings.unknownSettings) unknown;
	};
	static Saved save() {
		return {runtimeFeatureSettings.values, runtimeFeatureSettings.startupSong,
		        runtimeFeatureSettings.unknownSettings};
	}
	static void restore(const Saved& saved) {
		runtimeFeatureSettings.values = saved.values;
		runtimeFeatureSettings.startupSong = saved.startupSong;
		runtimeFeatureSettings.unknownSettings = saved.unknown;
	}
	/// The performance view's layout file, through the host's port the view's scene reads it through: forgotten, so
	/// the next request reads the card again; requested, as the scene's first visit asks; and whether it was read.
	static void forgetPerformanceDefaults() { deluge::gui::shell_host::forgetPerformanceLayoutRead(); }
	static void readPerformanceDefaults() { deluge::gui::shell_host::performance_layouts().request_read(); }
	static bool performanceDefaultsLoaded() {
		deluge::ui::scenes::bind::PerformanceLayout layout{};
		return deluge::gui::shell_host::performance_layouts().poll(layout)
		       == deluge::ui::scenes::bind::LayoutRead::Ready;
	}
	/// The performance view's save: the default layout, through the same port.
	static void savePerformanceDefaults() {
		deluge::ui::scenes::bind::PerformanceLayout layout{};
		const auto columns = deluge::ui::scenes::performance::default_layout();
		for (size_t x = 0; x < columns.size(); x++) {
			layout.columns[x].param = columns[x].param;
			layout.columns[x].row_values = columns[x].row_values;
		}
		(void)deluge::gui::shell_host::performance_layouts().write(layout);
	}
};

namespace {

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

/// The setting the round trip carries. `RuntimeFeatureSettingType` values are plain integers in the
/// file, so any of them proves the path; this one is chosen because it is a simple toggle with no
/// side effects on anything else in the scenario.
constexpr RuntimeFeatureSettingType kProbeSetting = RuntimeFeatureSettingType::AlternativePlaybackStartBehaviour;

/// A value the file cannot already hold by accident.
///
/// Nonzero on purpose: 0 is the default for every toggle, so a round trip that asserted 0 would pass
/// against a file that was never written at all.
constexpr uint32_t kProbeValue = 1;

/// The burst's three values. The first must differ from the third: a seam that let the in-flight write be
/// replaced would lose the second and third and leave the first on the card, and only differing values show it.
constexpr uint32_t kBurstFirst = 2;
constexpr uint32_t kBurstSecond = 4;
constexpr uint32_t kBurstThird = 3;
/// What the order stage writes.
constexpr uint32_t kOrderValue = 5;
/// What the burst's read-back scrubs the in-memory value to first, so a read that did nothing cannot pass.
constexpr uint32_t kScrubValue = 99;
/// A bound on every idle wait, so a channel that never settles ends the run with a report.
constexpr int32_t kMaxWaitTicks = 20000;
/// Unknown settings the oversize stage adds. Each serialises to roughly 55 bytes, so 600 is far past the channel's
/// 8 KiB bound; real settings files measure 66 to 1,957 bytes.
constexpr int32_t kOversizeEntries = 600;

/// The busy stage's hold: a copy of this many chunks, each waiting this long, keeps the channel busy with work that
/// progresses for kBusyChunks * kBusyChunkLatencyMs virtual milliseconds (5 s), so a write queued behind it is held
/// past the channel stall bound (`deluge::io::kChannelStallUs`) -- which the check measures rather than assumes.
constexpr uint32_t kBusyChunks = 100;
constexpr uint32_t kBusyChunkLatencyMs = 50;
/// The value the write held behind the copy carries. Differs from every value the earlier stages leave.
constexpr uint32_t kBusyValue = 6;
constexpr const char* kBusySource = "SCBUSY.BIN";
constexpr const char* kBusyCopy = "SCBUSYCP.BIN";
/// SC-ORPHAN: a file whose removal is requested on the byte channel and never collected, so its answer -- protected,
/// since a rerun removal would misreport -- is orphaned and refuses the settings write until it ages out.
constexpr const char* kOrphanPath = "SCORPHAN.BIN";
constexpr uint32_t kOrphanValue = 7;

/// What every settings document must begin with. Spelled out here rather than taken from the code under test, so
/// a change that altered the constant and the check together could not pass.
constexpr const char* kXmlHead = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";

/// What every JSON settings document begins with: its `deluge` header, spelled out for the same reason.
constexpr const char* kJsonHead = "{\n\t\"deluge\": {";

/// The MIDI device file the head stage makes worth writing, and the unlink stage makes not.
constexpr const char* kDinFile = "SETTINGS/MIDI/Devices/DIN.json";

/// Every settings file the channel writes, one per consumer, with the head it begins with.
struct SettingsFile {
	const char* path;
	const char* head;
};
constexpr SettingsFile kSettingsFiles[] = {
    {"SETTINGS/CommunityFeatures.XML", kXmlHead},
    {"SETTINGS/MIDI/Follow.json", kJsonHead},
    {"SETTINGS/PerformanceView.XML", kXmlHead},
    {kDinFile, kJsonHead},
};

/// Every stage has a `*Check` successor that runs one tick later.
///
/// Not decoration. A settings operation is only ENQUEUED when the consumer's entry point runs -- it
/// executes on a later worker poll -- so reading the result in the same tick reads the state from
/// before the operation and reports success for an operation that has not happened. The same shape
/// the save round-trip and the browser gates use, and for the same reason.
enum class Stage : uint8_t {
	Write,
	WriteCheck,
	Read,
	ReadCheck,
	BurstFirst,
	BurstWait,
	BurstReadWait,
	BurstCheck,
	OrderSubmit,
	OrderWait,
	OrderCheck,
	HeadWrite,
	HeadWait,
	HeadCheck,
	MidiRead,
	MidiReadWait,
	MidiReadCheck,
	MidiLargeSave,
	MidiLargeSaveWait,
	MidiLargeLoad,
	MidiLargeLoadWait,
	MidiLargeCheck,
	MidiSwapSave,
	MidiSwapWait,
	MidiSwapCheck,
	MidiLoadSavePrep,
	MidiLoadSavePrepWait,
	MidiLoadSave,
	MidiLoadSaveWait,
	MidiLoadSaveCheck,
	UnlinkWrite,
	UnlinkWait,
	UnlinkCheck,
	PerfRead,
	PerfWait,
	PerfCheck,
	OversizeWrite,
	OversizeWait,
	OversizeCheck,
	BusyStart,
	BusyWait,
	BusyReadWait,
	BusyCheck,
	OrphanStart,
	OrphanWait,
	OrphanReadWait,
	OrphanCheck,
	ResetStart,
	ResetWait,
	ResetWrite,
	ResetWriteWait,
	ResetCheck,
	Fallback,
	Restore,
	RestoreWait,
	Tier,
	Summary,
	Done,
};

Stage g_stage = Stage::Write;
bool g_stepDone = false;
bool g_summaryPrinted = false;
ScenarioReport g_report{"SC"};
/// The seam wait of the stage running; `waitIdleThen` starts a fresh one for each stage that waits.
Wait g_wait{g_report, "the settings seam going idle", kMaxWaitTicks};
bool g_waitFresh = true;
/// The stage that started `g_wait`.
Stage g_waitStage = Stage::Write;
uint32_t g_wrote = 0;
uint32_t g_read = 0;
uint32_t g_original = 0;
int32_t g_servedBefore = 0;
int32_t g_illegalBefore = 0;
int32_t g_burstServed = 0;
int32_t g_burstIllegal = 0;
int32_t g_orderIllegal = 0;
int32_t g_orderServed = 0;
/// What the oversize stage found before it wrote: whether the community-features file was there, and its bytes.
bool g_oversizeHadFile = false;
std::vector<uint8_t> g_oversizeBefore;
size_t g_unknownBefore = 0;
/// The unknown-setting count before the round trip added its stale key.
size_t g_roundTripUnknownBase = 0;
int32_t g_tierBefore = 0;
/// What the reset stage's factory reset discards, kept for the restore.
std::optional<SettingsChannelProbe::Saved> g_beforeReset;
size_t g_unknownAfterReset = 0;
/// The seam's refused-tick count when the busy stage submitted its write.
int32_t g_refusedBefore = 0;
/// How many ticks the busy stage's write was refused, taken once the seam went idle.
int32_t g_busyRefused = 0;
/// When the busy stage submitted its write, and how long, in virtual time, it took to land.
uint64_t g_busyStartUs = 0;
uint64_t g_busyHeldUs = 0;
int32_t g_orphanRefused = 0;
uint64_t g_orphanStartUs = 0;
uint64_t g_orphanHeldUs = 0;
/// The DIN ports' clock setting as the scenario found it. The head stage changes it to make the MIDI device table
/// worth writing; the restore puts it back.
bool g_originalSendClock = true;
/// Whether the MIDI round trip's load began (false: a load or save was still running).
bool g_midiLoadBegan = false;

/// The mappings file the large round trip writes: more bindings than the channel's copying bound holds as text.
constexpr const char* kLargeMap = "Large";
constexpr const char* kLargeMapFile = "SETTINGS/MIDI/Mappings/Large.json";
constexpr int32_t kLargeBindings = 240;

/// The MIDI swap stage's reading of Follow.json before its save, and whether the load asked across the swap began.
int32_t g_swapKitRootBefore = -1;
bool g_swapLoadBegan = false;

/// The large map's bindings: a note command each, on every channel and note in turn.
std::vector<deluge::project::MidiBinding> largeBindings() {
	std::vector<deluge::project::MidiBinding> bindings;
	for (int32_t i = 0; i < kLargeBindings; i++) {
		bindings.push_back(deluge::project::MidiBinding{
		    .control = deluge::project::MidiControl{.type = deluge::project::MidiControlType::Note,
		                                            .channel = static_cast<uint8_t>(i / 128),
		                                            .number = static_cast<uint8_t>(i % 128),
		                                            .extras = {}},
		    .target = deluge::project::CommandBindingTarget{.command = deluge::project::GlobalCommand::PLAY},
		    .extras = {}});
	}
	return bindings;
}

/// 1 present, 0 genuinely absent, -1 could not tell.
int32_t presence(const char* path) {
	auto opened = deluge::io::File::open(path, DELUGE_FILE_READ);
	if (opened.has_value()) {
		(void)opened->close();
		return 1;
	}
	return opened.error() == deluge::io::Status::NOT_FOUND ? 0 : -1;
}

/// Read `path` whole, synchronously. The scenario is the observer, not the subject, so it may block.
bool readWholeFile(const char* path, std::vector<uint8_t>& out) {
	out.clear();
	auto opened = deluge::io::File::open(path, DELUGE_FILE_READ);
	if (!opened.has_value()) {
		return false;
	}
	auto size = opened->size();
	if (!size.has_value()) {
		(void)opened->close();
		return false;
	}
	out.resize(*size);
	if (!out.empty()) {
		auto got = opened->read(std::span<std::byte>(reinterpret_cast<std::byte*>(out.data()), out.size()));
		if (!got.has_value() || got->size() != out.size()) {
			(void)opened->close();
			return false;
		}
	}
	(void)opened->close();
	return true;
}

/// The kit root note `SETTINGS/MIDI/Follow.json` on the card holds; -1 when it does not read.
int32_t kitRootOnCard() {
	std::vector<uint8_t> text;
	if (!readWholeFile(std::string{deluge::midi::settings::kFollowPath}.c_str(), text)) {
		return -1;
	}
	const auto root =
	    deluge::serialization::parse_json(std::string_view{reinterpret_cast<const char*>(text.data()), text.size()});
	if (!root.has_value()) {
		return -1;
	}
	const auto follow = deluge::project::decode_midi_follow(*root);
	return follow.has_value() ? follow->value.kit_root_note : -1;
}

/// Advance to `next` once the seam is idle; the wait reports it and the scenario moves to `onTimeout` if it never is.
/// @param what Names the wait, stage first ("BUSY the settings seam going idle"); a literal that outlives the wait.
void waitIdleThen(const char* what, Stage next, Stage onTimeout) {
	// A stage that moved on by its own idle check never finished its wait, so freshness is also the stage owning it.
	if (g_waitFresh || g_waitStage != g_stage) {
		g_wait = Wait{g_report, what, kMaxWaitTicks};
		g_waitFresh = false;
		g_waitStage = g_stage;
	}
	switch (g_wait.poll(deluge::storage::bytes::idle())) {
	case WaitState::Pending:
		return;
	case WaitState::Met:
		g_stage = next;
		break;
	case WaitState::Expired:
		g_stage = onTimeout;
		break;
	}
	g_waitFresh = true;
}

void runTick() {
	switch (g_stage) {
	case Stage::Write:
		// Through the REAL consumer entry point, never the layer underneath it: this gate's whole
		// subject is which tier that entry point does its I/O on, so a gate that reached past it
		// would test a path the product never takes.
		g_wrote = kProbeValue;
		runtimeFeatureSettings.set(kProbeSetting, g_wrote);
		// A key no setting has any more (a card that still says `legacyMenu=1`) rides the same round trip: it is
		// kept as an unknown setting, written back, and read back as one.
		g_roundTripUnknownBase = SettingsChannelProbe::unknownSettingCount();
		SettingsChannelProbe::addUnknownSetting("legacyMenu", 1);
		runtimeFeatureSettings.writeSettingsToFile();
		g_stage = Stage::WriteCheck;
		break;

	case Stage::WriteCheck:
		// Nothing to assert here yet -- the write's own outcome is what the read proves. This stage waits for
		// the write to COMPLETE, not for a tick to pass: the entry point only queues it, and how many ticks it
		// takes depends on everything else the harness runs. Spending exactly one tick passed only while
		// something else happened to slow the step down, and read the scrub below once nothing did.
		waitIdleThen("ROUNDTRIP the settings seam going idle", Stage::Read, Stage::Restore);
		break;

	case Stage::Read:
		// Scrub the in-memory value first. Without this the read could do nothing at all and the
		// comparison below would still pass -- a round trip that compares a file against itself
		// passes vacuously.
		runtimeFeatureSettings.set(kProbeSetting, kProbeValue + 1);
		SettingsChannelProbe::truncateUnknownSettings(g_roundTripUnknownBase);
		runtimeFeatureSettings.readSettingsFromFile();
		g_stage = Stage::ReadCheck;
		break;

	case Stage::ReadCheck:
		// Likewise the read: a value taken before its parse lands is the scrub above, not the file.
		if (!deluge::storage::bytes::idle()) {
			waitIdleThen("ROUNDTRIP the settings seam going idle", Stage::ReadCheck, Stage::Restore);
			break;
		}
		g_read = runtimeFeatureSettings.get(kProbeSetting);
		printf("SC-ROUNDTRIP subsystem=runtime_features wrote=%u read=%u\n", g_wrote, g_read);
		if (g_read != g_wrote) {
			g_report.fail("ROUNDTRIP the value did not survive the write/read pair");
		}
		{
			const size_t kept = SettingsChannelProbe::unknownSettingsNamed(g_roundTripUnknownBase, "legacyMenu", 1);
			printf("SC-UNKNOWN name=legacyMenu kept=%zu\n", kept);
			if (kept != 1) {
				g_report.fail("UNKNOWN a setting no longer known did not survive the write/read pair once");
			}
			SettingsChannelProbe::truncateUnknownSettings(g_roundTripUnknownBase);
		}
		g_stage = Stage::BurstFirst;
		break;

	case Stage::BurstFirst:
		// Start from an empty seam, so the burst's served count is the burst's alone.
		if (!deluge::storage::bytes::idle()) {
			waitIdleThen("BURST the settings seam going idle", Stage::BurstFirst, Stage::Restore);
			break;
		}
		g_servedBefore = deluge::storage::bytes::channelServedOps();
		g_illegalBefore = deluge::storage::bytes::illegalInline();
		runtimeFeatureSettings.set(kProbeSetting, kBurstFirst);
		runtimeFeatureSettings.writeSettingsToFile();
		// Drive the seam once, HERE, so the first write is in flight before the other two are submitted. Not a
		// tick later: this scenario's tick is not the seam's only pump -- the app's own "settings io" task calls
		// serviceRoutine() too -- so by the next tick the first write may already have finished. One call starts a
		// request and returns without collecting it, and nothing else can run inside this stage.
		deluge::storage::bytes::serviceRoutine();
		// The second waits and the third replaces it: two card writes, not three -- and not one, which is what
		// replacing the in-flight write would give.
		runtimeFeatureSettings.set(kProbeSetting, kBurstSecond);
		runtimeFeatureSettings.writeSettingsToFile();
		runtimeFeatureSettings.set(kProbeSetting, kBurstThird);
		runtimeFeatureSettings.writeSettingsToFile();
		g_stage = Stage::BurstWait;
		break;

	case Stage::BurstWait:
		if (!deluge::storage::bytes::idle()) {
			waitIdleThen("BURST the settings seam going idle", Stage::BurstWait, Stage::Restore);
			break;
		}
		g_burstServed = deluge::storage::bytes::channelServedOps() - g_servedBefore;
		g_burstIllegal = deluge::storage::bytes::illegalInline() - g_illegalBefore;
		runtimeFeatureSettings.set(kProbeSetting, kScrubValue);
		runtimeFeatureSettings.readSettingsFromFile();
		g_stage = Stage::BurstReadWait;
		break;

	case Stage::BurstReadWait:
		waitIdleThen("BURST the settings seam going idle", Stage::BurstCheck, Stage::Restore);
		break;

	case Stage::BurstCheck: {
		const uint32_t value = runtimeFeatureSettings.get(kProbeSetting);
		printf("SC-BURST value=%u served=%d illegal=%d\n", value, g_burstServed, g_burstIllegal);
		if (value != kBurstThird) {
			g_report.fail("BURST the last write of the burst did not land (read %u, wanted %u)", value, kBurstThird);
		}
		// Exactly two card writes, all through the channel.
		if (g_burstServed != 2) {
			g_report.fail("BURST the channel carried %d writes for a burst that should collapse to 2", g_burstServed);
		}
		g_stage = Stage::OrderSubmit;
		break;
	}

	case Stage::OrderSubmit:
		// Write then read in ONE tick, so the read is submitted while the write is still waiting. No scrub of
		// the in-memory value in between.
		// A read that started ahead of the write would load the file's previous value over this one, which
		// is what the check below catches; the served count is what shows the read ran at all.
		g_illegalBefore = deluge::storage::bytes::illegalInline();
		g_servedBefore = deluge::storage::bytes::channelServedOps();
		runtimeFeatureSettings.set(kProbeSetting, kOrderValue);
		runtimeFeatureSettings.writeSettingsToFile();
		runtimeFeatureSettings.readSettingsFromFile();
		g_stage = Stage::OrderWait;
		break;

	case Stage::OrderWait:
		waitIdleThen("ORDER the settings seam going idle", Stage::OrderCheck, Stage::Restore);
		break;

	case Stage::OrderCheck: {
		const uint32_t value = runtimeFeatureSettings.get(kProbeSetting);
		g_orderIllegal = deluge::storage::bytes::illegalInline() - g_illegalBefore;
		g_orderServed = deluge::storage::bytes::channelServedOps() - g_servedBefore;
		printf("SC-ORDER value=%u served=%d\n", value, g_orderServed);
		if (value != kOrderValue) {
			g_report.fail("ORDER a read queued behind a write did not see it (read %u, wanted %u)", value, kOrderValue);
		}
		if (g_orderServed != 2) {
			g_report.fail("ORDER the channel carried %d operations for one write and one read", g_orderServed);
		}
		g_stage = Stage::HeadWrite;
		break;
	}

	case Stage::HeadWrite:
		// Every settings file the channel carries, each through its consumer's real entry point. The MIDI settings
		// write a device's file only when it differs from the device's factory settings, so give DIN one thing: not
		// sending clock; and Follow.json only when it changed, so mark it changed.
		runtimeFeatureSettings.writeSettingsToFile();
		SettingsChannelProbe::savePerformanceDefaults();
		MIDIDeviceManager::dinMIDIPorts.settings().send_clock = false;
		deluge::midi::settings::store().follow_dirty = true;
		deluge::midi::settings::save();
		g_stage = Stage::HeadWait;
		break;

	case Stage::HeadWait:
		waitIdleThen("HEAD the settings seam going idle", Stage::HeadCheck, Stage::Restore);
		break;

	case Stage::HeadCheck: {
		int32_t missing = 0;
		for (const auto [path, want] : kSettingsFiles) {
			const size_t headLen = std::strlen(want);
			std::vector<uint8_t> bytes;
			const bool read = readWholeFile(path, bytes);
			const bool head = read && bytes.size() >= headLen && std::memcmp(bytes.data(), want, headLen) == 0;
			printf("SC-HEAD file=%s read=%d head=%d\n", path, (int)read, (int)head);
			if (!head) {
				missing++;
			}
			// These documents go through the channel's copying read and write, so each must fit it. (The MIDI settings
			// are read and written whole, at any size: MIDI-LARGE below; these small ones fit all the same.)
			const size_t bound = DELUGE_FILE_BYTES_MAX_BYTES;
			printf("SC-FITS file=%s bytes=%zu bound=%zu\n", path, bytes.size(), bound);
			if (!read || bytes.size() > bound) {
				g_report.fail("FITS %s does not fit the channel", path);
			}
		}
		if (missing != 0) {
			g_report.fail("HEAD %d settings file(s) do not begin with their format's head", missing);
		}
		g_stage = Stage::MidiRead;
		break;
	}

	case Stage::MidiRead:
		// The MIDI settings' round trip: scrub what the head stage wrote to DIN's file, then read the card back as a
		// reinserted card is. Without the scrub the read could do nothing and the check below would still pass.
		MIDIDeviceManager::dinMIDIPorts.settings().send_clock = true;
		g_midiLoadBegan = deluge::midi::settings::load(nullptr);
		g_stage = Stage::MidiReadWait;
		break;

	case Stage::MidiReadWait:
		waitIdleThen("MIDI-ROUNDTRIP the settings seam going idle", Stage::MidiReadCheck, Stage::Restore);
		break;

	case Stage::MidiReadCheck: {
		const bool sendClock = MIDIDeviceManager::dinMIDIPorts.settings().send_clock;
		printf("SC-ROUNDTRIP subsystem=midi_settings began=%d din_send_clock=%d\n", (int)g_midiLoadBegan,
		       (int)sendClock);
		if (!g_midiLoadBegan || sendClock) {
			g_report.fail("MIDI-ROUNDTRIP DIN's device file did not survive the write/read pair");
		}
		g_stage = Stage::MidiLargeSave;
		break;
	}

	case Stage::MidiLargeSave: {
		// A mappings file larger than the channel's copying bound: a map a user learns into, or the converter writes
		// for an old card, must reach the card and come back whole.
		deluge::project::MidiSettings& store = deluge::midi::settings::store();
		store.follow.mappings.insert(store.follow.mappings.begin(), kLargeMap);
		store.follow_dirty = true;
		store.library.push_back(deluge::project::MappingsFile{
		    .name = kLargeMap, .mappings = {.bindings = largeBindings(), .extras = {}}, .state = {}, .dirty = true});
		deluge::midi::settings::save();
		g_stage = Stage::MidiLargeSaveWait;
		break;
	}

	case Stage::MidiLargeSaveWait:
		waitIdleThen("MIDI-LARGE the settings seam going idle", Stage::MidiLargeLoad, Stage::Restore);
		break;

	case Stage::MidiLargeLoad:
		g_midiLoadBegan = deluge::midi::settings::load(nullptr);
		g_stage = Stage::MidiLargeLoadWait;
		break;

	case Stage::MidiLargeLoadWait:
		waitIdleThen("MIDI-LARGE the settings seam going idle", Stage::MidiLargeCheck, Stage::Restore);
		break;

	case Stage::MidiLargeCheck: {
		std::vector<uint8_t> text;
		const bool onCard = readWholeFile(kLargeMapFile, text);
		deluge::project::MidiSettings& store = deluge::midi::settings::store();
		const auto found =
		    std::ranges::find(store.library, std::string{kLargeMap}, &deluge::project::MappingsFile::name);
		const size_t loaded = found != store.library.end() ? found->mappings.bindings.size() : 0;
		const bool whole = found != store.library.end() && found->mappings.bindings == largeBindings();
		printf("SC-MIDI-LARGE began=%d on_card=%d bytes=%zu bound=%u bindings=%zu whole=%d\n", (int)g_midiLoadBegan,
		       (int)onCard, text.size(), DELUGE_FILE_BYTES_MAX_BYTES, loaded, (int)whole);
		if (!onCard || text.size() <= DELUGE_FILE_BYTES_MAX_BYTES) {
			g_report.fail("MIDI-LARGE the large map is not on the card, or not larger than the channel's bound");
		}
		if (!g_midiLoadBegan || !whole) {
			g_report.fail("MIDI-LARGE the large map did not come back whole");
		}
		std::erase(store.follow.mappings, std::string{kLargeMap});
		store.follow_dirty = true;
		std::erase_if(store.library, [](const deluge::project::MappingsFile& f) { return f.name == kLargeMap; });
		g_stage = Stage::MidiSwapSave;
		break;
	}

	case Stage::MidiSwapSave: {
		// A card swapped while a save runs (the card is remounted, as reinserting one does): the save is not carried
		// on onto the card now in the slot, and the re-read the reinsert asks for is not refused for the save running.
		g_swapKitRootBefore = kitRootOnCard();
		midiEngine.midiFollowKitRootNote = static_cast<uint8_t>((g_swapKitRootBefore + 7) % 128); // a menu edit
		deluge::midi::settings::save();
		(void)deluge_efatfs_remount();
		g_swapLoadBegan = deluge::midi::settings::load(nullptr);
		g_stage = Stage::MidiSwapWait;
		break;
	}

	case Stage::MidiSwapWait:
		if (deluge::midi::settings::busy()) {
			break; // the load the swap asked for, after the save it ended
		}
		waitIdleThen("MIDI-SWAP the settings seam going idle", Stage::MidiSwapCheck, Stage::Restore);
		break;

	case Stage::MidiSwapCheck: {
		const int32_t onCard = kitRootOnCard();
		const int32_t held = deluge::midi::settings::store().follow.kit_root_note;
		printf("SC-MIDI-SWAP before=%d on_card=%d held=%d load_began=%d\n", g_swapKitRootBefore, onCard, held,
		       (int)g_swapLoadBegan);
		if (!g_swapLoadBegan) {
			g_report.fail("MIDI-SWAP the re-read a reinserted card asks for was refused while a save ran");
		}
		if (onCard != g_swapKitRootBefore || held != g_swapKitRootBefore) {
			g_report.fail("MIDI-SWAP a save begun before the swap was carried on, or the store is not the card's");
		}
		// Back to what MIDI-LARGE left for the stages after: the large map out of the stack.
		deluge::project::MidiSettings& store = deluge::midi::settings::store();
		std::erase(store.follow.mappings, std::string{kLargeMap});
		store.follow_dirty = true;
		g_stage = Stage::MidiLoadSavePrep;
		break;
	}

	case Stage::MidiLoadSavePrep:
		// DIN off its factory settings, saved: the card holds its file.
		MIDIDeviceManager::dinMIDIPorts.settings().thru = true;
		deluge::midi::settings::save();
		g_stage = Stage::MidiLoadSavePrepWait;
		break;

	case Stage::MidiLoadSavePrepWait:
		if (deluge::midi::settings::busy()) {
			break;
		}
		waitIdleThen("MIDI-LOAD-SAVE the settings seam going idle", Stage::MidiLoadSave, Stage::Restore);
		break;

	case Stage::MidiLoadSave:
		// A save point reached while a load runs (a song saved just after a card went back in): what it captures from
		// the engine is the old card's, and the store being filled is the new one's, so it waits for the load.
		MIDIDeviceManager::dinMIDIPorts.settings().send_clock = true;
		(void)deluge::midi::settings::load(nullptr);
		deluge::midi::settings::save();
		g_stage = Stage::MidiLoadSaveWait;
		break;

	case Stage::MidiLoadSaveWait:
		if (deluge::midi::settings::busy()) {
			break;
		}
		waitIdleThen("MIDI-LOAD-SAVE the settings seam going idle", Stage::MidiLoadSaveCheck, Stage::Restore);
		break;

	case Stage::MidiLoadSaveCheck: {
		const auto& devices = deluge::midi::settings::store().devices;
		const auto din = std::ranges::count_if(devices, [](const deluge::project::DeviceFile& f) {
			return f.settings.device == deluge::project::MidiDeviceRef{deluge::project::MidiDin{}};
		});
		printf("SC-MIDI-LOAD-SAVE din_files=%td\n", din);
		if (din > 1) {
			g_report.fail("MIDI-LOAD-SAVE a save during a load left two files for one device");
		}
		MIDIDeviceManager::dinMIDIPorts.settings().thru = false;
		MIDIDeviceManager::dinMIDIPorts.settings().send_clock = false;
		g_stage = Stage::UnlinkWrite;
		break;
	}

	case Stage::UnlinkWrite:
		// Back to DIN's factory settings, and a save: its file holds nothing worth keeping and must go -- through
		// the channel, not inline.
		MIDIDeviceManager::dinMIDIPorts.settings().send_clock = true;
		{
			// The stage's precondition, printed and required: a file still differing from the factory settings is
			// WRITTEN, not removed, and the check below would then be testing the wrong branch.
			const int32_t there = presence(kDinFile);
			printf("SC-UNLINK-PRE file=%d sendClock=%d\n", there,
			       (int)MIDIDeviceManager::dinMIDIPorts.settings().send_clock);
			if (there != 1) {
				g_report.fail("UNLINK precondition: the head stage left no DIN device file to remove");
			}
		}
		g_servedBefore = deluge::storage::bytes::channelServedOps();
		g_illegalBefore = deluge::storage::bytes::illegalInline();
		deluge::midi::settings::save();
		g_stage = Stage::UnlinkWait;
		break;

	case Stage::UnlinkWait:
		waitIdleThen("UNLINK the settings seam going idle", Stage::UnlinkCheck, Stage::Restore);
		break;

	case Stage::UnlinkCheck: {
		const int32_t there = presence(kDinFile);
		const int32_t served = deluge::storage::bytes::channelServedOps() - g_servedBefore;
		const int32_t illegal = deluge::storage::bytes::illegalInline() - g_illegalBefore;
		printf("SC-UNLINK file=%d served=%d illegal=%d\n", there, served, illegal);
		if (there != 0) {
			g_report.fail("UNLINK DIN's device file is still there (presence %d) after a save with nothing to keep",
			              there);
		}
		if (served < 1 || illegal != 0) {
			g_report.fail("UNLINK the removal did not go through the channel (served %d, refused inline %d)", served,
			              illegal);
		}
		g_stage = Stage::PerfRead;
		break;
	}

	case Stage::PerfRead:
		// The view reads its defaults when it is opened: after boot. Forget the read that already
		// happened and ask again through the entry point `focusRegained()` uses.
		SettingsChannelProbe::forgetPerformanceDefaults();
		g_servedBefore = deluge::storage::bytes::channelServedOps();
		g_illegalBefore = deluge::storage::bytes::illegalInline();
		SettingsChannelProbe::readPerformanceDefaults();
		g_stage = Stage::PerfWait;
		break;

	case Stage::PerfWait:
		waitIdleThen("PERF the settings seam going idle", Stage::PerfCheck, Stage::Restore);
		break;

	case Stage::PerfCheck: {
		const bool loaded = SettingsChannelProbe::performanceDefaultsLoaded();
		const int32_t served = deluge::storage::bytes::channelServedOps() - g_servedBefore;
		const int32_t illegal = deluge::storage::bytes::illegalInline() - g_illegalBefore;
		printf("SC-PERF loaded=%d served=%d illegal=%d\n", (int)loaded, served, illegal);
		if (!loaded) {
			g_report.fail("PERF the performance defaults were not loaded");
		}
		if (served < 1 || illegal != 0) {
			g_report.fail("PERF the read did not go through the channel (served %d, refused inline %d)", served,
			              illegal);
		}
		g_stage = Stage::OversizeWrite;
		break;
	}

	case Stage::OversizeWrite:
		// A settings document over the channel's bound, through the real entry point. After boot it has no legal
		// place to be written, so it must be refused: counted, not written, not dispatched.
		g_oversizeHadFile = readWholeFile("SETTINGS/CommunityFeatures.XML", g_oversizeBefore);
		g_unknownBefore = SettingsChannelProbe::unknownSettingCount();
		for (int32_t i = 0; i < kOversizeEntries; i++) {
			SettingsChannelProbe::addUnknownSetting("scOversizeProbe" + std::to_string(i), static_cast<uint32_t>(i));
		}
		g_illegalBefore = deluge::storage::bytes::illegalInline();
		g_servedBefore = deluge::storage::bytes::channelServedOps();
		g_tierBefore = deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Settings);
		runtimeFeatureSettings.writeSettingsToFile();
		g_stage = Stage::OversizeWait;
		break;

	case Stage::OversizeWait:
		waitIdleThen("OVERSIZE the settings seam going idle", Stage::OversizeCheck, Stage::OversizeCheck);
		break;

	case Stage::OversizeCheck: {
		std::vector<uint8_t> after;
		const bool hasFile = readWholeFile("SETTINGS/CommunityFeatures.XML", after);
		// The entries come out only now. An inline arm serialises when it RUNS, so taking them out in the submitting
		// tick would let a dispatched write put an ordinary document on the card and pass this check.
		SettingsChannelProbe::truncateUnknownSettings(g_unknownBefore);
		const bool unchanged = hasFile == g_oversizeHadFile && after == g_oversizeBefore;
		const int32_t illegal = deluge::storage::bytes::illegalInline() - g_illegalBefore;
		const int32_t served = deluge::storage::bytes::channelServedOps() - g_servedBefore;
		const int32_t tier =
		    deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Settings) - g_tierBefore;
		printf("SC-OVERSIZE illegal=%d served=%d tier=%d unchanged=%d\n", illegal, served, tier, (int)unchanged);
		if (illegal != 1 || served != 0 || tier != 0 || !unchanged) {
			g_report.fail("OVERSIZE an oversize settings write was not refused cleanly");
		}
		g_stage = Stage::BusyStart;
		break;
	}

	case Stage::BusyStart: {
		// A settings write queued behind a long operation that keeps making progress -- a copy of a large file, as a
		// SysEx copy or a song save's sample collection runs -- must wait for it and land, not give up on a channel
		// that is merely busy.
		if (!deluge::storage::bytes::idle()) {
			waitIdleThen("BUSY the settings seam going idle", Stage::BusyStart, Stage::Fallback);
			break;
		}
		std::vector<std::byte> chunk(DELUGE_FILE_BYTES_BLOCK, std::byte{0x5A});
		auto source = deluge::io::File::open(kBusySource, DELUGE_FILE_WRITE_CREATE);
		bool staged = source.has_value();
		for (uint32_t i = 0; staged && i < kBusyChunks; i++) {
			auto put = source->write(chunk);
			staged = put.has_value() && *put == chunk.size();
		}
		if (source.has_value()) {
			(void)source->close();
		}
		deluge_file_bytes_set_chunk_latency_ms(kBusyChunkLatencyMs);
		if (!staged || !deluge_file_bytes_request_copy(kBusySource, kBusyCopy)) {
			g_report.fail("BUSY could not stage the copy that holds the channel (source %d)", (int)staged);
			deluge_file_bytes_set_chunk_latency_ms(0);
			g_stage = Stage::Fallback;
			break;
		}
		g_refusedBefore = deluge::storage::bytes::refusedTicks();
		runtimeFeatureSettings.set(kProbeSetting, kBusyValue);
		runtimeFeatureSettings.writeSettingsToFile();
		g_busyStartUs = deluge::runtime::nowUs();
		g_stage = Stage::BusyWait;
		break;
	}

	case Stage::BusyWait:
		if (!deluge::storage::bytes::idle()) {
			waitIdleThen("BUSY the settings seam going idle", Stage::BusyWait, Stage::BusyCheck);
			break;
		}
		deluge_file_bytes_set_chunk_latency_ms(0);
		g_busyRefused = deluge::storage::bytes::refusedTicks() - g_refusedBefore;
		g_busyHeldUs = deluge::runtime::nowUs() - g_busyStartUs;
		runtimeFeatureSettings.set(kProbeSetting, kScrubValue);
		runtimeFeatureSettings.readSettingsFromFile();
		g_stage = Stage::BusyReadWait;
		break;

	case Stage::BusyReadWait:
		waitIdleThen("BUSY the settings seam going idle", Stage::BusyCheck, Stage::BusyCheck);
		break;

	case Stage::BusyCheck: {
		deluge_file_bytes_set_chunk_latency_ms(0);
		const uint32_t value = runtimeFeatureSettings.get(kProbeSetting);
		std::vector<uint8_t> copied;
		const bool copyThere = readWholeFile(kBusyCopy, copied);
		printf("SC-BUSY value=%u refused=%d heldUs=%llu boundUs=%llu copyBytes=%zu\n", value, g_busyRefused,
		       static_cast<unsigned long long>(g_busyHeldUs),
		       static_cast<unsigned long long>(deluge::io::kChannelStallUs), copyThere ? copied.size() : size_t{0});
		// The value first: a write that gave up was held for at most the stall bound, so the precondition below
		// cannot tell a failed write from a hold too short to prove anything.
		if (value != kBusyValue) {
			g_report.fail("BUSY a settings write held behind a long copy did not land (read %u, wanted %u)", value,
			              kBusyValue);
		}
		else if (g_busyHeldUs <= deluge::io::kChannelStallUs) {
			g_report.fail("BUSY the write was held for only %llu us, within the stall bound; nothing was held past "
			              "it, so this proves nothing",
			              static_cast<unsigned long long>(g_busyHeldUs));
		}
		if (!copyThere || copied.size() != size_t{kBusyChunks} * DELUGE_FILE_BYTES_BLOCK) {
			g_report.fail("BUSY the copy that held the channel did not complete");
		}
		(void)deluge::io::unlink(kBusySource);
		(void)deluge::io::unlink(kBusyCopy);
		g_stage = Stage::OrphanStart;
		break;
	}

	case Stage::OrphanStart: {
		// A settings write refused by an answer nobody will collect must be admitted once that answer ages out
		// (DELUGE_FILE_BYTES_PROTECTED_ANSWER_SPAN_MS), and land -- not sleep until its own stall bound and give up.
		// Nothing wakes it when the answer ages out, so this is the machine's own re-ask that is under test.
		if (!deluge::storage::bytes::idle()) {
			waitIdleThen("ORPHAN the settings seam going idle", Stage::OrphanStart, Stage::Fallback);
			break;
		}
		auto orphan = deluge::io::File::open(kOrphanPath, DELUGE_FILE_WRITE_CREATE);
		if (orphan.has_value()) {
			(void)orphan->close();
		}
		if (!orphan.has_value() || !deluge_file_bytes_request_unlink(kOrphanPath)) {
			g_report.fail("ORPHAN could not issue the removal whose answer is orphaned");
			g_stage = Stage::Fallback;
			break;
		}
		g_refusedBefore = deluge::storage::bytes::refusedTicks();
		runtimeFeatureSettings.set(kProbeSetting, kOrphanValue);
		runtimeFeatureSettings.writeSettingsToFile();
		g_orphanStartUs = deluge::runtime::nowUs();
		g_stage = Stage::OrphanWait;
		break;
	}

	case Stage::OrphanWait:
		if (!deluge::storage::bytes::idle()) {
			waitIdleThen("ORPHAN the settings seam going idle", Stage::OrphanWait, Stage::OrphanCheck);
			break;
		}
		g_orphanRefused = deluge::storage::bytes::refusedTicks() - g_refusedBefore;
		g_orphanHeldUs = deluge::runtime::nowUs() - g_orphanStartUs;
		runtimeFeatureSettings.set(kProbeSetting, kScrubValue);
		runtimeFeatureSettings.readSettingsFromFile();
		g_stage = Stage::OrphanReadWait;
		break;

	case Stage::OrphanReadWait:
		waitIdleThen("ORPHAN the settings seam going idle", Stage::OrphanCheck, Stage::OrphanCheck);
		break;

	case Stage::OrphanCheck: {
		const uint32_t value = runtimeFeatureSettings.get(kProbeSetting);
		printf("SC-ORPHAN value=%u refused=%d heldUs=%llu spanMs=%u boundUs=%llu\n", value, g_orphanRefused,
		       static_cast<unsigned long long>(g_orphanHeldUs), DELUGE_FILE_BYTES_PROTECTED_ANSWER_SPAN_MS,
		       static_cast<unsigned long long>(deluge::io::kChannelStallUs));
		if (g_orphanRefused == 0) {
			g_report.fail("ORPHAN the write was never refused; the orphaned answer held nothing, so this proves "
			              "nothing");
		}
		else if (value != kOrphanValue) {
			g_report.fail("ORPHAN a settings write refused by an orphaned answer did not land once it aged out "
			              "(read %u, wanted %u)",
			              value, kOrphanValue);
		}
		else if (g_orphanHeldUs >= deluge::io::kChannelStallUs) {
			g_report.fail("ORPHAN the write waited out its stall bound rather than the answer's span");
		}
		(void)deluge::io::unlink(kOrphanPath);
		g_stage = Stage::ResetStart;
		break;
	}
	case Stage::ResetStart:
		// A community-features factory reset forgets the unknown settings it read, so a settings file written after it
		// does not carry them forward.
		g_beforeReset = SettingsChannelProbe::save();
		SettingsChannelProbe::addUnknownSetting("scResetProbe", 7);
		runtimeFeatureSettings.factoryReset(false);
		// Sampled before the queued re-read lands; sound because the reset unlinked the file, so that re-read adds
		// nothing.
		g_unknownAfterReset = SettingsChannelProbe::unknownSettingCount();
		g_stage = Stage::ResetWait;
		break;

	case Stage::ResetWait:
		waitIdleThen("RESET the settings seam going idle", Stage::ResetWrite, Stage::ResetWrite);
		break;

	case Stage::ResetWrite:
		runtimeFeatureSettings.writeSettingsToFile();
		g_stage = Stage::ResetWriteWait;
		break;

	case Stage::ResetWriteWait:
		waitIdleThen("RESET the settings seam going idle", Stage::ResetCheck, Stage::ResetCheck);
		break;

	case Stage::ResetCheck: {
		std::vector<uint8_t> written;
		const bool hasFile = readWholeFile("SETTINGS/CommunityFeatures.XML", written);
		const std::string text(written.begin(), written.end());
		const bool carried = text.find("scResetProbe") != std::string::npos;
		printf("SC-RESET unknownAfter=%zu file=%d carried=%d\n", g_unknownAfterReset, (int)hasFile, (int)carried);
		if (g_unknownAfterReset != 0 || !hasFile || carried) {
			g_report.fail("RESET a factory reset kept an unknown setting and wrote it back");
		}
		g_stage = Stage::Fallback;
		break;
	}

	case Stage::Fallback: {
		printf("SC-FALLBACK burst=%d order=%d\n", g_burstIllegal, g_orderIllegal);
		// A busy channel queues: nothing the burst or the ordered write-then-read submitted was refused.
		if (g_burstIllegal != 0 || g_orderIllegal != 0) {
			g_report.fail("FALLBACK a settings operation was refused instead of queued behind a busy channel");
		}
		g_stage = Stage::Restore;
		break;
	}

	case Stage::Restore:
		// The card image is shared with other gates that read this file at boot: leave the setting as it was.
		if (g_beforeReset) {
			SettingsChannelProbe::restore(*g_beforeReset);
		}
		runtimeFeatureSettings.set(kProbeSetting, g_original);
		runtimeFeatureSettings.writeSettingsToFile();
		MIDIDeviceManager::dinMIDIPorts.settings().send_clock = g_originalSendClock;
		deluge::midi::settings::save();
		g_stage = Stage::RestoreWait;
		break;

	case Stage::RestoreWait:
		waitIdleThen("RESTORE the settings seam going idle", Stage::Tier, Stage::Tier);
		break;

	case Stage::Tier: {
		// Reported, never asserted here: `tests/integration/checks/settings_channel.py` is what requires this to be
		// non-zero -- see there.
		printf("SC-CHANNEL served=%d\n", deluge::storage::bytes::channelServedOps());
		const int32_t violations = deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Settings);
		printf("SC-TIER violations=%d\n", violations);
		if (violations != 0) {
			// Settings I/O on the interaction tier is the defect this gate exists to catch.
			g_report.fail("TIER settings I/O ran on the interaction tier");
		}
		g_stage = Stage::Summary;
		break;
	}

	case Stage::Summary:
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

void deluge_scenario_settings_channel_begin(void) {
	// Line-buffer stdout: piped into a script it is block-buffered by default. See the flush above.
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Write;
	g_stepDone = false;
	g_summaryPrinted = false;
	g_waitFresh = true;
	g_report.reset();
	g_wrote = 0;
	g_read = 0;
	g_original = runtimeFeatureSettings.get(kProbeSetting);
	g_originalSendClock = MIDIDeviceManager::dinMIDIPorts.settings().send_clock;
	g_midiLoadBegan = false;
	g_burstServed = 0;
	g_burstIllegal = 0;
	g_orderIllegal = 0;
	g_refusedBefore = 0;
	g_busyRefused = 0;
	g_busyStartUs = 0;
	g_busyHeldUs = 0;
	g_orphanRefused = 0;
	g_orphanStartUs = 0;
	g_orphanHeldUs = 0;
}

bool deluge_scenario_settings_channel_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_settings_channel_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}
	g_stepDone = false;
	// No direct call to deluge::storage::bytes::serviceRoutine() here: this harness's `app_loop` task runs the real
	// "settings io" job, which runs only when a submission or the channel's answer asks for it. Pumping it from here
	// every tick would let the gate pass with those requests deleted.
	runTick();
	// Nothing this tick queued runs anywhere else: the step is done when the tick returns.
	g_stepDone = true;
}

bool deluge_scenario_settings_channel_step_done(void) {
	return g_stepDone;
}

int32_t deluge_scenario_settings_channel_failures(void) {
	return g_report.failures();
}

} // extern "C"
