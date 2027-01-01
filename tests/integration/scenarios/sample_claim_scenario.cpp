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
/// @brief Host-only C ABI for the sample-claim gate: claim files from the real sample browser into a synth, a kit drum
///        and an audio clip, and slice a kit, and report what each claim bound and on which tier its load ran.
///
/// @note Runs as a step machine: each `dispatch_step()` runs one stage inline on the calling tick, and the platform
///       driver waits for `step_done()` -- which first runs any fixture builds the stage queued -- before dispatching
///       again.
///
/// @note `DELUGE_HOST`-only, compiled into `deluge_app` (the harness directory is globbed into the app's sources).

#include "app/hosts.h"
#include "app/root_view.h"
#include "board_layout.hpp"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/words.h"
#include "io/midi/midi_settings_app.h"
#include "memory/heaps.h"
#include "model/project_bridge/param_held.h"
#include "ports/engine_host.h"
#include "ports/view.h"
#include "project/controller_mapping.h"
#include "project/device_settings.h"
#include "project/instrument_slot.h"
#include "project/topology/ids.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "scenarios/support/tier_window.h"
#include "session_clips.h"
#include "storage/audio/stream/sample_stream.h"
#include "support/midi_live_group.h"
#include "support/midi_settings_held.h"
#include "support/received_midi.h"
#include "support/root_view_is.h"
#include "support/sound_fixtures.h"
#include "ui/scenes/root_kinds.h"

#include "app/ui_host.h"
#include "definitions_cxx.hpp"
#include "deluge_storage_sample_source.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "libdeluge/audio_load.h"       // deluge_audio_load_set_latency_ms
#include "libdeluge/file_directory.h"   // deluge_file_directory_set_latency_ms
#include "libdeluge/streaming_loader.h" // deluge_streaming_request_drain
#include "model/action/action_logger.h"
#include "model/action/rebuilt_sample_loads.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/instrument/slice_core.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/sample/sample.h"
#include "model/sample/sample_holder_for_voice.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/knob_target.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "playback/playback_handler.h"
#include "ports/browser_host.h"
#include "ports/drum_selection.h"
#include "ports/instrument_clip_view.h"
#include "ports/sample_visit.h"
#include "ports/session_root.h"
#include "ports/waveforms.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/sound/source_resources.h"
#include "scenarios/guest_drive.h"
#include "scenarios/preset_fixture_loader.h"
#include "scenarios/slot_coherence.h"
#include "storage/audio/audio_file.h"
#include "storage/audio/audio_file_holder.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/browse/folder_import.h"
#include "storage/browse/sample_claim.h"
#include "storage/browse/sample_preview.h"
#include "storage/byte_channel.h" // bytes::interactionTierIo
#include "storage/cluster/cluster.h"
#include "storage/load/instrument_load.h"
#include "storage/load/randomize_drums.h"
#include "storage/multi_range/multi_range.h"
#include "storage/storage_manager.h"
#include "storage/wave_table/wave_table.h"
#include "ui/scenes/menu/nodes/sound_osc.h"
#include "unit/dsp/wavetable_band_crc.h"

#include "base/notify/message.h"
#include "base/notify/notice_queue.h"
#include "instruments/classic/state_access.h"
#include "ports/host_ports.h"
#include "ports/menu_view_of.h"
#include "ports/shell_slice_ops.h"
#include "ui/scenes/browser/browser_scene.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/nodes/sample.h"
#include "ui/scenes/menu/nodes/sound_root.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/slicing/slicer_scene.h"
#include "util/functions.h"
#include "util/menu_entry.h"
#include "util/misc.h"
#include "util/shell_slice_out.h"

#include "board_layout.hpp"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/words.h"
#include "memory/heaps.h"
#include "model/instrument/sound_target.h"
#include "project/controller_mapping.h"
#include "project/device_settings.h"
#include "project/topology/ids.h"
#include "util/misc.h"
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

import deluge.instruments.classic.audio.voicing;
import deluge.instruments.classic.patch;

import deluge.serialization.value;
import deluge.ui.shell.profile;
// The GUI headers above reach `third_party/printf/printf.h`, which soft-aliases printf to an implementation this
// harness has no `putchar_` for -- every line below would become an undefined symbol at link time.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(sample_claim);

namespace {
/// Each leg's browser, from its open to its first folder landed.
deluge::harness::TierWindow g_listingTier;
} // namespace

namespace {

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

/// Each leg's file, asked for by that leg only (see pack_sample_claim_image in the harness).
constexpr const char* kSynthSample = "SAMPLES/SCSYN.WAV";

extern "C" void deluge_streaming_set_fill_latency_ms(uint32_t ms); // host harness only; streaming_loader.rs

/// The resume leg's file, the supersede legs' first files, and the pitch stall leg's file: see the Rust fixture.
constexpr const char* kPitchSample = "SAMPLES/SCPITCH.WAV";
constexpr const char* kSupersedeFirstLanded = "SAMPLES/SCSUPA.WAV";
constexpr const char* kSupersedeFirstLoading = "SAMPLES/SCSUPB.WAV";
constexpr const char* kPitchStallSample = "SAMPLES/SCPSTALL.WAV";
/// How long the streaming loader holds each drain pass in the resume and supersede legs: long enough that a detection
/// finds its cluster not yet filled, well inside the 300 ms bound, so it waits and resumes.
constexpr uint32_t kPitchHoldMs = 100;
/// ...and in the pitch stall leg: far past the bound.
constexpr uint32_t kPitchStallHoldMs = 2000;
/// Set on the synth's holder before a pitch leg: only a detection that found the note moves it.
constexpr int32_t kTransposeSentinel = 99;
/// SCSYN.WAV's measured transpose (SC-SYNTH transpose=3): the same sine must give the same one.
constexpr int32_t kPitchTranspose = 3;
/// IM-MULTI's measured transposes (SC-PROBE leg=import-multi): 110, 220 and 440 Hz.
constexpr int32_t kImportMultiTransposes[] = {15, 3, -9};
constexpr const char* kCycleSample = "SAMPLES/SCCYCLE.WAV";
/// The resident-wavetable leg's file: previewed (resident as a Sample, most clusters not yet filled) then claimed as a
/// wavetable, which builds it from the card: only a fully cached Sample is converted. See the Rust fixture.
constexpr const char* kResidentWaveTableSample = "SAMPLES/SCWTBIG.WAV";
/// The converted-wavetable leg's file: 32768 frames, three clusters (its 44-byte header pushes the last 44 bytes of
/// audio into a third), made fully resident as a Sample, then claimed as a wavetable,
/// which converts it from memory. Its twin holds the same bytes and is only ever built from the card.
constexpr const char* kFullWaveTableSample = "SAMPLES/SCWTFULL.WAV";
constexpr const char* kFullWaveTableTwin = "SAMPLES/SCWTFUL2.WAV";
/// The clusters the converted leg's file spans: 44 + 65536 bytes.
constexpr int32_t kFullWaveTableClusters = 3;
constexpr const char* kStereoSample = "SAMPLES/SCSTER.WAV";
/// The gate and stall legs' files: held by the loader from the moment their browser opens, so neither is in memory when
/// its claim begins.
constexpr const char* kGateSample = "SAMPLES/SCGATE.WAV";
constexpr const char* kStallSample = "SAMPLES/SCSTALL.WAV";
/// How long the loader holds each load in the gate leg: long enough that the claim is still loading when the encoder
/// turns, and over well inside the leg's bound.
constexpr uint32_t kGateHoldMs = 400;
/// How long the loader holds each load in the stall leg: far past the claim's stall bound.
constexpr uint32_t kStallHoldMs = 30000;
/// The randomizer's stall leg holds its load just past the walk's stall bound (`AsyncSampleLoad::kMaxStalledUs`, 18 s),
/// so the held load lands soon after the walk gives up on it and leaves the single-flight loader to the next leg.
constexpr uint32_t kRandomizeStallHoldMs = 19000;
/// The supersede legs' second files. The landed leg's is in memory from the gate leg, so its preview lands in the tick
/// the cursor reaches it; the loading leg's is not, and the loader holds its preview.
constexpr const char* kSupersedeLanded = "SAMPLES/SCGATE.WAV";
constexpr const char* kSupersedeLoading = "SAMPLES/SCKICK.WAV";
/// How long the loader holds the loading leg's second preview: long enough that the claim the cursor left would finish
/// first, were it not cancelled.
constexpr uint32_t kSupersedeHoldMs = 400;
/// The synth context menu's WaveTable option: Multisamples 0, Basic 1, Single-cycle 2, WaveTable 3.
constexpr int32_t kWaveTableOption = 3;
constexpr const char* kKitPresetSample = "SAMPLES/SCKITD.WAV";
constexpr const char* kKickSample = "SAMPLES/SCKICK.WAV";
constexpr const char* kClipSample = "SAMPLES/SCAUD.WAV";
constexpr const char* kSliceSample = "SAMPLES/SCSLICE.WAV";
/// The slicer scene's stalled open: a file nothing has loaded, so its load reaches the held card.
constexpr const char* kShellStallSample = "SAMPLES/SCSLCF.WAV";

/// The kit leg's one-drum kit preset, which the new-kit-track gesture loads.
constexpr const char* kKitPresetPath = "KITS/SCKIT.XML";
/// The slicer scene's legs' one-drum kits, one each: every slice leaves its kit with the drums it made.
constexpr const char* kShellKitPresetPaths[] = {"KITS/SCSKA.XML", "KITS/SCSKB.XML", "KITS/SCSKC.XML", "KITS/SCSKD.XML",
                                                "KITS/SCSKE.XML"};
constexpr const char* kKitDrumName = "SCD1";

/// The randomizer legs' kit preset, the third the new-kit-track gesture picks up, and the folder its drums name. The
/// randomizer picks from the folder a drum's current sample sits in, so these files are the randomizer's alone: every
/// other fixture is flat in SAMPLES/, where a pick from this folder can never reach it.
constexpr const char* kRandomizeKitPresetPath = "KITS/SCKIT3.XML";
constexpr const char* kRandomizeFolder = "SAMPLES/RD";
constexpr const char* kRandomizeFirstSample = "SAMPLES/RD/RD1.WAV";

/// The randomizer kit's drums, in the order the preset writes them: two rows that get a note, one muted row with a
/// note, and one row with no notes. Only the first two are eligible for an affect-entire randomize.
struct RandomizeDrumSpec {
	const char* name;
	bool note;
	bool muted;
};
constexpr RandomizeDrumSpec kRandomizeDrums[] = {
    {.name = "RDA", .note = true, .muted = false},
    {.name = "RDB", .note = true, .muted = false},
    {.name = "RDC", .note = true, .muted = true},
    {.name = "RDD", .note = false, .muted = false},
};
constexpr int32_t kRandomizeDrumCount = 4;
/// How many of those rows an affect-entire randomize may touch: the unmuted ones that have notes.
constexpr int32_t kRandomizeEligible = 2;

/// The gate leg's selected drum is pointed into a folder of files nothing has loaded, so its randomized load reaches
/// the loader, whose hold keeps the walk out while the second press and the edit pad arrive.
constexpr const char* kRandomizeGateSample = "SAMPLES/RDG/G1.WAV";
/// The stall leg's first row: alone in its folder, and loaded before the hold, so the walk lands it without the loader.
constexpr const char* kRandomizeStallKept = "SAMPLES/RDK/K1.WAV";
constexpr const char* kRandomizeStallKeptName = "K1";
/// The stall leg's second row: a folder of files nothing has loaded, so its load is held past the stall bound.
constexpr const char* kRandomizeStallSample = "SAMPLES/RDS/S1.WAV";
/// The column the gate leg's edit pad presses: empty on every row, inside the clip.
/// The cancel leg's hold on the DIRECTORY channel: the row's open is still out when the walk is cancelled, so the
/// cancel has to drain rather than end. Shorter than RandomizeDrums' own 300 ms give-up bound, or the drain would
/// give up before the handle it is waiting for ever arrived -- and it is the arrival that has to be collected.
constexpr uint32_t kRandomizeCancelHoldMs = 100;
/// Passes let through before each cancel. The first one puts the row's open on the channel (the walk requests from
/// its own await step, not from the press), so cancelling on it would find nothing outstanding and never drain.
constexpr int32_t kRandomizeCancelPasses = 2;
/// Cancels made, one per round: one more than the eight directory handles libdeluge/file_directory.h documents. A
/// drain that collected its handle without adopting it would have burned every slot before the last round, so the
/// ordinary randomize the leg ends with could not open its folder at all. That walk landing is the claim: counting
/// the collects cannot make it, since the collect is what happens either way.
constexpr int32_t kRandomizeCancelRounds = 9;

constexpr int32_t kRandomizeGateEditX = 1;

/// The folder import legs' folders, each its own: the kit import's three files share the prefix "IMK_", which the kit's
/// drum names drop; the multisample import's three sines sit an octave apart, a second long each.
constexpr const char* kImportKitFolder = "SAMPLES/IMK";
constexpr const char* kImportKitFile = "SAMPLES/IMK/IMK_HAT.WAV";
constexpr const char* kImportMultiFolder = "SAMPLES/IMM";
constexpr const char* kImportMultiFile = "SAMPLES/IMM/IMM_A2.WAV";
/// The kit import's drums, in filename order: the first reuses the kit's one drum.
constexpr const char* kImportKitNames[] = {"HAT", "KICK", "SNARE"};
constexpr int32_t kImportKitCount = 3;
/// The multisample import's files, in pitch order.
constexpr const char* kImportMultiFiles[] = {"SAMPLES/IMM/IMM_A2.WAV", "SAMPLES/IMM/IMM_A3.WAV",
                                             "SAMPLES/IMM/IMM_A4.WAV"};
constexpr int32_t kImportMultiCount = 3;
/// Each range's top note as today's importer sets it, measured: the rounded-down midpoint between detected pitches, and
/// the top range open-ended.
constexpr int32_t kImportMultiTopNotes[] = {50, 62, 32767};
/// The kit import leg's one-drum preset, the fourth the new-kit-track gesture picks up.
constexpr const char* kImportKitPresetPath = "KITS/SCKIT4.XML";
constexpr const char* kImportKitDrumName = "IMD1";
/// The skipping import leg's folder: a silent file, whose pitch no detection finds, which the importer skips, and
/// three files on one note, of which it keeps the first and the last. The silent one is first, where the browser
/// lands, so no tone is previewed.
constexpr const char* kImportSkipsFiles[] = {"SAMPLES/IMD/IMD_A.WAV", "SAMPLES/IMD/IMD_B.WAV", "SAMPLES/IMD/IMD_C.WAV",
                                             "SAMPLES/IMD/IMD_D.WAV"};
constexpr int32_t kImportSkipsCount = 4;
/// The multisample import leg's blank synth preset, the one synth preset on the card.
constexpr const char* kImportSynthPresetPath = "SYNTHS/SCSYN1.XML";
/// Both context menus' first option: the kit menu's "Load All", the synth menu's "Multisamples".
constexpr int32_t kImportOption = 0;

/// The import gate leg's folder and its one-drum kit's preset: files nothing loads before the leg, so the loader's hold
/// keeps the import out while BACK and Select arrive.
constexpr const char* kImportGateFile = "SAMPLES/IMG/IMG_A.WAV";
constexpr const char* kImportGatePresetPath = "KITS/SCKIT5.XML";
constexpr const char* kImportGateDrumName = "IMD2";
constexpr int32_t kImportGateCount = 3;
/// The empty import leg's folder: one subfolder and no audio file of its own, as `main`'s card's `SAMPLES/Artists`.
/// Its one-drum kit's preset is the sixth the new-kit-track gesture picks up.
constexpr const char* kImportEmptyFolder = "SAMPLES/IME";
constexpr const char* kImportEmptyPresetPath = "KITS/SCKIT6.XML";
constexpr const char* kImportEmptyDrumName = "IMD3";
/// The import stall leg's folder: its first and last files are loaded in the leg's preparation and land at once; the
/// middle one is loaded by nothing, so its load is held past the stall bound. The card lists a folder in the order its
/// packer found the files, so with the held file in the middle one in memory is always listed before it.
constexpr const char* kImportStallKept = "SAMPLES/IMS/IMS_A.WAV";
constexpr const char* kImportStallKeptLast = "SAMPLES/IMS/IMS_C.WAV";

/// How many regions the slice leg cuts the sample into.
constexpr int32_t kSliceRegions = 4;
/// The loop points the region slice leg's first drum holds before the slice, as a file's loop metadata sets them on
/// its first range: a loop ending past where slice 1 ends.
constexpr uint32_t kSliceFileLoopStart = 1000;
constexpr uint32_t kSliceFileLoopEnd = 30000;
/// The region slice leg's first drum: the slicer's target, which becomes slice 1.
SoundDrum* g_sliceFirstDrum = nullptr;

/// The manual slice leg's slices, each a start frame and a transpose, as pad presses on a playing voice would add them.
constexpr SliceItem kManualSlices[] = {
    {.startPos = 0, .transpose = 1}, {.startPos = 11025, .transpose = 2}, {.startPos = 33075, .transpose = 3}};
constexpr int32_t kManualSliceCount = 3;

/// Scenario ticks a browser listing may take before it is called wedged.
constexpr int32_t kMaxListingTicks = 20000;
/// Steps a leg may take to bring the browser to its item (a favourite recalled, a folder left, a turn) before the
/// browser is called lost. A bound on browser moves, not on ticks, so it is not a wait.
constexpr int32_t kMaxBrowseSteps = 4;
/// Scenario ticks a claim or a slice may take before it is called wedged.
constexpr int32_t kMaxLegTicks = 2000;
/// Scenario ticks the stall leg's claim may take to give up before it is called wedged: far past its stall bound.
constexpr int32_t kMaxStallTicks = 20000;
/// Scenario ticks the boot song's own preset request may take before the scenario goes on without it.
constexpr int32_t kMaxBootTicks = 2000;

enum class Leg : uint8_t {
	Synth,
	WaveTable,
	WaveTableResident,
	WaveTableConverted,
	Fallback,
	// Oscillator 2's wavetable claim and the sample load that undoes its knobs, asked for on the source directly.
	WaveTableOsc2,
	FallbackOsc2,
	Gate,
	Supersede,
	SupersedeLoading,
	CancelLoading,
	Pitch,
	Kit,
	AudioClip,
	// The slicer scene's host, through the same SliceCore: a region slice, a manual slice, and BACK out of manual
	// mode on a first drum that holds no file. Its held open is ShellSliceFail, with the other loader-hold legs.
	ShellSlice,
	ShellSliceManual,
	// A region slice of a first drum whose oscillator 1 is a wavetable: the slicer makes it a sample oscillator before
	// it claims the file (main #5452).
	ShellSliceWavetable,
	ShellSliceBack,
	RandomizeOne,
	RandomizeAll,
	RandomizeGate,
	ImportKit,
	ImportMulti,
	// A multisample import that skips files: one with no pitch, and one on the note before it (main #4996).
	ImportSkips,
	ImportGate,
	ImportEmpty,
	// Before the loader-hold legs: the audio loader is single-flight, and a claim asked for behind a held load stalls.
	PitchStall,
	Stall,
	RandomizeStall,
	RandomizeCancelScan,
	ImportStall,
	ShellSliceFail,
	Done
};
enum class Step : uint8_t { Prepare, Open, Listing, Select, PreviewWait, ResidentWait, Act, Wait };

Leg g_leg = Leg::Synth;

/// The notices the leg so far pushed, a letter each: W working, C working cleared, E<code> an error, P<text> a popup.
std::string g_noticeSeq;

void recordNotice(const deluge::base::notify::Notice& n, deluge::base::notify::NoticeTurn turn) {
	using deluge::base::notify::Notice;
	if (turn != deluge::base::notify::NoticeTurn::Pushed) {
		return;
	}
	switch (n.kind) {
	case Notice::Kind::Working:
		g_noticeSeq += 'W';
		break;
	case Notice::Kind::ClearWorking:
		g_noticeSeq += 'C';
		break;
	case Notice::Kind::Error:
		g_noticeSeq += "E" + std::to_string(n.error_code);
		break;
	case Notice::Kind::Text:
		g_noticeSeq += "P" + std::to_string(n.string_id) + n.text;
		break;
	default:
		break;
	}
	g_noticeSeq += ' ';
}
Step g_step = Step::Prepare;
bool g_stepDone = false;
bool g_summaryPrinted = false;
ScenarioReport g_report{"SC"};
/// The boot song's preset request, waited on before the first leg acts on the boot clip.
Wait g_bootWait{g_report, "the boot song's preset arriving", kMaxBootTicks};
/// The wait of the stage running; each stage that waits starts a fresh one.
Wait g_wait{g_report, "a claim from the leg before ending", kMaxLegTicks};

void startWait(const char* what, int32_t budgetTicks) {
	g_wait = Wait{g_report, what, budgetTicks};
}
/// The steps the current leg has taken to bring the browser to its item.
int32_t g_browseSteps = 0;
SoundInstrument* g_synth = nullptr;
Clip* g_kitClip = nullptr;
Clip* g_audioClip = nullptr;
/// The folder import legs' clips: a one-drum kit and a synth, each of its own, so no other leg's clip is changed.
Clip* g_importKitClip = nullptr;
Clip* g_importSynthClip = nullptr;
/// The import gate leg's one-drum kit.
Clip* g_importGateClip = nullptr;
/// The empty import leg's one-drum kit, and how its import ended: told at all, and whether it succeeded.
Clip* g_importEmptyClip = nullptr;
bool g_imEmptyTold = false;
bool g_imEmptySucceeded = false;

/// The slicer scene's legs: whether the commit was begun, whether the leg has ended, and the BACK leg's verdict.
bool g_shellCommitBegun = false;
/// The slicer's bound open has been checked against the sample the host bound.
bool g_shellFileChecked = false;
/// The manual leg's landed audition: pressed, and checked once its load landed.
bool g_landedAuditionPressed = false;
bool g_landedAuditionChecked = false;
bool g_shellEnded = false;
bool g_shellBackKept = false;
bool g_shellBackNoContextRefused = false;

/// The region leg's song-load checks. A teardown of every UI (a song load) must drop the slicer's held audition, whose
/// load names the outgoing kit's first drum; and a MIDI next-song that arrives while the slice is out must wait for it.
bool g_teardownHeld = false;
bool g_teardownRootKept = false;
bool g_teardownDropped = false;
bool g_nextHeld = false;
bool g_nextHeldThrough = true;
/// Whether the held next-song said so: the "Next song after slice" notice, as the take's hold says its own.
bool g_nextNoticed = false;
/// The channel and note the next-song command is learned on for the check, a channel nothing else here listens on,
/// and the command as the scenario found it.
constexpr uint8_t kNextSongChannel = 15;
constexpr uint8_t kNextSongNote = 0x31;
LearnedMIDI g_nextCommandBefore{};

bool isShellSlice() {
	return g_leg == Leg::ShellSlice || g_leg == Leg::ShellSliceManual || g_leg == Leg::ShellSliceWavetable
	       || g_leg == Leg::ShellSliceBack || g_leg == Leg::ShellSliceFail;
}

size_t shellKitIndex() {
	switch (g_leg) {
	case Leg::ShellSliceManual:
		return 1;
	case Leg::ShellSliceBack:
		return 2;
	case Leg::ShellSliceFail:
		return 3;
	case Leg::ShellSliceWavetable:
		return 4;
	default:
		return 0;
	}
}

/// What the import gate leg saw: whether its presses were tried, whether the import was still out when they were, and
/// whether each was refused.
bool g_imGateTried = false;
bool g_imGateWhileRunning = false;
bool g_imGateSecondRefused = false;
bool g_imGateBackRefused = false;

/// The import stall leg's reference: the two files in memory and their reason counts, and the synth's range paths,
/// before the import.
Sample* g_imStallKept[2]{};
uint32_t g_imStallKeptLeases[2]{};
std::vector<std::string> g_imStallRangePaths{};

/// The interaction tier's blocking sample reads when an import leg acts.
struct ImportMark {
	int32_t sampleIo = 0;
};
ImportMark g_importMark{};

/// The interaction tier's blocking sample reads when a leg acts.
struct TierMark {
	int32_t sampleIo = 0;
};
TierMark g_tierMark{};

/// The interaction tier's blocking sample reads when a randomizer leg acts.
struct RandomizeMark {
	int32_t sampleIo = 0;
};
RandomizeMark g_randomizeMark{};

/// Each randomizer row's path when the leg acted: a row the gesture must not touch keeps it.
std::string g_randomizeRowPaths[kRandomizeDrumCount];

/// Whether the gate leg's select-encoder turn moved the browser's selection, and whether its claim was out when the
/// encoder turned.
bool g_gateMoved = false;
bool g_gateClaimOut = false;

/// Whether the supersede leg has moved the cursor on, which it does the moment the first auto-load claim is waiting
/// on its pitch detection.
bool g_supersedeFired = false;

/// The claim's counts when a leg acted.
int32_t g_giveUpsBefore = 0;
int32_t g_cancelsBefore = 0;
int32_t g_finishesBefore = 0;

const char* legName(Leg leg) {
	switch (leg) {
	case Leg::Synth:
		return "synth";
	case Leg::WaveTable:
		return "wavetable";
	case Leg::Fallback:
		return "fallback";
	case Leg::WaveTableOsc2:
		return "wavetable-osc2";
	case Leg::FallbackOsc2:
		return "fallback-osc2";
	case Leg::Gate:
		return "gate";
	case Leg::Stall:
		return "stall";
	case Leg::Supersede:
		return "supersede";
	case Leg::SupersedeLoading:
		return "supersede-loading";
	case Leg::CancelLoading:
		return "cancel-loading";
	case Leg::Kit:
		return "kit";
	case Leg::AudioClip:
		return "audioclip";
	case Leg::ShellSlice:
		return "shell-slice";
	case Leg::ShellSliceManual:
		return "shell-slice-manual";
	case Leg::ShellSliceWavetable:
		return "shell-slice-wavetable";
	case Leg::ShellSliceBack:
		return "shell-slice-back";
	case Leg::ShellSliceFail:
		return "shell-slice-fail";
	case Leg::RandomizeOne:
		return "randomize-one";
	case Leg::RandomizeAll:
		return "randomize-all";
	case Leg::RandomizeGate:
		return "randomize-gate";
	case Leg::ImportKit:
		return "import-kit";
	case Leg::ImportMulti:
		return "import-multi";
	case Leg::ImportSkips:
		return "import-skips";
	case Leg::ImportGate:
		return "import-gate";
	case Leg::ImportEmpty:
		return "import-empty";
	case Leg::ImportStall:
		return "import-stall";
	case Leg::RandomizeStall:
		return "randomize-stall";
	case Leg::RandomizeCancelScan:
		return "randomize-cancelscan";
	case Leg::WaveTableResident:
		return "wavetable-resident";
	case Leg::WaveTableConverted:
		return "wavetable-converted";
	case Leg::Pitch:
		return "pitch";
	case Leg::PitchStall:
		return "pitch-stall";
	case Leg::Done:
		return "done";
	}
	return "?";
}

bool setupFailed(const char* leg, const char* what) {
	g_report.fail("SETUP leg=%s %s", leg, what);
	return false;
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

/// @return What an import leg's undo must give back: for the kit, each drum's name and each clip row's drum; for the
///         synth, its oscillator type and each range's file.
std::string importShape() {
	std::string out;
	if (g_leg == Leg::ImportKit && g_importKitClip != nullptr) {
		auto* kit = static_cast<Kit*>(g_importKitClip->output);
		int32_t n = 0;
		for (Drum* drum = kit->drum_at(n); drum != nullptr; drum = kit->drum_at(++n)) {
			out += std::string{drum->getDrumName()} + ",";
		}
		out += "|";
		for (const NoteRow& row : static_cast<InstrumentClip*>(g_importKitClip)->noteRows) {
			out += row.drum != nullptr ? std::string{row.drum->getDrumName()} + "," : std::string{"-,"};
		}
	}
	else if (g_leg == Leg::ImportMulti && g_importSynthClip != nullptr) {
		auto* synth = static_cast<SoundInstrument*>(g_importSynthClip->output);
		out += std::to_string(static_cast<int>(synth->oscType(0))) + "|";
		SourceResources& source = synth->sourceResources[0];
		for (int32_t i = 0; i < std::ssize(source.ranges); i++) {
			out += static_cast<MultisampleRange*>(source.ranges.getElement(i))->sampleHolder.filePath + ",";
		}
	}
	return out;
}

/// The newest undo step's serial, and importShape(), as an import leg's browser opened.
uint32_t g_importStepMark = 0;
std::string g_importShapeBefore;

/// @brief The import is one undo step since its browser opened, and one undo gives back what it changed; a redo
///        puts it back for the legs after.
void checkImportUndo() {
	int32_t steps = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		steps += step->serial > g_importStepMark ? 1 : 0;
	}
	const std::string after = importShape();
	const bool reverted = actionLogger.revert(BEFORE, false, false);
	const bool undone = reverted && importShape() == g_importShapeBefore;
	const bool redone = reverted && actionLogger.revert(AFTER, false, false) && importShape() == after;
	printf("CLAIM-UNDO leg=%s steps=%d undone=%d redone=%d\n", legName(g_leg), steps, undone ? 1 : 0, redone ? 1 : 0);
	if (steps != 1 || !undone || !redone) {
		g_report.fail("CLAIM-UNDO leg=%s the import was not one undo step whose undo gives back the %s as it was, "
		              "and whose redo the import",
		              legName(g_leg), g_leg == Leg::ImportKit ? "kit" : "synth");
	}
}

/// The serial of the older step the Synth and AudioClip legs' visits open after; 0 when none could open.
uint32_t g_olderStep = 0;
/// The AudioClip leg's clip length before its claim.
int32_t g_audioLengthBefore = 0;

/// @return How many undo steps opened after the one numbered @p serial, and whether that one is still logged.
std::pair<int, bool> stepsSince(uint32_t serial) {
	int newer = 0;
	bool kept = false;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		newer += step->serial > serial ? 1 : 0;
		kept = kept || step->serial == serial;
	}
	return {newer, kept};
}

/// @return The file the song's record names for @p clip, which a save writes.
std::string recordedSample(const AudioClip& clip) {
	const deluge::project::DocAudioClip* record = currentSong->project.audio_clip_structure.find(clip.id());
	return record != nullptr ? record->file_path : std::string{"<none>"};
}

/// @brief The claim is one step after an older one, which stays; its undo gives back the old sample (the record a save
///        writes, and the clip's) and length, and its redo the new.
void checkAudioClipUndo(AudioClip& clip) {
	const auto [steps, olderKept] = stepsSince(g_olderStep);
	const int32_t lengthAfter = clip.loopLength();
	const bool reverted = actionLogger.revert(BEFORE, false, false);
	const bool undone = reverted && recordedSample(clip) == kStereoSample && clip.sampleHolder.filePath == kStereoSample
	                    && clip.loopLength() == g_audioLengthBefore;
	const bool redone = reverted && actionLogger.revert(AFTER, false, false) && recordedSample(clip) == kClipSample
	                    && clip.sampleHolder.filePath == kClipSample && clip.loopLength() == lengthAfter;
	printf("SC-AUDIOCLIP-UNDO steps=%d olderKept=%d undone=%d redone=%d lengthBefore=%d lengthAfter=%d\n", steps,
	       olderKept ? 1 : 0, undone ? 1 : 0, redone ? 1 : 0, g_audioLengthBefore, lengthAfter);
	if (g_olderStep == 0 || steps != 1 || !olderKept || !undone || !redone) {
		g_report.fail("AUDIOCLIP-UNDO the audio clip's claim was not one step after the older ones, which stay, whose "
		              "undo gives back the old sample and length and whose redo the new");
	}
}

ImportMark markImport() {
	return {deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::SampleLoad)};
}

RandomizeMark markRandomize() {
	return {deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::SampleLoad)};
}

TierMark markTier() {
	return {deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::SampleLoad)};
}

/// SC-TIER: since the leg acted, no sample may have been read from the card on the interaction tier.
void checkTier() {
	const TierMark now = markTier();
	const int32_t sampleIo = now.sampleIo - g_tierMark.sampleIo;
	printf("SC-TIER leg=%s sampleIo=%d\n", legName(g_leg), sampleIo);
	if (sampleIo != 0) {
		g_report.fail("TIER leg=%s %d sample read(s) went to the card on the interaction tier", legName(g_leg),
		              sampleIo);
	}
}

AudioFileHolder* firstHolder(Sound& sound, int32_t s) {
	MultiRange* range = sound.getOrCreateFirstRange(s);
	return (range != nullptr) ? range->getAudioFileHolder() : nullptr;
}

int32_t g_pitchTicksBefore = 0;
int32_t g_pitchGiveUpsBefore = 0;

/// Arm a pitch leg: the streaming loader held for @p holdMs, the synth's transpose set to the sentinel, the claim's
/// pitch counts marked.
void armPitchLeg(uint32_t holdMs) {
	deluge_streaming_set_fill_latency_ms(holdMs);
	if (AudioFileHolder* holder = firstHolder(*g_synth, 0); holder != nullptr) {
		static_cast<SampleHolderForVoice*>(holder)->transpose = kTransposeSentinel;
	}
	g_pitchTicksBefore = deluge::storage::browse::sampleClaim.pitchScanTicks();
	g_pitchGiveUpsBefore = deluge::storage::browse::sampleClaim.pitchGiveUps();
}

// ── Fixture construction ─────────────────────────────────────────────────────

/// A sample drum, the way the slicer builds one, added to @p kit.
SoundDrum* addSampleDrum(Kit& kit, const char* name, const char* samplePath) {
	ParamManagerForTimeline paramManager;
	if (paramManager.setupWithPatching() != Error::NONE) {
		setupFailed("kit", "a drum's ParamManager could not be set up");
		return nullptr;
	}
	void* memory = deluge::memory::alloc_fast(sizeof(SoundDrum));
	if (memory == nullptr) {
		setupFailed("kit", "no memory for a drum");
		return nullptr;
	}
	auto* drum = new (memory) SoundDrum();
	Sound::initParams(&paramManager);
	kit.addDrum(drum);
	drum->setName(name);
	drum->setupAsSample(&paramManager);
	deluge::test::setOscType(*drum, 0, OscType::Sample);
	AudioFileHolder* holder = firstHolder(*drum, 0);
	if (holder == nullptr) {
		setupFailed("kit", "a drum has no sample range");
		return nullptr;
	}
	holder->filePath = samplePath;
	// The fixture stands in for a claim, and records the drum's ranges as a claim does.
	deluge::edits::recordRanges(*drum, 0);
	deluge::bridge::hold_params(drum, nullptr, &paramManager, true);
	return drum;
}

/// The one-drum kit preset, written through the firmware serialiser. The kit is leaked: it is never added to the song.
/// Write a kit preset of @p count drums to @p path through the firmware's own serialiser, each drum named and
/// pointed at a sample by @p drums.
struct KitPresetDrum {
	const char* name;
	const char* samplePath;
};
bool writeKitPreset(const char* path, const KitPresetDrum* drums, int32_t count) {
	ParamManagerForTimeline kitParams;
	Instrument* kitBase = StorageManager::createNewInstrument(OutputType::KIT, &kitParams);
	if (kitBase == nullptr) {
		return setupFailed("kit", "no kit for the preset");
	}
	auto* kit = static_cast<Kit*>(kitBase);
	deluge::bridge::hold_params(*kit, nullptr, &kitParams, true);
	for (int32_t i = 0; i < count; i++) {
		if (addSampleDrum(*kit, drums[i].name, drums[i].samplePath) == nullptr) {
			return false;
		}
	}
	Error error = StorageManager::createXMLFile(path, smSerializer, /*mayOverwrite=*/true, /*displayErrors=*/false);
	if (error != Error::NONE) {
		return setupFailed("kit", "the kit preset file could not be created");
	}
	kit->writeToFile(nullptr, currentSong);
	error = GetSerializer().closeFileAfterWriting(path, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n", "\n</kit>\n");
	return error == Error::NONE || setupFailed("kit", "the kit preset file could not be closed");
}

/// A blank synth preset, written through the firmware's own new-synth and save paths (never hand-written: a
/// content-empty preset corrupts the heap on the load that rejects it). The synth is leaked: it is never added to the
/// song.
bool writeSynthPreset(const char* path) {
	ParamManagerForTimeline paramManager;
	Instrument* instrument = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
	if (instrument == nullptr) {
		return setupFailed("import-multi", "no synth for the preset");
	}
	static_cast<SoundInstrument*>(instrument)->setupAsBlankSynth(&paramManager, false);
	deluge::bridge::hold_params(*instrument, nullptr, &paramManager, true);
	Error error = StorageManager::createXMLFile(path, smSerializer, /*mayOverwrite=*/true, /*displayErrors=*/false);
	if (error != Error::NONE) {
		return setupFailed("import-multi", "the synth preset file could not be created");
	}
	instrument->writeToFile(nullptr, currentSong);
	error = GetSerializer().closeFileAfterWriting(path, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n", "\n</sound>\n");
	return error == Error::NONE || setupFailed("import-multi", "the synth preset file could not be closed");
}

// ── Driving the browser ──────────────────────────────────────────────────────

using deluge::harness::browserOnTop;
using deluge::harness::guestBack;
using deluge::harness::guestClose;
using deluge::harness::guestLongPressSelect;
using deluge::harness::guestPickOption;
using deluge::harness::guestSelect;
using deluge::harness::guestSelectedName;
using deluge::harness::guestSelectedPath;
using deluge::harness::guestTick;
using deluge::harness::guestTop;

/// Tick the guest while a browser listing runs, and say whether it still is.
bool listingBusy() {
	guestTick();
	return deluge::ui::scenes::browser::browser_scene().listing_in_flight();
}

/// End a pad slide the browser started (a preview's entry animation), as its last step would; headless, the clock
/// that steps it does not run, and until it ends the browser refuses a press.
void finishScroll() {
	deluge::ui::scenes::browser::BrowserScene& browser = deluge::ui::scenes::browser::browser_scene();
	const bool sliding = browser.sliding();
	browser.finish_slide();
	printf("SC-PROBE leg=%s scroll sliding=%d\n", legName(g_leg), sliding ? 1 : 0);
}

/// Make @p clip current under @p rootUI alone, with @p drum selected when one is given; a guest a leg before left open
/// is closed first, as its user would close it.
void frontClip(const char* leg, Clip* clip, deluge::ports::view::RootKind rootUI, SoundDrum* drum) {
	guestClose();
	currentSong->setCurrentClip(clip);
	deluge::app::change_root(rootUI);
	if (drum != nullptr) {
		// Selecting a drum is refused while the sound editor or the browser is the current UI, so it happens here, with
		// only the clip view open, as a user auditions a row before opening its file selector.
		auto* kit = static_cast<Kit*>(clip->output);
		static_cast<InstrumentClip*>(clip)->affectEntire = false;
		deluge::ports::select_drum(drum, /*shouldRedrawStuff=*/false, kit, /*shouldSendMidiFeedback=*/false);
		printf("SC-PROBE leg=%s rootOnTop=%d selected=%d\n", leg,
		       deluge::ui::scenes::spec::app_current_is(rootUI) ? 1 : 0, kit->selected_drum() == drum ? 1 : 0);
	}
}

/// Make @p clip current under @p rootUI and open the menu on its first source's file selector, whose hook pushes the
/// browser: the gesture a user makes to pick a sample. The browser opens beside the file the source holds, or the
/// last one loaded; the leg's Select step brings it to the leg's item from there.
bool openBrowser(const char* leg, Clip* clip, deluge::ports::view::RootKind rootUI, SoundDrum* drum = nullptr) {
	frontClip(leg, clip, rootUI, drum);
	const bool opened = deluge::gui::ui::openMenu(clip, /*sourceIndex=*/0, /*performanceView=*/false,
	                                              /*sessionOrArrangerRoot=*/false, /*sessionViewRoot=*/false,
	                                              /*kitGlobalFx=*/false, deluge::gui::ui::MenuNode::Osc0FileSelector);
	for (int32_t t = 0; opened && t < 16 && !browserOnTop(); t++) {
		guestTick();
		if (t > 0 && guestTop(deluge::ui::scenes::menu::kMenuSceneKind)) {
			// A sound with several ranges sends its file selector to the range menu first; a user picks a range
			// there before the browser opens, and the browser reads the range it opens on: the first row, range 0.
			guestSelect();
			printf("SC-PROBE leg=%s rangePicked=0\n", leg);
		}
	}
	printf("SC-SETUP leg=%s opened=%d browserOnTop=%d\n", leg, opened ? 1 : 0, browserOnTop() ? 1 : 0);
	if (browserOnTop()) {
		g_listingTier.open();
	}
	return browserOnTop() || setupFailed(leg, "the sample browser could not be opened");
}

/// The sample the browser's preview holds once its load has landed, or null while it loads or holds none.
Sample* previewedSample() {
	if (deluge::ports::shellPreviewer().pending()) {
		return nullptr;
	}
	SourceResources& source = AudioEngine::sampleForPreview->sourceResources[0];
	if (source.ranges.empty()) {
		return nullptr;
	}
	AudioFile* file = static_cast<MultisampleRange*>(source.ranges.getElement(0))->sampleHolder.audioFile;
	return (file != nullptr && file->type == AudioFileType::SAMPLE) ? static_cast<Sample*>(file) : nullptr;
}

/// The preview plays the sample sound it was set up as: its render reads the config its state derives, whose
/// oscillators play samples with smooth interpolation (a sample sound's), not a config left at the render's defaults.
void checkPreviewPlays() {
	const Sound& preview = *AudioEngine::sampleForPreview;
	const deluge::instruments::classic::SoundState& state = preview.state();
	const bool derived = preview.config() == deluge::instruments::classic::DelugeSynth::derive(state);
	const deluge::instruments::classic::audio::voicing::SourceConfig& osc = preview.config().sources[0];
	if (!derived
	    || deluge::instruments::classic::source_type(state, deluge::instruments::classic::SourceId::A)
	           != OscType::Sample
	    || osc.interpolation_mode != InterpolationMode::Smooth) {
		g_report.fail("PREVIEW leg=%s the preview does not play its sample sound's config (derived=%d smooth=%d)",
		              legName(g_leg), derived ? 1 : 0, osc.interpolation_mode == InterpolationMode::Smooth ? 1 : 0);
	}
}

/// Remember every randomizer row's path, so a row the gesture must leave alone can be shown to still hold it.
void recordRandomizeRows() {
	int32_t index = 0;
	for (Drum* drum = static_cast<Kit*>(g_kitClip->output)->drum_at(index);
	     drum != nullptr && index < kRandomizeDrumCount;
	     drum = static_cast<Kit*>(g_kitClip->output)->drum_at(++index)) {
		AudioFileHolder* holder = firstHolder(*static_cast<SoundDrum*>(drum), 0);
		g_randomizeRowPaths[index] = (holder != nullptr) ? holder->filePath : "";
	}
}

SoundDrum* kitDrum() {
	if (g_kitClip == nullptr || g_kitClip->output == nullptr || g_kitClip->output->type != OutputType::KIT) {
		return nullptr;
	}
	Drum* drum = static_cast<Kit*>(g_kitClip->output)->drum_at(0);
	return (drum != nullptr && drum->type == DrumType::SOUND) ? static_cast<SoundDrum*>(drum) : nullptr;
}

/// How many holders keep the sample at @p path loaded, or -1 when it is not resident.
extern "C" uint64_t deluge_sim_card_reads(void);

/// The kit row undo's sample, read in after the undo (checkKitUndoLoad), and the ticks it has waited.
struct KitUndoLoad {
	std::string path;
	int32_t ticks;
};
std::optional<KitUndoLoad> g_kitUndoLoad;
constexpr int32_t kMaxKitUndoLoadTicks = 2000;

int64_t leasesOn(const std::string& path) {
	for (AudioFile* file : audioFileManager.audioFiles) {
		if (file != nullptr && file->filePath == path) {
			return file->leaseCount();
		}
	}
	return -1;
}

/// The kit drum's row removed in one step, then undone: while the step names the row the history leases none of its
/// sample (the step holds the drum's records, not the drum), and the undo's drum, rebuilt from them, leases it again.
void checkKitRowUndoLeases(SoundDrum& drum, const std::string path) { // a copy: the drum goes, and its holder
	// From the clip view, where a kit-row gesture opens its step
	guestClose();
	currentSong->setCurrentClip(g_kitClip);
	deluge::app::change_root(deluge::ui::scenes::root_kind::kInstrumentClip);
	auto& kit = *static_cast<Kit*>(g_kitClip->output);
	auto& clip = *static_cast<InstrumentClip*>(g_kitClip);
	const deluge::project::KitRowId row{*drum.id()};
	const int64_t before = leasesOn(path);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	Action* step = nullptr;
	const deluge::edits::StepOpening opening{.type = ActionType::KIT_ROW_EDIT, .addition = ActionAddition::NOT_ALLOWED};
	Error error = Error::NONE;
	for (NoteRow& noteRow : clip.noteRows) {
		if (noteRow.drum != &drum || !noteRow.row_id()) {
			continue;
		}
		deluge::edits::SetNoteRowKitRow unlink{deluge::project::ClipId{clip.id()}, *noteRow.row_id(), std::nullopt};
		error = step == nullptr ? deluge::edits::apply(ctx, unlink, opening, &step)
		                        : deluge::edits::apply(ctx, unlink, step);
	}
	deluge::edits::RemoveKitRow remove{deluge::project::TrackId{*kit.id()}, row};
	if (error == Error::NONE) {
		error = step == nullptr ? deluge::edits::apply(ctx, remove, opening, &step)
		                        : deluge::edits::apply(ctx, remove, step);
	}
	AudioEngine::awaitRetired(); // the retired drum freed, as the render lets go of it
	const int64_t held = leasesOn(path);
	// Nothing leases the sample now: memory pressure may take it, as here, before the user undoes
	(void)audioFileManager.releaseUnleasedAudioFiles();
	const bool evicted = leasesOn(path) < 0;
	const uint64_t readsBefore = deluge_sim_card_reads();
	(void)actionLogger.revert(BEFORE, false, false);
	const uint64_t revertReads = deluge_sim_card_reads() - readsBefore;
	const bool rebuilt = kit.drumWithId(std::to_underlying(row)) != nullptr;
	// The rebuilt drum plays once its sample is read in after the undo, by the reversion's job: checked in the ticks
	// that follow (checkKitUndoLoad)
	const bool owed = deluge::model::rebuiltSampleLoads.pending();
	printf("SC-KIT-UNDO removed=%d leasesBefore=%lld leasesHeld=%lld evicted=%d revertReads=%llu rebuilt=%d owed=%d\n",
	       error == Error::NONE ? 1 : 0, static_cast<long long>(before), static_cast<long long>(held), evicted ? 1 : 0,
	       static_cast<unsigned long long>(revertReads), rebuilt ? 1 : 0, owed ? 1 : 0);
	if (error != Error::NONE) {
		g_report.fail("KIT-UNDO the row's removal was refused");
	}
	else if (held >= before) {
		g_report.fail("KIT-UNDO the history keeps a lease on a removed row's sample");
	}
	else if (!evicted) {
		g_report.fail("KIT-UNDO the removed row's sample stayed in memory, so the undo's card reads go unseen");
	}
	else if (revertReads != 0) {
		g_report.fail("KIT-UNDO the undo read the card: it waits on it rather than loading the sample after");
	}
	else if (!rebuilt) {
		g_report.fail("KIT-UNDO the undo did not rebuild the row's drum");
	}
	else if (!owed) {
		g_report.fail("KIT-UNDO the undo left the rebuilt drum's sample unread, and nothing to read it in after");
	}
	else {
		g_kitUndoLoad = {.path = path, .ticks = 0};
	}
}

/// The ticks after the kit row's undo: the rebuilt drum's sample, read in after it, leases its file.
/// @return Whether the check still waits, holding the legs back.
bool checkKitUndoLoad() {
	if (!g_kitUndoLoad) {
		return false;
	}
	const int64_t leases = leasesOn(g_kitUndoLoad->path);
	if (leases <= 0 && ++g_kitUndoLoad->ticks < kMaxKitUndoLoadTicks) {
		return true;
	}
	printf("SC-KIT-UNDO-LOAD leases=%lld ticks=%d\n", static_cast<long long>(leases), g_kitUndoLoad->ticks);
	if (leases <= 0) {
		g_report.fail("KIT-UNDO-LOAD the rebuilt drum's sample was never read in after the undo");
	}
	g_kitUndoLoad.reset();
	return false;
}

/// A take attached to the synth's oscillator 1, or a kit drum's (SC-TAKE-UNDO), then its eviction legs (SC-TAKE-EVICT):
/// each sample out of memory before the reversion that binds it again, which reads nothing from the card and loads it
/// after.
constexpr const char* kTakeSample = kStereoSample;
/// A kit drum's take: a file no leg before the kit's holds (the stereo sample the fallback legs bind stays leased).
constexpr const char* kDrumTakeSample = kSliceSample;
enum class TakeStage : uint8_t { Idle, RedoLoad, UndoLoad };
struct TakeEvict {
	TakeStage stage{TakeStage::Idle};
	Sound* sound{nullptr};    ///< what the take was attached to
	SoundDrum* drum{nullptr}; ///< the kit drum it was, whose row's undo leases check follows, or none
	std::string take_path;
	std::string old_path;
	int32_t ticks{0};
	bool redone{false};
	uint64_t reads{0};
};
TakeEvict g_takeEvict;
constexpr int32_t kMaxTakeLoadTicks = 2000;

/// @return Whether @p sound's oscillator 1 range 0 holds the sample at @p path, bound.
bool takeBound(Sound& sound, const std::string& path) {
	AudioFileHolder* holder = firstHolder(sound, 0);
	return holder != nullptr && holder->audioFile != nullptr && holder->filePath == path
	       && holder->audioFile->filePath == path;
}

/// @return The sample at @p path out of memory, leased by nothing: whether it went.
bool evict(const std::string& path) {
	(void)audioFileManager.releaseUnleasedAudioFiles();
	return leasesOn(path) < 0;
}

/// The take attached to @p sound (the synth, or the kit drum @p drum) through the recorder's request, then undone,
/// redone and undone: the undo binds the old sample again and the redo the take, as records the engine follows. Then
/// the eviction legs, in the ticks after.
void checkTakeUndo(Sound& sound, deluge::project::SlotAddress slot, SoundDrum* drum = nullptr) {
	const char* const on = drum != nullptr ? "drum" : "synth";
	AudioFileHolder* holder = firstHolder(sound, 0);
	const std::string old_path = holder != nullptr ? holder->filePath : std::string{};
	std::string take_path{drum != nullptr ? kDrumTakeSample : kTakeSample};
	Error error = Error::NONE;
	AudioFile* take = audioFileManager.getAudioFileFromFilename(take_path, true, &error, AudioFileType::SAMPLE);
	const bool attached =
	    take != nullptr && deluge::ports::host_ports().sound_writes->attach_recording(slot, 0, 0, take_path);
	const bool took = attached && takeBound(sound, take_path);
	(void)actionLogger.revert(BEFORE, false, false);
	holder = firstHolder(sound, 0);
	const std::string undone_path = holder != nullptr ? holder->filePath : std::string{};
	const bool back = takeBound(sound, old_path);
	(void)actionLogger.revert(AFTER, false, false);
	const bool redo = takeBound(sound, take_path);
	(void)actionLogger.revert(BEFORE, false, false);
	printf("SC-TAKE-UNDO on=%s attached=%d path=%s sound=%d redo=%d\n", on, took ? 1 : 0, undone_path.c_str(),
	       back ? 1 : 0, redo ? 1 : 0);
	if (!took) {
		g_report.fail("TAKE-UNDO the take was not attached to the sound's oscillator");
		return;
	}
	if (undone_path != old_path || !back || !redo) {
		g_report.fail("TAKE-UNDO the attach's undo did not give back the sample the oscillator had, or its redo the "
		              "take");
		return;
	}
	// The take, undone, is leased by nothing: out of memory before the redo binds it again
	const bool gone = evict(take_path);
	const uint64_t before = deluge_sim_card_reads();
	(void)actionLogger.revert(AFTER, false, false);
	g_takeEvict = {.stage = TakeStage::RedoLoad,
	               .sound = &sound,
	               .drum = drum,
	               .take_path = take_path,
	               .old_path = old_path,
	               .reads = deluge_sim_card_reads() - before};
	if (!gone) {
		g_report.fail("TAKE-EVICT the undone take stayed in memory, so the redo's load goes unseen");
		g_takeEvict.stage = TakeStage::Idle;
	}
}

/// The ticks after the take's eviction legs: the redo's take, then the undo's old sample, each read in after it.
/// @return Whether the check still waits, holding the legs back.
bool checkTakeEvict() {
	switch (g_takeEvict.stage) {
	case TakeStage::Idle:
		return false;
	case TakeStage::RedoLoad: {
		const bool bound = takeBound(*g_takeEvict.sound, g_takeEvict.take_path);
		if (!bound && ++g_takeEvict.ticks < kMaxTakeLoadTicks) {
			return true;
		}
		g_takeEvict.redone = bound;
		// The old sample, the redo done, is leased by nothing: out of memory before the undo binds it again
		const bool gone = evict(g_takeEvict.old_path);
		const uint64_t before = deluge_sim_card_reads();
		(void)actionLogger.revert(BEFORE, false, false);
		g_takeEvict.reads += deluge_sim_card_reads() - before;
		if (!gone) {
			g_report.fail("TAKE-EVICT the old sample stayed in memory, so the undo's load goes unseen");
		}
		g_takeEvict.stage = TakeStage::UndoLoad;
		g_takeEvict.ticks = 0;
		return true;
	}
	case TakeStage::UndoLoad: {
		const bool bound = takeBound(*g_takeEvict.sound, g_takeEvict.old_path);
		if (!bound && ++g_takeEvict.ticks < kMaxTakeLoadTicks) {
			return true;
		}
		printf("SC-TAKE-EVICT on=%s undone=%d redone=%d revertReads=%llu\n",
		       g_takeEvict.drum != nullptr ? "drum" : "synth", bound ? 1 : 0, g_takeEvict.redone ? 1 : 0,
		       static_cast<unsigned long long>(g_takeEvict.reads));
		if (!bound || !g_takeEvict.redone) {
			g_report.fail("TAKE-EVICT a sample out of memory was never read in after the undo or redo that binds it");
		}
		else if (g_takeEvict.reads != 0) {
			g_report.fail("TAKE-EVICT the undo or redo read the card: it waits on it rather than loading after");
		}
		(void)audioFileManager.releaseUnleasedAudioFiles(); // the take out of memory, as the legs after expect it
		g_takeEvict.stage = TakeStage::Idle;
		if (SoundDrum* const drum = std::exchange(g_takeEvict.drum, nullptr); drum != nullptr && bound) {
			checkKitRowUndoLeases(*drum, g_takeEvict.old_path); // the kit leg's own check, the take's legs done
			return true;
		}
		return false;
	}
	}
	return false;
}

/// The randomizer kit's clip current under the clip view, with @p drum selected when one is given. No browser: the
/// gesture is a pad press in the clip view itself.
bool openRandomizeLeg(const char* leg, SoundDrum* drum) {
	if (g_kitClip == nullptr || g_kitClip->output == nullptr || g_kitClip->output->type != OutputType::KIT) {
		return setupFailed(leg, "the randomizer kit clip is missing");
	}
	guestClose();
	currentSong->setCurrentClip(g_kitClip);
	deluge::app::change_root(deluge::ui::scenes::root_kind::kInstrumentClip);
	auto* kit = static_cast<Kit*>(g_kitClip->output);
	static_cast<InstrumentClip*>(g_kitClip)->affectEntire = false;
	if (drum != nullptr) {
		deluge::ports::select_drum(drum, /*shouldRedrawStuff=*/false, kit, /*shouldSendMidiFeedback=*/false);
	}
	const bool onTop = deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kInstrumentClip);
	printf("SC-SETUP leg=%s clipViewOnTop=%d selected=%d mode=%d\n", leg, onTop ? 1 : 0,
	       (drum != nullptr && kit->selected_drum() == drum) ? 1 : 0,
	       static_cast<int>(deluge::ports::view::gestures().bits()));
	return onTop || setupFailed(leg, "the clip view could not be made current");
}

/// The kit clip current, its first drum selected, and the browser opened on that drum.
bool openBrowserOnKitDrum(const char* leg) {
	SoundDrum* drum = kitDrum();
	if (drum == nullptr) {
		return setupFailed(leg, "the kit clip has no sound drum");
	}
	return openBrowser(leg, g_kitClip, deluge::ui::scenes::root_kind::kInstrumentClip, drum);
}

/// The boot song's synth clip current, its first oscillator set to @p osc, and the browser opened on it.
bool openBrowserOnSynth(const char* leg, OscType osc) {
	for (Output* output = currentSong->live.media.first_output; output != nullptr && g_synth == nullptr;
	     output = output->next) {
		if (output->type == OutputType::SYNTH) {
			g_synth = static_cast<SoundInstrument*>(output);
		}
	}
	Clip* clip = (g_synth != nullptr) ? currentSong->getClipWithOutput(g_synth) : nullptr;
	if (clip == nullptr) {
		return setupFailed(leg, "the boot song has no synth clip");
	}
	deluge::test::setOscType(*g_synth, 0, osc);
	return openBrowser(leg, clip, deluge::ui::scenes::root_kind::kInstrumentClip);
}

/// Oscillator 2's type before its legs, put back after them so the legs after see the boot synth as it was.
std::string g_osc2TypeBefore;

/// Oscillator 2 of the boot synth on @p clip, as the menu's resolved sound target names it (`resolvedFor`).
deluge::model::SoundTarget osc2Target(Clip& clip) {
	SourceResources& source = g_synth->sourceResources[1];
	return {.sound = g_synth,
	        .mod = g_synth,
	        .params = &clip.paramManager,
	        .arp = &static_cast<InstrumentClip&>(clip).arpSettings,
	        .range = g_synth->getOrCreateFirstRange(1),
	        .rangeIndex = 0,
	        .sourceIndex = 1,
	        .source = &source,
	        .clip_screen = deluge::ports::view::root().clip_minder};
}

/// The boot synth's clip current under the clip view; for the wavetable leg, oscillator 2 a sample oscillator first,
/// as oscillator 1 is for its own.
bool openOsc2Claim() {
	Clip* clip = (g_synth != nullptr) ? currentSong->getClipWithOutput(g_synth) : nullptr;
	if (clip == nullptr) {
		return setupFailed(legName(g_leg), "the boot song has no synth clip");
	}
	frontClip(legName(g_leg), clip, deluge::ui::scenes::root_kind::kInstrumentClip, nullptr);
	if (g_leg == Leg::WaveTableOsc2) {
		g_osc2TypeBefore = std::string{deluge::instruments::classic::to_string(g_synth->oscType(1))};
		deluge::edits::settingFor(*g_synth, "osc2/type", deluge::serialization::Value::make_text("sample"));
	}
	return true;
}

/// @p target named as a preset file names a knob: the param, then a cable's sources after `<`.
std::string knobName(const deluge::modulation::KnobTarget& target) {
	const deluge::instruments::classic::patch::CableTarget word = deluge::modulation::knobWord(target);
	std::string name = deluge::modulation::params::paramNameForFile(deluge::modulation::params::Kind::UnpatchedSound,
	                                                                word.param_index());
	if (!word.is_param()) {
		name += std::string{"<"} + sourceToString(word.top_source());
		if (word.has_second_source()) {
			name += std::string{"+"} + sourceToString(word.second_source_from_top());
		}
	}
	return name;
}

/// Whether @p sound's controls record holds what its engine knobs hold.
bool recordMatches(Sound& sound) {
	const std::optional<deluge::project::ControlsAddress> address = deluge::bridge::controlsAddressOf(sound);
	const std::vector<deluge::project::ControllerMapping>* record =
	    address ? currentSong->project.controls(*address) : nullptr;
	return record != nullptr && *record == deluge::bridge::controlsOf(sound);
}

/// The boot synth's mod button 7 after a wavetable claim or its undoing: its knobs, recorded from the claim
/// (`SampleClaim::stepDecideWavetable`, `SampleClaim::removeWaveTableKnobs`), the record equal to them, and the knob
/// mode the claim left.
void checkWaveTableKnobs(std::string_view lower, std::string_view upper, int32_t mode) {
	const std::string gotLower = knobName(g_synth->modKnobs[7][0].target);
	const std::string gotUpper = knobName(g_synth->modKnobs[7][1].target);
	const int32_t gotMode = currentSong->project.output_structure.find(*g_synth->id())->mod_knob_mode;
	const bool record = recordMatches(*g_synth);
	printf("SC-LAYOUT leg=%s mod7=%s,%s mode=%d record=%d\n", legName(g_leg), gotLower.c_str(), gotUpper.c_str(),
	       gotMode, record ? 1 : 0);
	if (gotLower != lower || gotUpper != upper || gotMode != mode || !record) {
		printf("SC-LAYOUT FAIL leg=%s mod button 7 must be %.*s,%.*s in mode %d, its record equal to it\n",
		       legName(g_leg), static_cast<int>(lower.size()), lower.data(), static_cast<int>(upper.size()),
		       upper.data(), mode);
		g_report.count();
	}
}

/// Each sound row of @p kit, made from a sample (`Sound::setupAsSample`), holds the pitch adjust on mod button 6's
/// lower knob, and its record equal to its knobs.
void checkSampleRows(Kit& kit) {
	int32_t rows = 0;
	int32_t pinned = 0;
	for (Drum* drum : kit.drums()) {
		if (drum->type != DrumType::SOUND) {
			continue;
		}
		auto& sound = *static_cast<SoundDrum*>(drum);
		rows++;
		if (sound.modKnobs[6][0].target == deluge::modulation::knobParam(deluge::modulation::params::LOCAL_PITCH_ADJUST)
		    && recordMatches(sound)) {
			pinned++;
		}
	}
	printf("SC-LAYOUT leg=%s rows=%d pitchOnMod6=%d\n", legName(g_leg), rows, pinned);
	if (rows == 0 || pinned != rows) {
		printf("SC-LAYOUT FAIL leg=%s every sample row must hold the pitch adjust on mod button 6, its record equal "
		       "to its knobs\n",
		       legName(g_leg));
		g_report.count();
	}
}

// ── The legs ─────────────────────────────────────────────────────────────────

/// The conversion counters, taken before a wavetable claim so a leg reads only its own.
struct ConversionMark {
	int32_t converted;
	int32_t fromCard;
	int32_t pinned;
};
ConversionMark g_convBefore{};

ConversionMark markConversions() {
	return {audioFileManager.waveTablesConverted(), audioFileManager.waveTablesBuiltFromCard(),
	        audioFileManager.conversionPinnedClusters()};
}

ConversionMark conversionsSince(const ConversionMark& before) {
	const ConversionMark now = markConversions();
	return {now.converted - before.converted, now.fromCard - before.fromCard, now.pinned - before.pinned};
}

/// Whether every audio cluster of @p sample is resident, asking for any that is not. Pins nothing beyond the call.
bool acquireAllClusters(Sample& sample) {
	DelugeSampleGeometry geometry{};
	geometry.audio_data_start_bytes = sample.audioDataStartPosBytes;
	geometry.audio_data_length_bytes = sample.audioDataLengthBytes;
	geometry.cluster_size_bytes = static_cast<uint32_t>(Cluster::size);
	geometry.byte_depth = sample.byteDepth;
	geometry.num_channels = sample.numChannels;
	geometry.raw_data_format = static_cast<uint8_t>(sample.rawDataFormat);
	DelugeSampleSource* source = deluge_sample_source_open(deluge::audio::stream::toAbi(sample.stream()), geometry);
	if (source == nullptr) {
		return false;
	}
	const uint32_t first = sample.audioDataStartPosBytes >> Cluster::size_magnitude;
	const uint32_t last = (sample.audioDataStartPosBytes + static_cast<uint32_t>(sample.audioDataLengthBytes) - 1)
	                      >> Cluster::size_magnitude;
	bool all = true;
	for (uint32_t i = first; i <= last; i++) {
		DelugeSampleRegion region{};
		if (deluge_sample_region_acquire_ex(source, i, +1, 0, &region) != DELUGE_REGION_READY) {
			all = false;
		}
	}
	deluge_sample_source_close(source); // releases every lease the cursor took
	if (!all) {
		// A fill is queued, not run: ask the fill task for a drain, which runs between this tick and the next.
		deluge_streaming_request_drain();
	}
	return all;
}

void prepareLeg() {
	switch (g_leg) {
	case Leg::Kit:
		buildFixture([] {
			const KitPresetDrum presetDrum{.name = kKitDrumName, .samplePath = kKitPresetSample};
			if (writeKitPreset(kKitPresetPath, &presetDrum, 1)) {
				// The new-kit-track gesture, which loads kKitPresetPath.
				g_kitClip = deluge::harness::createNewInstrumentClip(OutputType::KIT, 1, kKitPresetPath);
			}
			printf("SC-PROBE leg=kit prepared kitClip=%d\n", g_kitClip != nullptr ? 1 : 0);
		});
		break;
	case Leg::AudioClip:
		buildFixture([] { g_audioClip = scenario_session::new_clip(OutputType::AUDIO, 2); });
		break;
	case Leg::RandomizeOne:
		buildFixture([] {
			// A kit of its own, whose drums all name the randomizer folder's first file: the randomizer picks from the
			// folder a drum's sample sits in, and every other fixture is outside it.
			KitPresetDrum drums[kRandomizeDrumCount];
			for (int32_t i = 0; i < kRandomizeDrumCount; i++) {
				drums[i] = {.name = kRandomizeDrums[i].name, .samplePath = kRandomizeFirstSample};
			}
			if (!writeKitPreset(kRandomizeKitPresetPath, drums, kRandomizeDrumCount)) {
				return;
			}
			g_kitClip = deluge::harness::createNewInstrumentClip(OutputType::KIT, 4, kRandomizeKitPresetPath);
			if (g_kitClip == nullptr || g_kitClip->output == nullptr || g_kitClip->output->type != OutputType::KIT) {
				setupFailed("randomize-one", "no kit clip could be created from the randomizer preset");
				return;
			}
			// The rows a user would have: notes on three, one of them muted, and one row left empty. An affect-entire
			// randomize walks unmuted rows that have notes, so only the first two are eligible.
			auto* kitClip = static_cast<InstrumentClip*>(g_kitClip);
			alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStack =
			    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, kitClip);
			int32_t drumIndex = 0;
			int32_t rowsWithNotes = 0;
			for (Drum* drum = static_cast<Kit*>(g_kitClip->output)->drum_at(drumIndex);
			     drum != nullptr && drumIndex < kRandomizeDrumCount;
			     drum = static_cast<Kit*>(g_kitClip->output)->drum_at(++drumIndex)) {
				int32_t rowIndex = 0;
				NoteRow* row = kitClip->getNoteRowForDrum(drum, &rowIndex);
				ModelStackWithNoteRow* rowStack = modelStack->addNoteRow(rowIndex, row);
				if (row == nullptr) {
					setupFailed("randomize-one", "a randomizer kit drum has no note row");
					return;
				}
				if (kRandomizeDrums[drumIndex].note) {
					if (row->attemptNoteAdd(0, 1, 64, row->getDefaultProbability(), row->getDefaultIterance(),
					                        row->getDefaultFill(rowStack), rowStack)
					    == 0) {
						setupFailed("randomize-one", "a note could not be added to a randomizer kit row");
						return;
					}
					rowsWithNotes++;
				}
				row->setMuted(kRandomizeDrums[drumIndex].muted);
			}
			// The gesture is refused outright while the community feature is off.
			runtimeFeatureSettings.set(RuntimeFeatureSettingType::DrumRandomizer, RuntimeFeatureStateToggle::On);
			printf("SC-PROBE leg=randomize-one prepared kitClip=%d drums=%d rowsWithNotes=%d feature=%d\n",
			       g_kitClip != nullptr ? 1 : 0, drumIndex, rowsWithNotes,
			       runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::DrumRandomizer) ? 1 : 0);
		});
		break;
	case Leg::RandomizeCancelScan:
		buildFixture([] {
			// The legs before this one left the first drum on the stall folder. Back to the randomizer's own folder,
			// unbound: a cancelled walk must leave both exactly as they are, so both are what the check reads.
			SoundDrum* drum = kitDrum();
			AudioFileHolder* holder = (drum != nullptr) ? firstHolder(*drum, 0) : nullptr;
			if (holder == nullptr) {
				setupFailed("randomize-cancelscan", "the randomizer kit's first drum has no holder");
				return;
			}
			holder->setAudioFile(nullptr);
			holder->filePath = kRandomizeFirstSample;
			deluge::edits::recordRanges(*drum, 0);
			drum->setName(kRandomizeDrums[0].name);
		});
		break;
	case Leg::RandomizeGate:
		buildFixture([] {
			SoundDrum* drum = kitDrum();
			AudioFileHolder* holder = (drum != nullptr) ? firstHolder(*drum, 0) : nullptr;
			if (holder == nullptr) {
				setupFailed("randomize-gate", "the randomizer kit's first drum has no holder");
				return;
			}
			holder->setAudioFile(nullptr);
			holder->filePath = kRandomizeGateSample;
			deluge::edits::recordRanges(*drum, 0);
		});
		break;
	case Leg::RandomizeStall:
		buildFixture([] {
			if (g_kitClip == nullptr || g_kitClip->output == nullptr || g_kitClip->output->type != OutputType::KIT) {
				setupFailed("randomize-stall", "the randomizer kit clip is missing");
				return;
			}
			Drum* first = static_cast<Kit*>(g_kitClip->output)->drum_at(0);
			Drum* second = static_cast<Kit*>(g_kitClip->output)->drum_at(1);
			Drum* third = static_cast<Kit*>(g_kitClip->output)->drum_at(2);
			AudioFileHolder* kept = (first != nullptr) ? firstHolder(*static_cast<SoundDrum*>(first), 0) : nullptr;
			AudioFileHolder* held = (second != nullptr) ? firstHolder(*static_cast<SoundDrum*>(second), 0) : nullptr;
			AudioFileHolder* after = (third != nullptr) ? firstHolder(*static_cast<SoundDrum*>(third), 0) : nullptr;
			NoteRow* afterRow =
			    (third != nullptr) ? static_cast<InstrumentClip*>(g_kitClip)->getNoteRowForDrum(third) : nullptr;
			if (kept == nullptr || held == nullptr || after == nullptr || afterRow == nullptr) {
				setupFailed("randomize-stall", "the randomizer kit's first three drums have no holders or rows");
				return;
			}
			kept->setAudioFile(nullptr);
			kept->filePath = kRandomizeStallKept;
			// Loaded now, before the hold: the first row's only choice is already in memory when the walk reaches it.
			const Error error =
			    kept->loadFile(/*reversed=*/false, /*manuallySelected=*/true, /*mayActuallyReadFile=*/true);
			held->setAudioFile(nullptr);
			held->filePath = kRandomizeStallSample;
			// The third row: eligible now, and pointing at the first row's file, already in memory.
			after->setAudioFile(nullptr);
			after->filePath = kRandomizeStallKept;
			const Error afterError =
			    after->loadFile(/*reversed=*/false, /*manuallySelected=*/true, /*mayActuallyReadFile=*/true);
			// The fixture stands in for three claims, and records each row's ranges as a claim does.
			for (Drum* row : {first, second, third}) {
				deluge::edits::recordRanges(*static_cast<SoundDrum*>(row), 0);
			}
			afterRow->setMuted(false);
			printf("SC-PROBE leg=randomize-stall prepared keptBound=%d error=%d afterBound=%d afterError=%d\n",
			       kept->audioFile != nullptr ? 1 : 0, static_cast<int>(error), after->audioFile != nullptr ? 1 : 0,
			       static_cast<int>(afterError));
		});
		break;
	case Leg::ImportKit:
		buildFixture([] {
			// A one-drum kit of its own: the kit menu offers "Load All" only into a kit with one drum.
			const KitPresetDrum presetDrum{.name = kImportKitDrumName, .samplePath = kKitPresetSample};
			if (writeKitPreset(kImportKitPresetPath, &presetDrum, 1)) {
				g_importKitClip = deluge::harness::createNewInstrumentClip(OutputType::KIT, 5, kImportKitPresetPath);
			}
			printf("SC-PROBE leg=import-kit prepared kitClip=%d\n", g_importKitClip != nullptr ? 1 : 0);
		});
		break;
	case Leg::ImportMulti:
		buildFixture([] {
			// A synth of its own, from a preset of its own: the multisample import replaces its source's ranges, and
			// the new-synth-track gesture loads it.
			if (writeSynthPreset(kImportSynthPresetPath)) {
				g_importSynthClip =
				    deluge::harness::createNewInstrumentClip(OutputType::SYNTH, 6, kImportSynthPresetPath);
			}
			printf("SC-PROBE leg=import-multi prepared synthClip=%d type=%d\n", g_importSynthClip != nullptr ? 1 : 0,
			       (g_importSynthClip != nullptr && g_importSynthClip->output != nullptr)
			           ? static_cast<int>(g_importSynthClip->output->type)
					   : -1);
		});
		break;
	case Leg::ImportGate:
		buildFixture([] {
			// A one-drum kit of its own: the import kit leg's kit holds three drums by now.
			const KitPresetDrum presetDrum{.name = kImportGateDrumName, .samplePath = kKitPresetSample};
			if (writeKitPreset(kImportGatePresetPath, &presetDrum, 1)) {
				g_importGateClip = deluge::harness::createNewInstrumentClip(OutputType::KIT, 7, kImportGatePresetPath);
			}
			printf("SC-PROBE leg=import-gate prepared kitClip=%d\n", g_importGateClip != nullptr ? 1 : 0);
		});
		break;
	case Leg::ImportEmpty:
		buildFixture([] {
			const KitPresetDrum presetDrum{.name = kImportEmptyDrumName, .samplePath = kKitPresetSample};
			if (writeKitPreset(kImportEmptyPresetPath, &presetDrum, 1)) {
				g_importEmptyClip =
				    deluge::harness::createNewInstrumentClip(OutputType::KIT, 8, kImportEmptyPresetPath);
			}
			printf("SC-PROBE leg=import-empty prepared kitClip=%d\n", g_importEmptyClip != nullptr ? 1 : 0);
		});
		break;
	case Leg::ImportStall:
		buildFixture([] {
			// The first and last files in memory before the hold, and the synth's ranges as the multisample leg left
			// them.
			Error error = Error::NONE;
			const char* keptPaths[2] = {kImportStallKept, kImportStallKeptLast};
			for (int32_t i = 0; i < 2; i++) {
				std::string keptPath{keptPaths[i]};
				g_imStallKept[i] = static_cast<Sample*>(
				    audioFileManager.getAudioFileFromFilename(keptPath, true, &error, AudioFileType::SAMPLE));
				g_imStallKeptLeases[i] = (g_imStallKept[i] != nullptr) ? g_imStallKept[i]->leaseCount() : 0;
			}
			g_imStallRangePaths.clear();
			if (g_importSynthClip != nullptr && g_importSynthClip->output != nullptr) {
				SourceResources& source = static_cast<SoundInstrument*>(g_importSynthClip->output)->sourceResources[0];
				for (int32_t i = 0; i < std::ssize(source.ranges); i++) {
					g_imStallRangePaths.push_back(
					    static_cast<MultisampleRange*>(source.ranges.getElement(i))->sampleHolder.filePath);
				}
			}
			printf("SC-PROBE leg=import-stall prepared kept=%d leases=%u,%u ranges=%d error=%d\n",
			       (g_imStallKept[0] != nullptr && g_imStallKept[1] != nullptr) ? 1 : 0, g_imStallKeptLeases[0],
			       g_imStallKeptLeases[1], static_cast<int>(g_imStallRangePaths.size()), static_cast<int>(error));
		});
		break;
	case Leg::ShellSlice:
	case Leg::ShellSliceManual:
	case Leg::ShellSliceWavetable:
	case Leg::ShellSliceBack:
	case Leg::ShellSliceFail:
		buildFixture([] {
			const KitPresetDrum presetDrum{.name = kKitDrumName, .samplePath = kKitPresetSample};
			if (writeKitPreset(kShellKitPresetPaths[shellKitIndex()], &presetDrum, 1)) {
				g_kitClip =
				    deluge::harness::createNewInstrumentClip(OutputType::KIT, 3, kShellKitPresetPaths[shellKitIndex()]);
			}
			printf("SC-PROBE leg=%s prepared kitClip=%d\n", legName(g_leg), g_kitClip != nullptr ? 1 : 0);
		});
		break;
	default:
		break;
	}
}

/// The kit's drums and its clip's rows before the slice legs' visit opened, and the older step it opens after.
int32_t g_sliceDrumsBefore = 0;
int32_t g_sliceRowsBefore = 0;
uint32_t g_sliceOlderStep = 0;

/// @return How many drums the kit clip's kit holds.
int32_t kitDrumCount() {
	int32_t n = 0;
	for (const Drum* drum : static_cast<Kit*>(g_kitClip->output)->drums()) {
		n += drum != nullptr ? 1 : 0;
	}
	return n;
}

/// An older step, and the sample browser's visit the slicer opens over (SLICE): what the slicer lands is the visit's.
void openSliceVisit() {
	g_sliceDrumsBefore = kitDrumCount();
	g_sliceRowsBefore = static_cast<int32_t>(std::ssize(static_cast<InstrumentClip*>(g_kitClip)->noteRows));
	Action* older = actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED);
	g_sliceOlderStep = older != nullptr ? older->serial : 0;
	actionLogger.closeAction(ActionType::MISC);
	(void)deluge::ports::open_sample_visit(ActionType::KIT_ROW_EDIT);
}

/// The landed region slice is the browser's one step after the older one, which stays; one undo gives the kit its
/// drums and rows as they were.
void checkSliceStep() {
	(void)deluge::ports::close_sample_visit(deluge::ports::SampleVisitEnd::Chosen);
	const auto [steps, olderKept] = stepsSince(g_sliceOlderStep);
	(void)actionLogger.revert(BEFORE, false, false);
	const bool undone =
	    kitDrumCount() == g_sliceDrumsBefore
	    && static_cast<int32_t>(std::ssize(static_cast<InstrumentClip*>(g_kitClip)->noteRows)) == g_sliceRowsBefore;
	const bool older =
	    actionLogger.firstAction[BEFORE] != nullptr && actionLogger.firstAction[BEFORE]->serial == g_sliceOlderStep;
	printf("SC-SLICE steps=%d undone=%d older=%d olderKept=%d\n", steps, undone ? 1 : 0, older ? 1 : 0,
	       olderKept ? 1 : 0);
	if (g_sliceOlderStep == 0 || steps != 1 || !olderKept || !undone || !older) {
		g_report.fail("SLICE the landed slice was not one step after the older one, whose undo gives the kit back");
	}
}

/// The slicer backed out of: the browser's visit, left, leaves no step.
void checkSliceBack() {
	(void)deluge::ports::close_sample_visit(deluge::ports::SampleVisitEnd::Left);
	const auto [steps, olderKept] = stepsSince(g_sliceOlderStep);
	printf("SC-SLICE-BACK zone=%d steps=%d olderKept=%d\n", g_shellBackKept ? 1 : 0, steps, olderKept ? 1 : 0);
	if (g_sliceOlderStep == 0 || steps != 0 || !olderKept) {
		g_report.fail("SLICE-BACK backing out of the slicer left a step, or lost the older one");
	}
}

bool openLeg() {
	switch (g_leg) {
	case Leg::Synth: {
		// An older step, which the visit's claim keeps
		Action* older = actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED);
		g_olderStep = older != nullptr ? older->serial : 0;
		actionLogger.closeAction(ActionType::MISC);
		return openBrowserOnSynth("synth", OscType::Sample);
	}
	case Leg::WaveTable:
		return openBrowserOnSynth("wavetable", OscType::Sample);
	case Leg::WaveTableResident:
		// Fills held briefly, so the Sample the preview leaves resident still lacks most of its clusters at the claim.
		deluge_streaming_set_fill_latency_ms(kPitchHoldMs);
		return openBrowserOnSynth("wavetable-resident", OscType::Sample);
	case Leg::WaveTableConverted:
		return openBrowserOnSynth("wavetable-converted", OscType::Sample);
	case Leg::Fallback:
		// A wavetable oscillator: the claim tries the file as a wavetable first.
		return openBrowserOnSynth("fallback", OscType::Wavetable);
	case Leg::WaveTableOsc2:
	case Leg::FallbackOsc2:
		return openOsc2Claim();
	case Leg::Gate:
		deluge_audio_load_set_latency_ms(kGateHoldMs);
		return openBrowserOnSynth("gate", OscType::Sample);
	case Leg::Stall:
		deluge_audio_load_set_latency_ms(kStallHoldMs);
		return openBrowserOnSynth("stall", OscType::Sample);
	case Leg::Supersede:
		armPitchLeg(kPitchHoldMs);
		return openBrowserOnSynth("supersede", OscType::Sample);
	case Leg::SupersedeLoading:
		armPitchLeg(kPitchHoldMs);
		return openBrowserOnSynth("supersede-loading", OscType::Sample);
	case Leg::CancelLoading:
		deluge_audio_load_set_latency_ms(kGateHoldMs);
		return openBrowserOnSynth("cancel-loading", OscType::Sample);
	case Leg::Pitch:
		armPitchLeg(kPitchHoldMs);
		return openBrowserOnSynth("pitch", OscType::Sample);
	case Leg::PitchStall:
		armPitchLeg(kPitchStallHoldMs);
		return openBrowserOnSynth("pitch-stall", OscType::Sample);
	case Leg::Kit:
		return openBrowserOnKitDrum(legName(g_leg));
	case Leg::ShellSlice:
	case Leg::ShellSliceManual:
	case Leg::ShellSliceWavetable:
	case Leg::ShellSliceBack:
	case Leg::ShellSliceFail: {
		// No browser: the slicer scene's host opens the slicer on the file itself, for the kit's first drum.
		SoundDrum* drum = kitDrum();
		if (drum == nullptr) {
			return setupFailed(legName(g_leg), "the kit clip has no sound drum");
		}
		frontClip(legName(g_leg), g_kitClip, deluge::ui::scenes::root_kind::kInstrumentClip, drum);
		if (g_leg == Leg::ShellSlice || g_leg == Leg::ShellSliceBack) {
			openSliceVisit();
		}
		return true;
	}
	case Leg::RandomizeOne:
		// The first drum, as a user selects a row before randomizing just that one.
		return openRandomizeLeg("randomize-one", kitDrum());
	case Leg::RandomizeAll:
		return openRandomizeLeg("randomize-all", nullptr);
	case Leg::RandomizeGate:
		deluge_audio_load_set_latency_ms(kGateHoldMs);
		return openRandomizeLeg("randomize-gate", kitDrum());
	case Leg::RandomizeStall:
		deluge_audio_load_set_latency_ms(kRandomizeStallHoldMs);
		return openRandomizeLeg("randomize-stall", nullptr);
	case Leg::RandomizeCancelScan:
		// The DIRECTORY channel held, not the loader: this leg never reaches a load.
		deluge_file_directory_set_latency_ms(kRandomizeCancelHoldMs);
		return openRandomizeLeg("randomize-cancelscan", kitDrum());
	case Leg::ImportKit: {
		if (g_importKitClip == nullptr || g_importKitClip->output == nullptr
		    || g_importKitClip->output->type != OutputType::KIT) {
			return setupFailed("import-kit", "no kit clip could be created from the import preset");
		}
		Drum* drum = static_cast<Kit*>(g_importKitClip->output)->drum_at(0);
		if (drum == nullptr || drum->type != DrumType::SOUND) {
			return setupFailed("import-kit", "the import kit has no sound drum");
		}
		return openBrowser("import-kit", g_importKitClip, deluge::ui::scenes::root_kind::kInstrumentClip,
		                   static_cast<SoundDrum*>(drum));
	}
	case Leg::ImportGate: {
		if (g_importGateClip == nullptr || g_importGateClip->output == nullptr
		    || g_importGateClip->output->type != OutputType::KIT) {
			return setupFailed("import-gate", "no kit clip could be created from the import gate preset");
		}
		Drum* drum = static_cast<Kit*>(g_importGateClip->output)->drum_at(0);
		if (drum == nullptr || drum->type != DrumType::SOUND) {
			return setupFailed("import-gate", "the import gate kit has no sound drum");
		}
		return openBrowser("import-gate", g_importGateClip, deluge::ui::scenes::root_kind::kInstrumentClip,
		                   static_cast<SoundDrum*>(drum));
	}
	case Leg::ImportEmpty: {
		if (g_importEmptyClip == nullptr || g_importEmptyClip->output == nullptr
		    || g_importEmptyClip->output->type != OutputType::KIT) {
			return setupFailed("import-empty", "no kit clip could be created from the empty import preset");
		}
		Drum* drum = static_cast<Kit*>(g_importEmptyClip->output)->drum_at(0);
		if (drum == nullptr || drum->type != DrumType::SOUND) {
			return setupFailed("import-empty", "the empty import kit has no sound drum");
		}
		return openBrowser("import-empty", g_importEmptyClip, deluge::ui::scenes::root_kind::kInstrumentClip,
		                   static_cast<SoundDrum*>(drum));
	}
	case Leg::ImportSkips:
		if (g_importSynthClip == nullptr || g_importSynthClip->output == nullptr) {
			return setupFailed("import-skips", "the multisample leg's synth clip is missing");
		}
		return openBrowser("import-skips", g_importSynthClip, deluge::ui::scenes::root_kind::kInstrumentClip);
	case Leg::ImportStall:
		if (g_importSynthClip == nullptr || g_importSynthClip->output == nullptr) {
			return setupFailed("import-stall", "the multisample leg's synth clip is missing");
		}
		return openBrowser("import-stall", g_importSynthClip, deluge::ui::scenes::root_kind::kInstrumentClip);
	case Leg::ImportMulti:
		if (g_importSynthClip == nullptr || g_importSynthClip->output == nullptr
		    || g_importSynthClip->output->type != OutputType::SYNTH) {
			return setupFailed("import-multi", "no synth clip could be created");
		}
		// A wavetable oscillator: the import makes it a sample one, and finds the range it fills again.
		deluge::test::setOscType(*static_cast<SoundInstrument*>(g_importSynthClip->output), 0, OscType::Wavetable);
		return openBrowser("import-multi", g_importSynthClip, deluge::ui::scenes::root_kind::kInstrumentClip);
	case Leg::AudioClip: {
		if (g_audioClip == nullptr || g_audioClip->type != ClipType::AUDIO) {
			return setupFailed("audioclip", "no audio clip could be created");
		}
		// An older step, and a sample the claim replaces, which its undo gives back
		Action* older = actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED);
		g_olderStep = older != nullptr ? older->serial : 0;
		actionLogger.closeAction(ActionType::MISC);
		auto* clip = static_cast<AudioClip*>(g_audioClip);
		clip->setSampleFilePath(kStereoSample);
		g_audioLengthBefore = clip->loopLength();
		return openBrowser("audioclip", g_audioClip, deluge::ui::scenes::root_kind::kAudioClip);
	}
	case Leg::Done:
		break;
	}
	return false;
}

const char* legFile() {
	switch (g_leg) {
	case Leg::Synth:
		return kSynthSample;
	case Leg::WaveTable:
		return kCycleSample;
	case Leg::WaveTableResident:
		return kResidentWaveTableSample;
	case Leg::WaveTableConverted:
		return kFullWaveTableSample;
	case Leg::Fallback:
	case Leg::FallbackOsc2:
		return kStereoSample;
	case Leg::WaveTableOsc2:
		return kCycleSample;
	case Leg::Gate:
		return kGateSample;
	case Leg::Stall:
		return kStallSample;
	case Leg::Supersede:
		return kSupersedeFirstLanded;
	case Leg::SupersedeLoading:
		return kSupersedeFirstLoading;
	case Leg::CancelLoading:
		return kStallSample; // not in memory yet: the stall leg is the first to ask for it
	case Leg::Pitch:
		return kPitchSample;
	case Leg::PitchStall:
		return kPitchStallSample;
	case Leg::Kit:
		return kKickSample;
	case Leg::ImportKit:
		return kImportKitFile;
	case Leg::ImportMulti:
		return kImportMultiFile;
	case Leg::ImportSkips:
		return kImportSkipsFiles[0];
	case Leg::ImportGate:
		return kImportGateFile;
	case Leg::ImportEmpty:
		return kImportEmptyFolder; // the folder item itself, which the kit menu's Load All imports
	case Leg::ImportStall:
		return kImportStallKept;
	case Leg::AudioClip:
		return kClipSample;
	case Leg::ShellSlice:
	case Leg::ShellSliceManual:
	case Leg::ShellSliceWavetable:
	case Leg::ShellSliceBack:
		return kSliceSample;
	case Leg::ShellSliceFail:
		return kShellStallSample;
	case Leg::RandomizeOne:
	case Leg::RandomizeAll:
	case Leg::RandomizeGate:
	case Leg::RandomizeStall:
	case Leg::RandomizeCancelScan:
		// No browser listing: the randomizer picks the file itself, from the folder the drum's sample sits in.
		return kRandomizeFirstSample;
	case Leg::Done:
		break;
	}
	return "";
}

/// Whether the current leg is one of the randomizer legs.
bool isRandomize() {
	return g_leg == Leg::RandomizeOne || g_leg == Leg::RandomizeAll || g_leg == Leg::RandomizeGate
	       || g_leg == Leg::RandomizeStall || g_leg == Leg::RandomizeCancelScan;
}

/// What the cancel-loading leg saw: whether the exit was pressed, whether the claim was still loading then, and the
/// ticks before it.
bool g_cancelLoadingFired = false;
bool g_cancelLoadingInFlight = false;
int32_t g_cancelLoadingTicks = 0;

/// Whether the current leg is one of the two supersede legs.
bool isSupersede() {
	return g_leg == Leg::Supersede || g_leg == Leg::SupersedeLoading;
}

/// Whether the current leg claims for oscillator 2, by a request on the source with no browser.
bool isOsc2Claim() {
	return g_leg == Leg::WaveTableOsc2 || g_leg == Leg::FallbackOsc2;
}

/// The file a supersede leg's cursor moves on to.
const char* supersedeSecond() {
	return (g_leg == Leg::Supersede) ? kSupersedeLanded : kSupersedeLoading;
}

/// What the gate leg saw: whether its presses were tried, whether the walk was still out when they were, whether each
/// was refused, and whether the edit pad was taken once the walk had ended.
bool g_rdGateTried = false;
bool g_rdGateWhileRunning = false;
bool g_rdGateSecondWalkRefused = false;
bool g_rdGateEditRefused = false;
bool g_rdGateEditTakenAfter = false;

/// What the cancel leg saw: the round it is on, how many passes that round has let through, whether its cancel has
/// been made, whether the ordinary randomize that follows the rounds has been pressed, and what the rounds left
/// behind -- all read before that last walk touches anything.
int32_t g_rdCancelRound = 0;
int32_t g_rdCancelPasses = 0;
bool g_rdCancelCancelled = false;
bool g_rdCancelFinalPressed = false;
int32_t g_rdCancelDrainsEnteredBefore = 0;
int32_t g_rdCancelDrainsCollectedBefore = 0;
int32_t g_rdCancelScansBefore = 0;
int32_t g_rdCancelDrained = 0;
bool g_rdCancelRowUntouched = false;

/// Every note in the randomizer kit clip's rows.
int32_t kitClipNotes() {
	auto* clip = static_cast<InstrumentClip*>(g_kitClip);
	int32_t notes = 0;
	for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
		notes += static_cast<int32_t>(clip->noteRows[i].notes().size());
	}
	return notes;
}

/// The display row showing the selected drum, or -1.
int32_t selectedDrumY() {
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		NoteRow* row = static_cast<InstrumentClip*>(g_kitClip)->getNoteRowOnScreen(y, currentSong);
		if (row != nullptr && row->drum == kitDrum()) {
			return y;
		}
	}
	return -1;
}

/// A pad on the board, and the clip root's tick that delivers it: its scene takes what is fed to it on that tick, which
/// the device's UI routine runs and the harness's frozen clock does not.
void clipRootPad(int32_t x, int32_t y, int32_t velocity) {
	deluge::harness::guestPad(static_cast<uint8_t>(x), static_cast<uint8_t>(y), static_cast<uint8_t>(velocity), 1);
}

/// A button on the board, and the clip root's tick that delivers it.
void clipRootButton(deluge::ui::shell::ButtonId b, bool on) {
	deluge::harness::guestButton(b, on, 1);
}

/// One press and release of the gate leg's edit pad; whether it changed the clip's notes.
bool pressGateEditPad() {
	const int32_t y = selectedDrumY();
	if (y < 0) {
		return false;
	}
	const int32_t before = kitClipNotes();
	clipRootPad(kRandomizeGateEditX, y, 1);
	clipRootPad(kRandomizeGateEditX, y, 0);
	return kitClipNotes() != before;
}

/// The gate leg's first wait tick: while the walk is still out, the randomizer pressed again and the edit pad.
void tickRandomizeGate() {
	if (g_rdGateTried) {
		return;
	}
	g_rdGateTried = true;
	g_rdGateWhileRunning = deluge::ports::load_gate_closed();
	if (!g_rdGateWhileRunning) {
		return;
	}
	// Requests that reached the randomizer: what the gate stops. (A scan count cannot tell -- a second walk would not
	// have scanned yet in this window.)
	const int32_t requestsBefore = deluge::storage::load::randomizeDrums.requestsReceived();
	clipRootButton(deluge::ui::shell::ButtonId::Load, true);
	clipRootPad(15, 2, 1);
	clipRootPad(15, 2, 0);
	clipRootButton(deluge::ui::shell::ButtonId::Load, false);
	g_rdGateSecondWalkRefused = deluge::storage::load::randomizeDrums.requestsReceived() == requestsBefore;
	g_rdGateEditRefused = !pressGateEditPad();
}

/// Whether the current leg is one of the folder import legs.
bool isImport() {
	return g_leg == Leg::ImportKit || g_leg == Leg::ImportMulti || g_leg == Leg::ImportSkips || g_leg == Leg::ImportGate
	       || g_leg == Leg::ImportStall;
}

/// The import gate leg's first wait tick: while the import is still out, BACK and Select on the kit menu.
void tickImportGate() {
	if (g_imGateTried) {
		return;
	}
	g_imGateTried = true;
	g_imGateWhileRunning = deluge::ports::load_gate_closed();
	if (!g_imGateWhileRunning) {
		return;
	}
	// Requests that reached the import: what the gate stops. (A listing count cannot tell -- a second import would not
	// have listed yet in this window.)
	const int32_t requestsBefore = deluge::storage::browse::folderImport.requestsReceived();
	guestBack();
	g_imGateBackRefused = guestTop(deluge::ui::scenes::context_menu::kContextMenuSceneKind);
	guestSelect();
	g_imGateSecondRefused = deluge::storage::browse::folderImport.requestsReceived() == requestsBefore;
}

/// The randomizer's gesture on the board: LOAD held, AFFECT_ENTIRE held too when @p affectEntire, then the pad.
void pressRandomize(bool affectEntire) {
	clipRootButton(deluge::ui::shell::ButtonId::Load, true);
	if (affectEntire) {
		clipRootButton(deluge::ui::shell::ButtonId::AffectEntire, true);
	}
	clipRootPad(15, 2, 1);
	clipRootPad(15, 2, 0);
	if (affectEntire) {
		clipRootButton(deluge::ui::shell::ButtonId::AffectEntire, false);
	}
	clipRootButton(deluge::ui::shell::ButtonId::Load, false);
}

/// The completion the empty import leg's request came with, which the leg's own completion passes the end on to.
void (*g_imEmptyCompletion)(bool success) = nullptr;

void emptyImportDone(bool success) {
	g_imEmptyTold = true;
	g_imEmptySucceeded = success;
	if (g_imEmptyCompletion != nullptr) {
		g_imEmptyCompletion(success);
	}
}

/// The empty import leg's folder import, requested as the browser asked for it with the leg's completion in front.
void observeEmptyImport(deluge::storage::browse::FolderImportRequest request) {
	g_imEmptyCompletion = request.completion;
	request.completion = &emptyImportDone;
	printf("SC-PROBE leg=import-empty requested folder=%s\n", request.folder.c_str());
	deluge::storage::browse::folderImport.request(std::move(request));
}

void actShellSlice() {
	g_shellCommitBegun = false;
	g_shellFileChecked = false;
	g_landedAuditionPressed = false;
	g_landedAuditionChecked = false;
	g_shellEnded = false;
	g_shellBackKept = false;
	g_shellBackNoContextRefused = false;
	g_teardownHeld = g_teardownRootKept = g_teardownDropped = g_nextHeld = g_nextNoticed = false;
	g_nextHeldThrough = true;
	// What the menu edits: the kit's drum, as the clip view selected it, in the song the app's ports act on.
	const deluge::ui::scenes::menu::MenuContext ctx = deluge::ui::scenes::menu::context_for(
	    currentSong->project, &deluge::ports::host_ports(), deluge::gui::menuViewOf(g_kitClip), 0, false, false, false,
	    /*kit_global_fx=*/false);
	deluge::ui::scenes::menu_scene().open(deluge::ui::scenes::menu::nodes::sound_root, ctx);
	auto& scene = deluge::ui::scenes::slicing::slicer_scene();
	scene.open(std::nullopt);
	if (g_leg == Leg::ShellSliceBack) {
		// A first drum that holds no file, as a brand-new kit's has: main dereferences its missing sample here.
		auto* drum = static_cast<SoundDrum*>(static_cast<Kit*>(g_kitClip->output)->drum_at(0));
		auto* range = static_cast<MultisampleRange*>(drum->getOrCreateFirstRange(0));
		range->sampleHolder.setAudioFile(nullptr);
		const uint64_t start = range->sampleHolder.startPos;
		const uint64_t end = range->sampleHolder.endPos;
		if (scene.ops() != nullptr) {
			scene.ops()->restore_full_range();
		}
		g_shellBackKept = range->sampleHolder.audioFile == nullptr && range->sampleHolder.startPos == start
		                  && range->sampleHolder.endPos == end;
		// The guest closing with the slicer's open still out drops it, so it cannot land in the next guest.
		deluge::gui::ui::openShellSlice(legFile());
		deluge::gui::ui::releaseShellSlicerBeforeClose();
		if (deluge::gui::ui::shellSlicerBusy()) {
			setupFailed(legName(g_leg), "the guest's close left the slicer's open out");
		}
		// A commit with the menu's context forgotten, as a teardown leaves it: refused, with nothing cut or loaded.
		if (scene.ops() != nullptr) {
			const std::optional<deluge::ports::view::RootKind> root = deluge::ui::scenes::spec::app_root_kind();
			deluge::app::take_down_uis();
			if (root) {
				deluge::app::seat_root(*root);
			}
			deluge::gui::ui::openShellSlice(legFile());
			const bool accepted = scene.ops()->begin_commit({.is_manual = false, .slice_count = 4});
			g_shellBackNoContextRefused = !accepted && !deluge::gui::ui::shellSliceOut();
			deluge::gui::ui::releaseShellSlicerBeforeClose();
		}
		g_shellEnded = true;
		return;
	}
	if (g_leg == Leg::ShellSliceFail) {
		deluge_audio_load_set_latency_ms(kStallHoldMs);
	}
	if (g_leg == Leg::ShellSliceWavetable) {
		// The first drum's oscillator 1 a wavetable, as main's #5451 had it when the slice claimed its file.
		SoundDrum* drum = kitDrum();
		if (drum == nullptr) {
			setupFailed(legName(g_leg), "the kit clip has no sound drum");
			g_shellEnded = true;
			return;
		}
		drum->killAllVoices();
		deluge::edits::settingFor(*drum, deluge::edits::oscSettingPath(0, "type"),
		                          deluge::serialization::Value::make_text("wavetable"));
		if (drum->oscType(0) != OscType::Wavetable) {
			setupFailed(legName(g_leg), "the first drum's oscillator 1 did not become a wavetable");
			g_shellEnded = true;
			return;
		}
	}
	deluge::gui::ui::openShellSlice(legFile());
	// The first slicer leg's open is a card load the host binds; the manual leg's finds that file in the preview
	// drum and takes it as it is.
	if (g_leg == Leg::ShellSlice && !deluge::gui::ui::shellSlicerBusy()) {
		setupFailed(legName(g_leg), "the slicer opened at once, so no load was bound");
	}
}

/// A press on the slicer before the slice, which holds a load for the first drum, then every UI taken down as a song
/// load takes them, and the root and the menu's context (which the teardown forgets) put back for the rest of the leg,
/// which goes on in the same song.
void checkTeardownDropsAudition(deluge::ui::scenes::slicing::SlicerScene& scene) {
	if (scene.ops() == nullptr) {
		return;
	}
	scene.ops()->audition({.start_point = 0, .end_point = -1, .transpose = 0, .on = 64});
	g_teardownHeld = deluge::gui::ui::shellSlicerBusy();
	const std::optional<deluge::ports::view::RootKind> root = deluge::ui::scenes::spec::app_root_kind();
	g_teardownRootKept = root && deluge::ui::scenes::spec::app_current_is(*root);
	const deluge::ui::scenes::menu::MenuContext ctx = deluge::ui::scenes::menu_scene().menu_context();
	deluge::app::take_down_uis();
	g_teardownDropped = !deluge::gui::ui::shellSlicerBusy();
	if (g_teardownRootKept) {
		deluge::app::seat_root(*root);
	}
	deluge::ui::scenes::menu_scene().open(deluge::ui::scenes::menu::nodes::sound_root, ctx);
}

/// A slice auditioned and released before its load lands: the press names the slicer's file for the first drum, and
/// once the release drops the load, that drum's record and slot must say what it holds.
void checkAuditionReleaseCoherent(deluge::ui::scenes::slicing::SlicerScene& scene) {
	if (scene.ops() == nullptr) {
		return;
	}
	const int32_t failuresBefore = g_report.failures();
	deluge_audio_load_set_latency_ms(kGateHoldMs);
	scene.ops()->audition({.start_point = 0, .end_point = -1, .transpose = 0, .on = 64});
	const bool held = deluge::gui::ui::shellSlicerBusy();
	scene.ops()->audition({.start_point = 0, .end_point = -1, .transpose = 0, .on = 0});
	deluge_audio_load_set_latency_ms(0);
	g_report.count(deluge::harness::expectSongCoherent(*currentSong, "slice-audition-release"));
	printf("SC-PROBE leg=%s auditionReleased held=%d coherent=%d\n", legName(g_leg), held ? 1 : 0,
	       g_report.failures() == failuresBefore ? 1 : 0);
	if (!held) {
		setupFailed(legName(g_leg),
		            "the slice's audition load was not out when it was released, so nothing was tested");
	}
}

/// A learned MIDI next-song while the slice is out, the way a DIN note reaches it; the command is put back after.
void sendNextSongDuringSlice() {
	if (!deluge::gui::ui::shellSliceOut()) {
		return;
	}
	g_nextCommandBefore = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::NEXT_SONG)];
	deluge::test::midi_settings::learn_command(deluge::project::GlobalCommand::NEXT_SONG, nullptr, kNextSongChannel,
	                                           kNextSongNote);
	bool thru = false;
	const size_t queuedBefore = deluge::base::notify::notices().size();
	deluge::test::received::note(deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts), true, kNextSongChannel,
	                             kNextSongNote, 64, &thru);
	g_nextHeld = playbackHandler.nextSongPending_;
	// Read the notices the command raised and put every one back, in order, for the UI to drain as it would.
	std::vector<deluge::base::notify::Notice> queued;
	for (deluge::base::notify::Notice n; deluge::base::notify::notices().pop(n);) {
		queued.push_back(n);
	}
	for (size_t i = 0; i < queued.size(); i++) {
		g_nextNoticed = g_nextNoticed
		                || (i >= queuedBefore
		                    && queued[i].string_id
		                           == deluge::base::notify::id_of(deluge::base::notify::Message::NextSongAfterSlice));
		(void)deluge::base::notify::notices().push(queued[i]);
	}
	// The job that lets it go, run while the slice is still out: it must keep holding it.
	playbackHandler.slowRoutine();
	g_nextHeldThrough = playbackHandler.nextSongPending_;
	deluge::test::received::note(deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts), false, kNextSongChannel,
	                             kNextSongNote, 0, &thru);
	midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::NEXT_SONG)] = g_nextCommandBefore;
	deluge::midi::settings::slot_changed(deluge::project::GlobalCommand::NEXT_SONG);
}

/// The slicer scene's legs, a tick at a time: once the host has opened the slicer on the file, begin the slice; the
/// leg ends when nothing of the slicer's is out.
void tickShellSlice() {
	deluge::gui::ui::pollShellSlicer();
	auto& scene = deluge::ui::scenes::slicing::slicer_scene();
	if (g_shellEnded) {
		return;
	}
	if (g_leg == Leg::ShellSliceFail) {
		// The open never lands: the leg ends when it has given up.
		g_shellEnded = !deluge::gui::ui::shellSlicerBusy();
		return;
	}
	if (!g_shellCommitBegun) {
		if (!scene.has_sample()) {
			return;
		}
		// The open the card load bound: the scene names the sample the host holds, by its identity and its path.
		if (!g_shellFileChecked) {
			g_shellFileChecked = true;
			const ::Sample* bound = deluge::gui::ui::shellSlicedSample();
			const std::optional<deluge::ui::scenes::slicing::SliceFile>& file = scene.file();
			if (bound == nullptr || !file || file->path != bound->filePath
			    || file->identity != deluge::ports::waveform_identity(*bound)) {
				g_report.fail("leg=%s the slicer's file is not the sample the host bound", legName(g_leg));
			}
			printf("SC-PROBE leg=%s sliceFileBound path=%s\n", legName(g_leg), file ? file->path.c_str() : "");
		}
		if (g_leg == Leg::ShellSlice) {
			checkTeardownDropsAudition(scene);
		}
		if (g_leg == Leg::ShellSliceManual && !g_landedAuditionPressed) {
			checkAuditionReleaseCoherent(scene);
		}
		// A slice auditioned and held until its load lands: the first drum plays the slicer's file, and its record
		// and slot must say so before the release.
		if (g_leg == Leg::ShellSliceManual && scene.ops() != nullptr && !g_landedAuditionChecked) {
			if (!g_landedAuditionPressed) {
				scene.ops()->audition({.start_point = 0, .end_point = -1, .transpose = 0, .on = 64});
				g_landedAuditionPressed = true;
				return;
			}
			if (deluge::gui::ui::shellSlicerBusy()) {
				return; // its load is still out
			}
			const int32_t failuresBefore = g_report.failures();
			g_report.count(deluge::harness::expectSongCoherent(*currentSong, "slice-audition-landed"));
			scene.ops()->audition({.start_point = 0, .end_point = -1, .transpose = 0, .on = 0});
			printf("SC-PROBE leg=%s auditionLanded coherent=%d\n", legName(g_leg),
			       g_report.failures() == failuresBefore ? 1 : 0);
			g_landedAuditionChecked = true;
		}
		deluge::ui::scenes::slicing::SliceCommit commit{};
		commit.is_manual = g_leg == Leg::ShellSliceManual;
		commit.slice_count = commit.is_manual ? kManualSliceCount : kSliceRegions;
		for (int32_t i = 0; i < kManualSliceCount; i++) {
			commit.points[i] = {.start_pos = kManualSlices[i].startPos, .transpose = kManualSlices[i].transpose};
		}
		if (g_leg == Leg::ShellSlice) {
			// The file's loop points, as picking a file with loop metadata leaves them on the first range.
			g_sliceFirstDrum = kitDrum();
			if (g_sliceFirstDrum != nullptr) {
				// What `SampleHolderForVoice::sampleBeenSet` writes for a file with a loop, recorded as the claim
				// records it.
				auto* first = static_cast<MultisampleRange*>(g_sliceFirstDrum->sourceResources[0].ranges.getElement(0));
				first->sampleHolder.loopStartPos = kSliceFileLoopStart;
				first->sampleHolder.loopEndPos = kSliceFileLoopEnd;
				deluge::edits::recordRanges(*g_sliceFirstDrum, 0);
			}
		}
		g_shellCommitBegun = scene.ops() != nullptr && scene.ops()->begin_commit(commit);
		if (!g_shellCommitBegun) {
			setupFailed(legName(g_leg), "the host refused the slice");
			g_shellEnded = true;
			return;
		}
		if (g_leg == Leg::ShellSlice) {
			sendNextSongDuringSlice();
		}
		// The slicer stays open on its sample if the slice fails, so the preview's holder has to keep it loaded.
		const auto* range = static_cast<const MultisampleRange*>(
		    AudioEngine::sampleForPreview->sourceResources[0].ranges.getElement(0));
		if (range->sampleHolder.audioFile == nullptr || range->sampleHolder.filePath != legFile()) {
			setupFailed(legName(g_leg), "the slice let go of the sample the slicer shows");
		}
		return;
	}
	if (g_leg == Leg::ShellSlice) {
		// Held for as long as the slice is out, and loaded (here: let go, nothing playing) once it is in.
		g_nextHeldThrough =
		    g_nextHeldThrough && (!deluge::gui::ui::shellSliceOut() || playbackHandler.nextSongPending_);
		g_shellEnded = !deluge::gui::ui::shellSlicerBusy() && !playbackHandler.nextSongPending_;
		return;
	}
	g_shellEnded = !deluge::gui::ui::shellSlicerBusy();
}

void actLeg() {
	if (isShellSlice()) {
		actShellSlice();
		return;
	}
	if (isOsc2Claim()) {
		// The WaveTable option's claim (definitely a wavetable), then a plain claim of a stereo file on the wavetable
		// oscillator, which falls back to a sample.
		Clip* clip = currentSong->getClipWithOutput(g_synth);
		deluge::storage::browse::sampleClaim.request(
		    {.path = legFile(), .mayDoWaveTable = (g_leg == Leg::WaveTableOsc2) ? 2 : 1, .target = osc2Target(*clip)});
		return;
	}
	if (g_leg == Leg::WaveTableResident || g_leg == Leg::WaveTableConverted) {
		g_convBefore = markConversions();
	}
	if (isRandomize()) {
		g_randomizeMark = markRandomize();
		recordRandomizeRows();
		g_rdGateTried = false;
		g_rdGateWhileRunning = false;
		g_rdGateSecondWalkRefused = false;
		g_rdGateEditRefused = false;
		g_rdGateEditTakenAfter = false;
		g_rdCancelRound = 0;
		g_rdCancelPasses = 0;
		g_rdCancelCancelled = false;
		g_rdCancelFinalPressed = false;
		g_rdCancelDrained = 0;
		g_rdCancelRowUntouched = false;
		g_rdCancelDrainsEnteredBefore = deluge::storage::load::randomizeDrums.drainsEntered();
		g_rdCancelDrainsCollectedBefore = deluge::storage::load::randomizeDrums.drainsCollected();
		g_rdCancelScansBefore = deluge::storage::load::randomizeDrums.scansRun();
		pressRandomize(g_leg == Leg::RandomizeAll || g_leg == Leg::RandomizeStall);
		return;
	}
	finishScroll();
	g_tierMark = markTier();
	g_giveUpsBefore = deluge::storage::browse::sampleClaim.giveUps();
	g_cancelsBefore = deluge::storage::browse::sampleClaim.cancels();
	g_finishesBefore = deluge::storage::browse::sampleClaim.finishes();
	if (isSupersede()) {
		// Auto-load on (the Load button toggles it as it is released), then the cursor brought onto the file again by
		// its favourite: the preview of it that lands asks for the auto-load claim.
		g_supersedeFired = false;
		deluge::harness::guestPress(deluge::ui::shell::ButtonId::Load);
		const bool recalled = deluge::harness::guestRecallFavourite(legFile());
		printf("SC-PROBE leg=%s autoLoad=%d recalled=%d\n", legName(g_leg),
		       deluge::ui::scenes::browser::browser_scene().auto_load() ? 1 : 0, recalled ? 1 : 0);
		if (!recalled) {
			setupFailed(legName(g_leg), "the leg's file could not be recalled with auto-load on");
		}
		return;
	}
	if (g_leg == Leg::CancelLoading) {
		// An auto-load claim of a file not in memory, held by the loader: the browser's exit cancels it mid-load.
		g_cancelLoadingFired = false;
		g_cancelLoadingInFlight = false;
		g_cancelLoadingTicks = 0;
		// The scenes browser's auto-load request (`ShellBrowserHost::preview`, then `BrowserScene::preview_settled`):
		// the sound its menu resolved, no completion.
		deluge::storage::browse::sampleClaim.request({.path = legFile(),
		                                              .origin = deluge::storage::browse::ClaimOrigin::AutoLoad,
		                                              .target = deluge::ports::menuTarget()});
		return;
	}
	if (g_leg == Leg::Gate) {
		const std::string before = guestSelectedName();
		guestSelect();
		// Browser input while the claim is in flight: the select encoder, turned back one file.
		deluge::harness::guestTurn(-1);
		const std::string after = guestSelectedName();
		g_gateMoved = (after != before);
		g_gateClaimOut = deluge::storage::browse::sampleClaim.explicitInFlight();
		printf("SC-PROBE leg=gate before=%s after=%s claimOut=%d\n", before.c_str(), after.c_str(),
		       g_gateClaimOut ? 1 : 0);
		return;
	}
	if (g_leg == Leg::ImportEmpty) {
		// The kit menu's Load All on the folder item the cursor is on, as a user asks for it; the request goes out
		// through the scenario, which hears how it ended.
		g_imEmptyTold = false;
		g_imEmptySucceeded = false;
		deluge::ports::setFolderImportDispatch(&observeEmptyImport);
		guestLongPressSelect();
		const bool menuOnTop = guestTop(deluge::ui::scenes::context_menu::kContextMenuSceneKind);
		const bool picked = guestPickOption(kImportOption);
		deluge::ports::setFolderImportDispatch(nullptr);
		printf("SC-SETUP leg=import-empty menuOnTop=%d picked=%d inFlight=%d\n", menuOnTop ? 1 : 0, picked ? 1 : 0,
		       deluge::storage::browse::folderImport.inFlight() ? 1 : 0);
		return;
	}
	if (isImport()) {
		g_importMark = markImport();
		g_importStepMark = actionLogger.newest_serial();
		g_importShapeBefore = importShape();
		g_imGateTried = false;
		g_imGateWhileRunning = false;
		g_imGateSecondRefused = false;
		g_imGateBackRefused = false;
		// The held legs hold the loader only now: the browser's own preview of the selected file is not held.
		if (g_leg == Leg::ImportGate) {
			deluge_audio_load_set_latency_ms(kGateHoldMs);
		}
		else if (g_leg == Leg::ImportStall) {
			deluge_audio_load_set_latency_ms(kStallHoldMs);
		}
		// A long press on Select opens the context menu for the kind of instrument the browser is choosing for.
		guestLongPressSelect();
		const bool menuOnTop = guestTop(deluge::ui::scenes::context_menu::kContextMenuSceneKind);
		printf("SC-SETUP leg=%s menuOnTop=%d\n", legName(g_leg), menuOnTop ? 1 : 0);
		(void)guestPickOption(kImportOption);
		return;
	}
	if (g_leg == Leg::WaveTable || g_leg == Leg::WaveTableResident || g_leg == Leg::WaveTableConverted) {
		guestLongPressSelect();
		const bool menuOnTop = guestTop(deluge::ui::scenes::context_menu::kContextMenuSceneKind);
		printf("SC-SETUP leg=%s menuOnTop=%d\n", legName(g_leg), menuOnTop ? 1 : 0);
		(void)guestPickOption(kWaveTableOption);
		return;
	}
	guestSelect();
}

/// The file the randomizer's stall leg's second row was given, whose load the loader holds: any file of its folder,
/// as the randomizer picks one at random.
std::string randomizeStallHeldPath() {
	Drum* second = static_cast<Kit*>(g_kitClip->output)->drum_at(1);
	AudioFileHolder* holder = (second != nullptr) ? firstHolder(*static_cast<SoundDrum*>(second), 0) : nullptr;
	return (holder != nullptr) ? holder->filePath : std::string{kRandomizeStallSample};
}

/// Whether the leg's claim or slice has ended: a claim that succeeds closes the browser, and a slice lets go of the
/// slicer's loads.
bool legEnded() {
	if (g_leg == Leg::CancelLoading) {
		return g_cancelLoadingFired && !deluge::storage::browse::sampleClaim.inFlight();
	}
	if (g_leg == Leg::ImportGate) {
		return g_imGateTried && !deluge::ports::load_gate_closed();
	}
	if (g_leg == Leg::ImportEmpty) {
		// Told either way: an abort tells the completion too, and leaves the browser open. A success closes the guest
		// onto the clip view.
		return g_imEmptyTold && !deluge::ports::load_gate_closed()
		       && (!g_imEmptySucceeded || !deluge::harness::guestOpen());
	}
	if (g_leg == Leg::ImportStall) {
		// An import that aborts closes just the menu and releases the gate; one that finishes closes the browser too.
		return !deluge::ports::load_gate_closed() && !guestTop(deluge::ui::scenes::context_menu::kContextMenuSceneKind);
	}
	if (g_leg == Leg::RandomizeCancelScan) {
		// Every round releases the gate as it cancels, so the mode says nothing until the ordinary randomize the
		// rounds are there to set up: the leg ends when THAT one has ended.
		return g_rdCancelFinalPressed && !deluge::ports::load_gate_closed();
	}
	if (isRandomize()) {
		// The gesture closes the gate and the walk releases it: the leg ends when the mode is gone -- for the gate leg,
		// once its presses have been tried. The stall leg's walk gives up on a load the loader still holds under the
		// leg's latency; the loader is single-flight, so that load has to finish before the next leg's own can start.
		return (g_leg != Leg::RandomizeGate || g_rdGateTried) && !deluge::ports::load_gate_closed()
		       && (g_leg != Leg::RandomizeStall || deluge_audio_load_can_progress(randomizeStallHeldPath().c_str()));
	}
	if (isSupersede()) {
		AudioFileHolder* holder = firstHolder(*g_synth, 0);
		return g_supersedeFired && !deluge::storage::browse::sampleClaim.inFlight() && holder != nullptr
		       && holder->audioFile != nullptr && holder->filePath == supersedeSecond();
	}
	if (isShellSlice()) {
		return g_shellEnded;
	}
	if (isOsc2Claim()) {
		return !deluge::storage::browse::sampleClaim.inFlight();
	}
	if (g_leg == Leg::Stall) {
		// A claim that gives up leaves the browser open and releases the gate; one that binds closes the browser.
		return !browserOnTop() || !deluge::ports::load_gate_closed();
	}
	return !browserOnTop();
}

/// The region slice's end: the SC-@p stage line reports the kit's drums, how many are bound to the sliced sample, and
/// the NoteRows.
void checkRegionSlice(const char* stage) {
	int32_t drums = 0;
	int32_t boundToSlice = 0;
	for (Drum* drum : static_cast<Kit*>(g_kitClip->output)->drums()) {
		drums++;
		if (drum->type != DrumType::SOUND) {
			continue;
		}
		AudioFileHolder* holder = firstHolder(*static_cast<SoundDrum*>(drum), 0);
		if (holder != nullptr && holder->audioFile != nullptr && holder->filePath == kSliceSample) {
			boundToSlice++;
		}
	}
	auto* clip = static_cast<InstrumentClip*>(g_kitClip);
	int32_t rowsWithDrum = 0;
	for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
		if (clip->noteRows[i].drum != nullptr) {
			rowsWithDrum++;
		}
	}
	printf("SC-%s drums=%d boundToSlice=%d rowsWithDrum=%d ticks=%d\n", stage, drums, boundToSlice, rowsWithDrum,
	       g_wait.ticks());
	if (drums != kSliceRegions || boundToSlice != kSliceRegions || rowsWithDrum < kSliceRegions) {
		g_report.fail("%s the slice did not end with %d drums on the sliced sample, each with a NoteRow", stage,
		              kSliceRegions);
	}
	if (g_leg == Leg::ShellSlice) {
		// Slice 1 plays its own region: the file's loop points it held before are gone (main #5401).
		const auto* range =
		    g_sliceFirstDrum != nullptr
		        ? static_cast<const MultisampleRange*>(g_sliceFirstDrum->sourceResources[0].ranges.getElement(0))
		        : nullptr;
		const uint32_t loopStart = range != nullptr ? range->sampleHolder.loopStartPos : 0;
		const uint32_t loopEnd = range != nullptr ? range->sampleHolder.loopEndPos : 0;
		printf("SC-%s slice1 loopStart=%u loopEnd=%u\n", stage, loopStart, loopEnd);
		if (range == nullptr || loopStart != 0 || loopEnd != 0) {
			g_report.fail("%s slice 1 kept the file's loop points", stage);
		}
	}
}

/// The manual slice's end: as `checkRegionSlice`, and each drum painted from the slice points.
void checkManualSlice(const char* stage) {
	auto* kit = static_cast<Kit*>(g_kitClip->output);
	int32_t drums = 0;
	for (Drum* drum : kit->drums()) {
		drums++;
	}
	int32_t boundToSlice = 0;
	int32_t painted = 0;
	for (int32_t i = 0; i < kManualSliceCount && i < drums; i++) {
		Drum* drum = kit->drum_at(i);
		if (drum->type != DrumType::SOUND) {
			continue;
		}
		auto* range = static_cast<MultisampleRange*>(static_cast<SoundDrum*>(drum)->getOrCreateFirstRange(0));
		if (range == nullptr || range->sampleHolder.audioFile == nullptr
		    || !(range->sampleHolder.filePath == kSliceSample)) {
			continue;
		}
		boundToSlice++;
		const int64_t length = static_cast<Sample*>(range->sampleHolder.audioFile)->lengthInSamples;
		const int64_t wantEnd = (i == kManualSliceCount - 1) ? length : kManualSlices[i + 1].startPos;
		const bool match = range->sampleHolder.startPos == static_cast<uint64_t>(kManualSlices[i].startPos)
		                   && range->sampleHolder.endPos == static_cast<uint64_t>(wantEnd)
		                   && range->sampleHolder.transpose == kManualSlices[i].transpose;
		printf("SC-PROBE leg=%s drum=%d start=%llu end=%llu transpose=%d\n", legName(g_leg), i,
		       static_cast<unsigned long long>(range->sampleHolder.startPos),
		       static_cast<unsigned long long>(range->sampleHolder.endPos), range->sampleHolder.transpose);
		painted += match ? 1 : 0;
	}
	auto* clip = static_cast<InstrumentClip*>(g_kitClip);
	int32_t rowsWithDrum = 0;
	for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
		if (clip->noteRows[i].drum != nullptr) {
			rowsWithDrum++;
		}
	}
	printf("SC-%s drums=%d boundToSlice=%d painted=%d rowsWithDrum=%d ticks=%d\n", stage, drums, boundToSlice, painted,
	       rowsWithDrum, g_wait.ticks());
	if (drums != kManualSliceCount || boundToSlice != kManualSliceCount || painted != kManualSliceCount
	    || rowsWithDrum < kManualSliceCount) {
		g_report.fail("%s the manual slice did not end with %d drums on the sliced sample, each with a "
		              "NoteRow and painted from the slice points as they were when Select was pressed",
		              stage, kManualSliceCount);
	}
}

void checkLeg() {
	checkTier();
	switch (g_leg) {
	case Leg::Synth: {
		AudioFileHolder* holder = firstHolder(*g_synth, 0);
		const bool bound = holder != nullptr && holder->audioFile != nullptr;
		// The browser closes itself once its claim lands (`shellSampleClaimDone`).
		const bool browserClosed = !browserOnTop();
		// ...and the menu beneath re-enters on the page that lists the file selector, focused on it, as main's claim
		// re-enters on `parentMenuHeadingTo` with `menuItemHeadingTo` focused: with horizontal menus on, a page of the
		// source's group; with them off, the file selector the menu was opened on.
		const auto& menu = deluge::ui::scenes::menu_scene();
		const bool horizontal = runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::HorizontalMenus);
		const bool onPage = guestTop(deluge::ui::scenes::menu::kMenuSceneKind)
		                    && menu.focused_value() == &deluge::ui::scenes::menu::nodes::file0_selector
		                    && (menu.state().path[0] != &deluge::ui::scenes::menu::nodes::file0_selector) == horizontal;
		printf("SC-SYNTH bound=%d path=%s osc=%d repeat=%d transpose=%d browserClosed=%d onPage=%d horizontal=%d "
		       "ticks=%d\n",
		       bound ? 1 : 0, holder != nullptr ? holder->filePath.c_str() : "", static_cast<int>(g_synth->oscType(0)),
		       static_cast<int>(deluge::instruments::classic::sample_playback(g_synth->state(),
		                                                                      deluge::instruments::classic::SourceId::A)
		                            .repeat_mode),
		       holder != nullptr ? static_cast<SampleHolderForVoice*>(holder)->transpose : 0, browserClosed ? 1 : 0,
		       onPage ? 1 : 0, horizontal ? 1 : 0, g_wait.ticks());
		if (!onPage) {
			g_report.fail("SYNTH the menu did not re-enter on the page that lists the file selector");
		}
		if (!bound) {
			g_report.fail("SYNTH the claim bound no file");
		}
		if (!browserClosed) {
			g_report.fail("SYNTH the browser stayed open after its claim");
		}
		const auto [steps, olderKept] = stepsSince(g_olderStep);
		printf("SC-SYNTH-STEP steps=%d olderKept=%d\n", steps, olderKept ? 1 : 0);
		if (g_olderStep == 0 || steps != 1 || !olderKept) {
			g_report.fail("SYNTH-STEP the Select was not one undo step after the older ones, which stay");
		}
		if (bound) {
			checkTakeUndo(*g_synth, {deluge::project::SlotAddress::Kind::OUTPUT, *g_synth->id()});
		}
		break;
	}
	case Leg::Gate: {
		deluge_audio_load_set_latency_ms(0);
		// Released is the gate's own mode gone: a preview's scroll may hold a mode of its own.
		const bool released = !deluge::ports::load_gate_closed();
		printf("SC-GATE input=selectEncoder claimOut=%d refused=%d released=%d ticks=%d\n", g_gateClaimOut ? 1 : 0,
		       g_gateMoved ? 0 : 1, released ? 1 : 0, g_wait.ticks());
		if (!g_gateClaimOut) {
			g_report.fail("GATE the claim was not out when the encoder turned, so nothing was tested");
		}
		if (g_gateMoved) {
			g_report.fail("GATE the select encoder moved the browser's selection while an explicit claim was in "
			              "flight");
		}
		if (!released) {
			g_report.fail("GATE the gate was still closed once the claim had ended");
		}
		break;
	}
	case Leg::Stall: {
		deluge_audio_load_set_latency_ms(0);
		AudioFileHolder* holder = firstHolder(*g_synth, 0);
		const bool bound = holder != nullptr && holder->audioFile != nullptr;
		const bool browserOpen = browserOnTop();
		const bool released = !deluge::ports::load_gate_closed();
		const int32_t giveUps = deluge::storage::browse::sampleClaim.giveUps() - g_giveUpsBefore;
		printf("SC-STALL bound=%d browserOpen=%d released=%d giveUps=%d ticks=%d\n", bound ? 1 : 0, browserOpen ? 1 : 0,
		       released ? 1 : 0, giveUps, g_wait.ticks());
		if (bound || !browserOpen || !released || giveUps != 1) {
			g_report.fail("STALL a claim whose load never answered did not give up: it must leave the holder unbound, "
			              "the browser open and the gate released");
		}
		break;
	}
	case Leg::WaveTable:
	case Leg::Fallback: {
		const bool wantWaveTable = (g_leg == Leg::WaveTable);
		AudioFileHolder* holder = firstHolder(*g_synth, 0);
		const bool bound = holder != nullptr && holder->audioFile != nullptr;
		const OscType osc = g_synth->oscType(0);
		printf("SC-%s bound=%d path=%s osc=%d modKnobMode=%d ticks=%d\n", wantWaveTable ? "WAVETABLE" : "FALLBACK",
		       bound ? 1 : 0, holder != nullptr ? holder->filePath.c_str() : "", static_cast<int>(osc),
		       static_cast<int>(g_synth->modKnobMode), g_wait.ticks());
		if (!bound || osc != (wantWaveTable ? OscType::Wavetable : OscType::Sample)) {
			g_report.fail("%s the claim did not bind the file as a %s", wantWaveTable ? "WAVETABLE" : "FALLBACK",
			              wantWaveTable ? "wavetable" : "sample");
		}
		// Oscillator 1's wave index on the upper knob and its LFO 2 depth on the lower; the sample load puts back the
		// bitcrush and sample-rate reduction and mode 1.
		if (wantWaveTable) {
			checkWaveTableKnobs("oscAWavetablePosition<lfo2", "oscAWavetablePosition", 7);
		}
		else {
			checkWaveTableKnobs("bitcrushAmount", "sampleRateReduction", 1);
		}
		break;
	}
	case Leg::WaveTableOsc2:
	case Leg::FallbackOsc2: {
		const bool wantWaveTable = (g_leg == Leg::WaveTableOsc2);
		AudioFileHolder* holder = firstHolder(*g_synth, 1);
		const bool bound = holder != nullptr && holder->audioFile != nullptr;
		const OscType osc = g_synth->oscType(1);
		printf("SC-OSC2 leg=%s bound=%d osc=%d ticks=%d\n", legName(g_leg), bound ? 1 : 0, static_cast<int>(osc),
		       g_wait.ticks());
		if (!bound || osc != (wantWaveTable ? OscType::Wavetable : OscType::Sample)) {
			printf("SC-OSC2 FAIL leg=%s the claim did not bind oscillator 2's file as a %s\n", legName(g_leg),
			       wantWaveTable ? "wavetable" : "sample");
			g_report.count();
		}
		// Oscillator 2's wave index on the lower knob, the upper left as the fallback leg left it; the sample load
		// puts the bitcrush back and mode 1.
		if (wantWaveTable) {
			checkWaveTableKnobs("oscBWavetablePosition", "sampleRateReduction", 7);
		}
		else {
			checkWaveTableKnobs("bitcrushAmount", "sampleRateReduction", 1);
			deluge::edits::settingFor(*g_synth, "osc2/type", deluge::serialization::Value::make_text(g_osc2TypeBefore));
		}
		break;
	}
	case Leg::CancelLoading:
		deluge_audio_load_set_latency_ms(0);
		printf("SC-CANCEL-LOADING inFlightWhenCancelled=%d ticks=%d\n", g_cancelLoadingInFlight ? 1 : 0,
		       g_wait.ticks());
		if (!g_cancelLoadingInFlight) {
			g_report.fail("CANCEL-LOADING the auto-load claim had ended before the browser's exit could cancel it");
		}
		guestClose();
		break;
	case Leg::Supersede:
	case Leg::SupersedeLoading: {
		deluge_audio_load_set_latency_ms(0);
		deluge_streaming_set_fill_latency_ms(0);
		const auto& claim = deluge::storage::browse::sampleClaim;
		const char* supersedeCase = (g_leg == Leg::Supersede) ? "landed" : "loading";
		AudioFileHolder* holder = firstHolder(*g_synth, 0);
		const int32_t cancels = claim.cancels() - g_cancelsBefore;
		const int32_t finishes = claim.finishes() - g_finishesBefore;
		const bool boundSecond =
		    holder != nullptr && holder->audioFile != nullptr && holder->filePath == supersedeSecond();
		printf("SC-SUPERSEDE case=%s underOp=%d cancels=%d finishes=%d boundSecond=%d ticks=%d\n", supersedeCase,
		       g_supersedeFired ? 1 : 0, cancels, finishes, boundSecond ? 1 : 0, g_wait.ticks());
		if (!g_supersedeFired || cancels != 1 || finishes != 1 || !boundSecond) {
			g_report.fail(
			    "SUPERSEDE case=%s an auto-load claim the cursor left with its pitch detection waiting must be "
			    "cancelled once, and only the next file's claim may finish",
			    supersedeCase);
		}
		// Auto-load off again, and out of the browser, which auto-load leaves open.
		deluge::harness::guestHideKeyboard();
		if (browserOnTop()) {
			deluge::harness::guestPress(deluge::ui::shell::ButtonId::Load);
		}
		guestClose();
		break;
	}
	case Leg::WaveTableConverted: {
		AudioFileHolder* holder = firstHolder(*g_synth, 0);
		const bool bound = holder != nullptr && holder->audioFile != nullptr;
		const bool isWaveTable = bound && holder->audioFile->type == AudioFileType::WAVETABLE;
		const ConversionMark conv = conversionsSince(g_convBefore);
		const uint32_t crc = isWaveTable ? wavetable_band_crc(static_cast<WaveTable*>(holder->audioFile)->view()) : 0;
		// The reference: the twin, never previewed, so built from the card. Measured after the deltas above, which
		// its own card build would otherwise count.
		uint32_t twinCrc = 0;
		{
			std::string twin = kFullWaveTableTwin;
			Error error = Error::NONE;
			AudioFile* twinFile = audioFileManager.getAudioFileFromFilename(
			    twin, /*mayReadCard=*/true, &error, AudioFileType::WAVETABLE, /*makeWaveTableWorkAtAllCosts=*/true);
			if (twinFile != nullptr && twinFile->type == AudioFileType::WAVETABLE) {
				twinCrc = wavetable_band_crc(static_cast<WaveTable*>(twinFile)->view());
			}
		}
		printf("SC-WAVETABLE-CONVERTED bound=%d waveTable=%d converted=%d fromCard=%d pinned=%d crc=%08X twinCrc=%08X "
		       "ticks=%d\n",
		       bound ? 1 : 0, isWaveTable ? 1 : 0, conv.converted, conv.fromCard, conv.pinned, (unsigned)crc,
		       (unsigned)twinCrc, g_wait.ticks());
		if (!isWaveTable || conv.converted != 1 || conv.fromCard != 0 || conv.pinned != kFullWaveTableClusters
		    || crc == 0 || crc != twinCrc) {
			g_report.fail("WAVETABLE-CONVERTED a fully cached Sample claimed as a wavetable must be converted from "
			              "memory, with every cluster pinned, into the WaveTable the card would have built");
		}
		break;
	}
	case Leg::WaveTableResident: {
		deluge_streaming_set_fill_latency_ms(0);
		AudioFileHolder* holder = firstHolder(*g_synth, 0);
		const bool bound = holder != nullptr && holder->audioFile != nullptr;
		const bool isWaveTable = bound && holder->audioFile->type == AudioFileType::WAVETABLE;
		const OscType osc = g_synth->oscType(0);
		const ConversionMark conv = conversionsSince(g_convBefore);
		printf("SC-WAVETABLE-RESIDENT bound=%d waveTable=%d osc=%d path=%s ticks=%d converted=%d fromCard=%d\n",
		       bound ? 1 : 0, isWaveTable ? 1 : 0, static_cast<int>(osc),
		       holder != nullptr ? holder->filePath.c_str() : "", g_wait.ticks(), conv.converted, conv.fromCard);
		if (conv.converted != 0 || conv.fromCard != 1) {
			g_report.fail("WAVETABLE-RESIDENT a Sample with clusters not yet cached must be built from the card, not "
			              "converted");
		}
		if (!bound || !isWaveTable || osc != OscType::Wavetable) {
			g_report.fail("WAVETABLE-RESIDENT a file resident as a Sample, most of its clusters not yet filled, must "
			              "still be claimed as a wavetable");
		}
		break;
	}
	case Leg::Pitch: {
		deluge_streaming_set_fill_latency_ms(0);
		AudioFileHolder* holder = firstHolder(*g_synth, 0);
		const bool bound = holder != nullptr && holder->audioFile != nullptr;
		const int32_t transpose = holder != nullptr ? static_cast<SampleHolderForVoice*>(holder)->transpose : 0;
		const int32_t scanTicks = deluge::storage::browse::sampleClaim.pitchScanTicks() - g_pitchTicksBefore;
		const int32_t giveUps = deluge::storage::browse::sampleClaim.pitchGiveUps() - g_pitchGiveUpsBefore;
		printf("SC-PITCH bound=%d transpose=%d scanTicks=%d giveUps=%d ticks=%d\n", bound ? 1 : 0, transpose, scanTicks,
		       giveUps, g_wait.ticks());
		if (!bound || transpose != kPitchTranspose || scanTicks < 1 || giveUps != 0) {
			g_report.fail("PITCH a detection whose clusters arrive late must wait for them and find the same note");
		}
		break;
	}
	case Leg::PitchStall: {
		deluge_streaming_set_fill_latency_ms(0);
		AudioFileHolder* holder = firstHolder(*g_synth, 0);
		const bool bound = holder != nullptr && holder->audioFile != nullptr;
		const bool noteError = bound && static_cast<Sample*>(holder->audioFile)->midiNote == MIDI_NOTE_ERROR;
		const int32_t transpose = holder != nullptr ? static_cast<SampleHolderForVoice*>(holder)->transpose : 0;
		const int32_t giveUps = deluge::storage::browse::sampleClaim.pitchGiveUps() - g_pitchGiveUpsBefore;
		const bool inFlight = deluge::storage::browse::sampleClaim.inFlight();
		const bool released = !deluge::ports::load_gate_closed();
		printf("SC-PITCH-STALL bound=%d noteError=%d transpose=%d giveUps=%d inFlight=%d released=%d ticks=%d\n",
		       bound ? 1 : 0, noteError ? 1 : 0, transpose, giveUps, inFlight ? 1 : 0, released ? 1 : 0,
		       g_wait.ticks());
		// inFlight()==false with the gate released is the claim machine able to take the next claim: routine() starts
		// a queued claim only from Idle.
		if (!bound || !noteError || transpose != kTransposeSentinel || giveUps != 1 || inFlight || !released) {
			g_report.fail("PITCH-STALL a detection whose clusters never arrive must give up once, leave the note an "
			              "error and the transpose alone, and still finish the claim");
		}
		break;
	}
	case Leg::Kit: {
		SoundDrum* drum = kitDrum();
		AudioFileHolder* holder = (drum != nullptr) ? firstHolder(*drum, 0) : nullptr;
		const bool bound = holder != nullptr && holder->audioFile != nullptr;
		printf("SC-KIT bound=%d path=%s repeat=%d name=%s sideChain=%d ticks=%d\n", bound ? 1 : 0,
		       holder != nullptr ? holder->filePath.c_str() : "",
		       drum != nullptr ? static_cast<int>(deluge::instruments::classic::sample_playback(
		                                              drum->state(), deluge::instruments::classic::SourceId::A)
		                                              .repeat_mode)
		                       : -1,
		       drum != nullptr ? drum->name().c_str() : "", drum != nullptr ? drum->sideChainSendLevel : 0,
		       g_wait.ticks());
		if (!bound) {
			g_report.fail("KIT the claim bound no file");
		}
		else {
			// The take's legs on the drum first; its kit-row undo leases check follows them
			checkTakeUndo(*drum, {deluge::project::SlotAddress::Kind::DRUM, *drum->id()}, drum);
		}
		break;
	}
	case Leg::AudioClip: {
		auto* clip = static_cast<AudioClip*>(g_audioClip);
		const bool bound = clip->sampleHolder.audioFile != nullptr;
		printf("SC-AUDIOCLIP bound=%d path=%s loopLength=%d attack=%d ticks=%d\n", bound ? 1 : 0,
		       clip->sampleHolder.filePath.c_str(), clip->loopLength(), clip->attack(), g_wait.ticks());
		if (!bound) {
			g_report.fail("AUDIOCLIP the claim bound no file");
		}
		checkAudioClipUndo(*clip);
		break;
	}
	case Leg::ShellSlice:
		checkRegionSlice("SHELL-SLICE");
		checkSampleRows(*static_cast<Kit*>(g_kitClip->output));
		printf("SC-SHELL-SLICE teardown held=%d rootOnly=%d dropped=%d next held=%d noticed=%d heldThrough=%d "
		       "pending=%d\n",
		       g_teardownHeld ? 1 : 0, g_teardownRootKept ? 1 : 0, g_teardownDropped ? 1 : 0, g_nextHeld ? 1 : 0,
		       g_nextNoticed ? 1 : 0, g_nextHeldThrough ? 1 : 0, playbackHandler.nextSongPending_ ? 1 : 0);
		if (!g_teardownHeld || !g_teardownRootKept) {
			g_report.fail("SHELL-SLICE no audition load was out under the root alone at the teardown, so nothing was "
			              "tested");
		}
		else if (!g_teardownDropped) {
			g_report.fail("SHELL-SLICE a teardown of every UI left the slicer's held audition out");
		}
		if (!g_nextHeld) {
			g_report.fail("SHELL-SLICE a MIDI next-song during the slice was not held back for it");
		}
		else if (!g_nextNoticed) {
			g_report.fail("SHELL-SLICE a MIDI next-song held back for the slice did not say so");
		}
		else if (!g_nextHeldThrough || playbackHandler.nextSongPending_) {
			g_report.fail("SHELL-SLICE a next-song held back for the slice did not wait for it to land, then go");
		}
		playbackHandler.nextSongPending_ = false;
		checkSliceStep();
		break;
	case Leg::ShellSliceManual:
		checkManualSlice("SHELL-SLICE-MANUAL");
		checkSampleRows(*static_cast<Kit*>(g_kitClip->output));
		break;
	case Leg::ShellSliceWavetable:
		checkRegionSlice("SHELL-SLICE-WAVETABLE");
		checkSampleRows(*static_cast<Kit*>(g_kitClip->output));
		break;
	case Leg::ShellSliceBack:
		printf("SC-SHELL-SLICE-BACK kept=%d noContextRefused=%d\n", g_shellBackKept ? 1 : 0,
		       g_shellBackNoContextRefused ? 1 : 0);
		if (!g_shellBackKept) {
			g_report.fail("SHELL-SLICE-BACK BACK out of manual mode changed a first drum that holds no file");
		}
		if (!g_shellBackNoContextRefused) {
			g_report.fail("SHELL-SLICE-BACK a slice commit with no menu context was not refused");
		}
		checkSliceBack();
		break;
	case Leg::ShellSliceFail: {
		deluge_audio_load_set_latency_ms(0);
		int32_t drums = 0;
		for (Drum* drum : static_cast<Kit*>(g_kitClip->output)->drums()) {
			drums++;
		}
		const bool ended = g_shellEnded && !deluge::gui::ui::shellSlicerBusy();
		const bool opened = deluge::ui::scenes::slicing::slicer_scene().has_sample();
		printf("SC-SHELL-SLICE-FAIL drums=%d ended=%d opened=%d ticks=%d\n", drums, ended ? 1 : 0, opened ? 1 : 0,
		       g_wait.ticks());
		if (drums != 1 || !ended || opened) {
			g_report.fail("SHELL-SLICE-FAIL a slicer whose open stalled did not give up with the kit untouched");
		}
		break;
	}
	case Leg::ImportGate: {
		deluge_audio_load_set_latency_ms(0);
		const bool released = !deluge::ports::load_gate_closed();
		int32_t drums = 0;
		for (Drum* drum : static_cast<Kit*>(g_importGateClip->output)->drums()) {
			drums++;
		}
		const bool completed = drums == kImportGateCount && !browserOnTop();
		printf("IM-GATE whileRunning=%d secondRefused=%d backRefused=%d released=%d completed=%d ticks=%d\n",
		       g_imGateWhileRunning ? 1 : 0, g_imGateSecondRefused ? 1 : 0, g_imGateBackRefused ? 1 : 0,
		       released ? 1 : 0, completed ? 1 : 0, g_wait.ticks());
		if (!g_imGateWhileRunning) {
			g_report.fail("IM-GATE the import had ended before its held loads could land: an import must wait on its "
			              "loads with the gate closed");
		}
		else if (!g_imGateSecondRefused || !g_imGateBackRefused || !released || !completed) {
			g_report.fail(
			    "IM-GATE BACK or a second Select was taken while the import was out, or the gate stayed closed, "
			    "or the import did not complete once its loads landed");
		}
		break;
	}
	case Leg::ImportEmpty: {
		// `main` lands a Load All of a folder with no audio file of its own as an import of nothing: the kit keeps
		// its one drum, the browser closes onto the clip view, and no error shows. Its sort area of no samples must not
		// be a zero-byte allocation, which our allocator answers with null (INSUFFICIENT_RAM).
		int32_t drums = 0;
		for (Drum* drum : static_cast<Kit*>(g_importEmptyClip->output)->drums()) {
			drums++;
		}
		const bool browserClosed = !browserOnTop();
		const bool onClipView =
		    deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kInstrumentClip);
		const bool released = !deluge::ports::load_gate_closed();
		printf("IM-EMPTY succeeded=%d drums=%d browserClosed=%d onClipView=%d released=%d listings=%d\n",
		       g_imEmptySucceeded ? 1 : 0, drums, browserClosed ? 1 : 0, onClipView ? 1 : 0, released ? 1 : 0,
		       deluge::storage::browse::folderImport.listingsRun());
		if (!g_imEmptySucceeded || drums != 1 || !browserClosed || !onClipView || !released) {
			g_report.fail("IM-EMPTY Load All on a folder with no audio file of its own did not land as main's: an "
			              "import of nothing, the kit's one drum kept, the browser closed onto the clip view");
		}
		break;
	}
	case Leg::ImportStall: {
		deluge_audio_load_set_latency_ms(0);
		SourceResources& source = static_cast<SoundInstrument*>(g_importSynthClip->output)->sourceResources[0];
		bool rangesKept = std::ssize(source.ranges) == std::ssize(g_imStallRangePaths);
		for (int32_t i = 0; rangesKept && i < std::ssize(source.ranges); i++) {
			rangesKept = static_cast<MultisampleRange*>(source.ranges.getElement(i))->sampleHolder.filePath
			             == g_imStallRangePaths[i];
		}
		bool reasonsKept = true;
		for (int32_t i = 0; i < 2; i++) {
			reasonsKept =
			    reasonsKept && g_imStallKept[i] != nullptr && g_imStallKept[i]->leaseCount() == g_imStallKeptLeases[i];
		}
		const bool menuClosed = !guestTop(deluge::ui::scenes::context_menu::kContextMenuSceneKind);
		const bool browserOpen = browserOnTop();
		const bool released = !deluge::ports::load_gate_closed();
		// How the import ended: on the async sample load's stall bound, not on some other failure.
		printf("SC-PROBE leg=import-stall giveUps=%d\n", deluge::storage::browse::folderImport.giveUps());
		printf("IM-STALL rangesKept=%d reasonsKept=%d menuClosed=%d browserOpen=%d released=%d\n", rangesKept ? 1 : 0,
		       reasonsKept ? 1 : 0, menuClosed ? 1 : 0, browserOpen ? 1 : 0, released ? 1 : 0);
		if (!rangesKept || !reasonsKept || !menuClosed || !browserOpen || !released) {
			g_report.fail(
			    "IM-STALL an import whose second file's load never answered did not abort cleanly: the synth's "
			    "ranges and the loaded files' reasons must be as they were, just the menu closed, the browser open, "
			    "and "
			    "the gate released");
		}
		break;
	}
	case Leg::ImportSkips: {
		// Every file the import read holds a reason only where a range binds it: a file it skipped holds none, so
		// nothing keeps it loaded (main #4996 releases the duplicate's; the pitchless one's is the same leak).
		auto* synth = static_cast<SoundInstrument*>(g_importSynthClip->output);
		SourceResources& source = synth->sourceResources[0];
		std::string held;
		int32_t bound = 0;
		for (const char* path : kImportSkipsFiles) {
			std::string name{path};
			Error error = Error::NONE;
			auto* sample = static_cast<Sample*>(
			    audioFileManager.getAudioFileFromFilename(name, false, &error, AudioFileType::SAMPLE));
			int32_t ranges = 0;
			for (int32_t i = 0; i < std::ssize(source.ranges); i++) {
				ranges += static_cast<MultisampleRange*>(source.ranges.getElement(i))->sampleHolder.audioFile == sample
				              ? 1
							  : 0;
			}
			bound += ranges;
			const uint32_t leases = sample != nullptr ? sample->leaseCount() : 0;
			printf("SC-PROBE leg=import-skips file=%s inMemory=%d ranges=%d leases=%u\n", path,
			       sample != nullptr ? 1 : 0, ranges, leases);
			if (sample != nullptr && static_cast<int32_t>(leases) != ranges) {
				held += std::string{" "} + path;
			}
		}
		const bool browserClosed = !browserOnTop();
		printf("IM-SKIPS ranges=%d bound=%d leaked=%s browserClosed=%d\n", static_cast<int>(std::ssize(source.ranges)),
		       bound, held.empty() ? "none" : held.c_str(), browserClosed ? 1 : 0);
		if (std::ssize(source.ranges) != 2 || bound != 2 || !held.empty() || !browserClosed) {
			g_report.fail("IM-SKIPS the import that skips a pitchless file and a duplicate note did not end with "
			              "two ranges, each skipped file holding no reason and each kept one the one its range "
			              "holds, and the browser closed");
		}
		break;
	}
	case Leg::ImportKit:
	case Leg::ImportMulti: {
		const ImportMark now = markImport();
		const int32_t sampleIo = now.sampleIo - g_importMark.sampleIo;
		const int32_t listingsRun = deluge::storage::browse::folderImport.listingsRun();
		printf("IM-TIER leg=%s listingsRun=%d sampleIo=%d\n", legName(g_leg), listingsRun, sampleIo);
		if (sampleIo != 0) {
			g_report.fail("IM-TIER leg=%s %d sample read(s) went to the card on the interaction tier -- a folder "
			              "import's loads belong on the interaction tier",
			              legName(g_leg), sampleIo);
		}
		if (listingsRun == 0) {
			g_report.fail("IM-TIER leg=%s no folder listing ran at all", legName(g_leg));
		}
		const bool browserClosed = !browserOnTop();
		if (g_leg == Leg::ImportKit) {
			auto* kit = static_cast<Kit*>(g_importKitClip->output);
			int32_t drums = 0;
			int32_t matched = 0;
			for (Drum* drum = kit->drum_at(drums); drum != nullptr; drum = kit->drum_at(++drums)) {
				if (drum->type != DrumType::SOUND) {
					continue;
				}
				auto* soundDrum = static_cast<SoundDrum*>(drum);
				AudioFileHolder* holder = firstHolder(*soundDrum, 0);
				printf("SC-PROBE leg=import-kit drum=%d name=%s path=%s bound=%d repeat=%d sideChain=%d\n", drums,
				       soundDrum->name().c_str(), holder != nullptr ? holder->filePath.c_str() : "",
				       (holder != nullptr && holder->audioFile != nullptr) ? 1 : 0,
				       static_cast<int>(deluge::instruments::classic::sample_playback(
				                            soundDrum->state(), deluge::instruments::classic::SourceId::A)
				                            .repeat_mode),
				       soundDrum->sideChainSendLevel);
				if (drums < kImportKitCount && holder != nullptr && holder->audioFile != nullptr
				    && soundDrum->name() == kImportKitNames[drums]
				    && holder->filePath == std::string{kImportKitFolder} + "/IMK_" + kImportKitNames[drums] + ".WAV") {
					matched++;
				}
			}
			auto* clip = static_cast<InstrumentClip*>(g_importKitClip);
			int32_t rowsWithDrum = 0;
			for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
				if (clip->noteRows[i].drum != nullptr) {
					rowsWithDrum++;
				}
			}
			checkSampleRows(*kit);
			printf("IM-KIT drums=%d matched=%d rowsWithDrum=%d edited=%d browserClosed=%d ticks=%d\n", drums, matched,
			       rowsWithDrum, kit->editedByUser ? 1 : 0, browserClosed ? 1 : 0, g_wait.ticks());
			if (drums != kImportKitCount || matched != kImportKitCount || rowsWithDrum < kImportKitCount
			    || !kit->editedByUser || !browserClosed) {
				g_report.fail(
				    "IM-KIT the kit import did not end with one drum per file in filename order, each named after "
				    "its file without the prefix, bound to it and with a NoteRow, the kit edited and the browser "
				    "closed");
			}
		}
		else {
			auto* synth = static_cast<SoundInstrument*>(g_importSynthClip->output);
			SourceResources& source = synth->sourceResources[0];
			const int32_t ranges = std::ssize(source.ranges);
			int32_t matched = 0;
			for (int32_t i = 0; i < ranges; i++) {
				auto* range = static_cast<MultisampleRange*>(source.ranges.getElement(i));
				const bool bound = range->sampleHolder.audioFile != nullptr;
				printf("SC-PROBE leg=import-multi range=%d top=%d path=%s bound=%d transpose=%d\n", i, range->topNote,
				       range->sampleHolder.filePath.c_str(), bound ? 1 : 0, range->sampleHolder.transpose);
				if (i < kImportMultiCount && bound && range->sampleHolder.filePath == kImportMultiFiles[i]
				    && range->topNote == kImportMultiTopNotes[i]
				    && range->sampleHolder.transpose == kImportMultiTransposes[i]) {
					matched++;
				}
			}
			// The range the import made current (`rangeChosen`), as the menu context keeps it: the guest has closed, so
			// no menu is open on it.
			const int32_t menuRange = deluge::ui::scenes::menu_scene().menu_context().range_index;
			const int32_t editorRange = menuRange >= 0 && menuRange < ranges ? menuRange : -1;
			printf(
			    "IM-MULTI ranges=%d matched=%d repeat=%d osc=%d edited=%d browserClosed=%d editorRange=%d ticks=%d\n",
			    ranges, matched, static_cast<int>(synth->config().sources[0].repeat_mode),
			    static_cast<int>(synth->oscType(0)), synth->editedByUser ? 1 : 0, browserClosed ? 1 : 0, editorRange,
			    g_wait.ticks());
			if (editorRange != kImportMultiCount / 2) {
				g_report.fail("IM-MULTI the menu context was not left on the middle range");
			}
			if (ranges != kImportMultiCount || matched != kImportMultiCount
			    || synth->config().sources[0].repeat_mode != SampleRepeatMode::Once
			    || synth->oscType(0) != OscType::Sample || !browserClosed) {
				g_report.fail(
				    "IM-MULTI the multisample import did not end with one range per file in pitch order, each "
				    "bound to its file with the top note today's importer gives it and the transpose its detection "
				    "gives "
				    "it, one-second files playing once, and "
				    "the browser closed");
			}
		}
		checkImportUndo();
		break;
	}
	case Leg::RandomizeGate: {
		deluge_audio_load_set_latency_ms(0);
		const bool released = !deluge::ports::load_gate_closed();
		if (released && g_rdGateWhileRunning) {
			// The same pad, now the gate is open: taken, then taken away again so the clip is as it was.
			g_rdGateEditTakenAfter = pressGateEditPad();
			(void)pressGateEditPad();
		}
		printf("RD-GATE whileRunning=%d secondWalkRefused=%d editPadRefused=%d editPadTakenAfter=%d released=%d "
		       "ticks=%d\n",
		       g_rdGateWhileRunning ? 1 : 0, g_rdGateSecondWalkRefused ? 1 : 0, g_rdGateEditRefused ? 1 : 0,
		       g_rdGateEditTakenAfter ? 1 : 0, released ? 1 : 0, g_wait.ticks());
		if (!g_rdGateWhileRunning) {
			g_report.fail(
			    "RD-GATE the walk had ended before its held load could land: a randomize must wait on its load "
			    "with the gate closed");
		}
		else if (!g_rdGateSecondWalkRefused || !g_rdGateEditRefused || !g_rdGateEditTakenAfter || !released) {
			g_report.fail(
			    "RD-GATE a second randomize or the edit pad was taken while the walk was out, or the gate stayed "
			    "closed once it ended");
		}
		break;
	}
	case Leg::RandomizeStall: {
		deluge_audio_load_set_latency_ms(0);
		auto* first = static_cast<SoundDrum*>(static_cast<Kit*>(g_kitClip->output)->drum_at(0));
		auto* second = static_cast<SoundDrum*>(static_cast<Kit*>(g_kitClip->output)->drum_at(1));
		auto* third = static_cast<SoundDrum*>(static_cast<Kit*>(g_kitClip->output)->drum_at(2));
		AudioFileHolder* kept = firstHolder(*first, 0);
		AudioFileHolder* held = firstHolder(*second, 0);
		const bool keptFirst = kept != nullptr && kept->audioFile != nullptr && kept->filePath == kRandomizeStallKept
		                       && first->name() == kRandomizeStallKeptName;
		const bool secondUnbound = held != nullptr && held->audioFile == nullptr;
		// Untouched: still named as the preset named it, which a randomize would have replaced with its file's name.
		const bool thirdUntouched = third->name() == kRandomizeDrums[2].name;
		const bool released = !deluge::ports::load_gate_closed();
		// How the walk ended: on the async sample load's stall bound, not on some other failure.
		printf("SC-PROBE leg=randomize-stall giveUps=%d\n", deluge::storage::load::randomizeDrums.giveUps());
		printf("RD-STALL keptFirst=%d secondUnbound=%d thirdUntouched=%d released=%d\n", keptFirst ? 1 : 0,
		       secondUnbound ? 1 : 0, thirdUntouched ? 1 : 0, released ? 1 : 0);
		if (!keptFirst || !secondUnbound || !thirdUntouched || !released) {
			g_report.fail(
			    "RD-STALL a walk whose second row's load never answered did not stop there: the first row must "
			    "keep its file, the second must be left unbound, the third untouched, and the gate released");
		}
		break;
	}
	case Leg::RandomizeCancelScan: {
		deluge_file_directory_set_latency_ms(0);
		SoundDrum* drum = kitDrum();
		AudioFileHolder* holder = (drum != nullptr) ? firstHolder(*drum, 0) : nullptr;
		const int32_t entered = deluge::storage::load::randomizeDrums.drainsEntered() - g_rdCancelDrainsEnteredBefore;
		const int32_t collected =
		    deluge::storage::load::randomizeDrums.drainsCollected() - g_rdCancelDrainsCollectedBefore;
		// The claim the rounds are for: a randomize made after them still gets a directory handle, so every handle
		// their cancelled opens produced went back. Nothing else in this leg can see a burned handle -- a drain that
		// collects and drops one looks identical from the outside until the slots run out.
		const bool landed =
		    holder != nullptr && holder->audioFile != nullptr && holder->filePath.rfind(kRandomizeFolder, 0) == 0;
		const bool released = !deluge::ports::load_gate_closed();
		printf("RD-CANCELSCAN rounds=%d entered=%d collected=%d drained=%d rowUntouched=%d landed=%d released=%d "
		       "ticks=%d\n",
		       g_rdCancelRound, entered, collected, g_rdCancelDrained, g_rdCancelRowUntouched ? 1 : 0, landed ? 1 : 0,
		       released ? 1 : 0, g_wait.ticks());
		if (g_rdCancelRound != kRandomizeCancelRounds || entered != kRandomizeCancelRounds) {
			// Without this the leg proves nothing: every claim below is about what a drain does, and a cancel that
			// found nothing outstanding never drains, so a leg whose cancels all come too late goes quietly green.
			g_report.fail("RD-CANCELSCAN only %d of %d walks were cancelled with the row's open still out, so the "
			              "drain ran %d time(s)",
			              g_rdCancelRound, kRandomizeCancelRounds, entered);
		}
		else if (collected != kRandomizeCancelRounds) {
			g_report.fail("RD-CANCELSCAN %d of %d drains never collected the handle their cancelled open produced",
			              kRandomizeCancelRounds - collected, kRandomizeCancelRounds);
		}
		else if (!landed) {
			g_report.fail(
			    "RD-CANCELSCAN a randomize made after %d cancelled opens did not bind a file from its folder: "
			    "either the handles those opens produced were never given back, or its load is queued behind one "
			    "an earlier leg left in the loader",
			    kRandomizeCancelRounds);
		}
		else if (g_rdCancelDrained != 0 || !g_rdCancelRowUntouched || !released) {
			g_report.fail("RD-CANCELSCAN a cancelled walk did more than discard: it must read no entries and leave the "
			              "row's holder and name as they were, and the gate must be released at the end");
		}
		break;
	}
	case Leg::RandomizeOne:
	case Leg::RandomizeAll: {
		const RandomizeMark now = markRandomize();
		const int32_t sampleIo = now.sampleIo - g_randomizeMark.sampleIo;
		const int32_t scansRun = deluge::storage::load::randomizeDrums.scansRun();
		printf("RD-TIER leg=%s scansRun=%d sampleIo=%d\n", legName(g_leg), scansRun, sampleIo);
		if (sampleIo != 0) {
			g_report.fail("RD-TIER leg=%s %d sample read(s) went to the card on the interaction tier -- a randomized "
			              "drum's load belongs on the interaction tier",
			              legName(g_leg), sampleIo);
		}
		if (scansRun == 0) {
			g_report.fail("RD-TIER leg=%s no randomizer scan ran at all", legName(g_leg));
		}

		int32_t randomized = 0;
		int32_t untouched = 0;
		int32_t index = 0;
		for (Drum* drum = static_cast<Kit*>(g_kitClip->output)->drum_at(index);
		     drum != nullptr && index < kRandomizeDrumCount;
		     drum = static_cast<Kit*>(g_kitClip->output)->drum_at(++index)) {
			AudioFileHolder* holder = firstHolder(*static_cast<SoundDrum*>(drum), 0);
			const bool eligible = (g_leg == Leg::RandomizeAll) ? (index < kRandomizeEligible) : (index == 0);
			const bool inFolder =
			    holder != nullptr && holder->audioFile != nullptr && holder->filePath.rfind(kRandomizeFolder, 0) == 0;
			const std::string& name = static_cast<SoundDrum*>(drum)->name();
			const bool namedAfterFile =
			    inFolder && holder->filePath.rfind(name.c_str()) != std::string::npos && !name.empty();
			printf("SC-PROBE leg=%s drum=%d path=%s name=%s\n", legName(g_leg), index,
			       holder != nullptr ? holder->filePath.c_str() : "", name.c_str());
			if (eligible) {
				randomized += (inFolder && namedAfterFile) ? 1 : 0;
			}
			else {
				untouched += (holder != nullptr && holder->filePath == g_randomizeRowPaths[index]) ? 1 : 0;
			}
		}
		const int32_t wantRandomized = (g_leg == Leg::RandomizeAll) ? kRandomizeEligible : 1;
		const int32_t wantUntouched = kRandomizeDrumCount - wantRandomized;
		if (g_leg == Leg::RandomizeOne) {
			printf("RD-ONE randomized=%d untouched=%d scans=%d ticks=%d\n", randomized, untouched,
			       (int)deluge::storage::load::randomizeDrums.scansRun(), g_wait.ticks());
			if (randomized != wantRandomized || untouched != wantUntouched) {
				g_report.fail(
				    "RD-ONE the selected drum did not end on a file from its own folder, named after it, with "
				    "every other row untouched");
			}
		}
		else {
			printf("RD-ALL randomized=%d untouched=%d scans=%d ticks=%d\n", randomized, untouched,
			       (int)deluge::storage::load::randomizeDrums.scansRun(), g_wait.ticks());
			if (randomized != wantRandomized || untouched != wantUntouched) {
				g_report.fail(
				    "RD-ALL an affect-entire randomize did not end with every unmuted row that has notes on a "
				    "file from its own folder, named after it, leaving the muted and empty rows alone");
			}
		}
		break;
	}
	case Leg::Done:
		break;
	}
}

/// One tick of a supersede leg: the browser ticked, and the moment the first auto-load claim's pitch detection is out,
/// the cursor moved on to the second file, which cancels that claim.
void tickSupersede() {
	if (g_supersedeFired || !deluge::storage::browse::sampleClaim.pitchPending()) {
		return;
	}
	g_supersedeFired = true;
	if (g_leg == Leg::SupersedeLoading) {
		// Its preview held: the claim the cursor left must go now, not when this preview lands.
		deluge_audio_load_set_latency_ms(kSupersedeHoldMs);
	}
	// The landed leg's second file is in memory, so its preview lands in the turn's own tick with the detection still
	// waiting for its cluster -- as on the device, where detection reads the card for longer than a graphics tick --
	// and asks for the next claim at once.
	const std::string_view second = supersedeSecond();
	if (!deluge::harness::guestTurnTo(second.substr(second.rfind('/') + 1))) {
		setupFailed(legName(g_leg), "the cursor could not be moved onto the second file");
	}
}

/// One tick of the cancel-loading leg: a few ticks into the held load, the browser's exit cancels the auto-load claim.
void tickCancelLoading() {
	if (g_cancelLoadingFired || ++g_cancelLoadingTicks < 3) {
		return;
	}
	g_cancelLoadingInFlight = deluge::storage::browse::sampleClaim.inFlight();
	guestBack();
	g_cancelLoadingFired = true;
}

/// One tick of the cancel leg.
///
/// A round lets the row's open reach the held directory channel, cancels the walk through the real user action --
/// returning to the clip view, the only caller of cancelWalk() -- and waits for the drain that cancel starts. After
/// the last round the hold comes off and the leg randomizes for real: that walk needs a directory handle, and the
/// rounds have asked for one more than there are.
void tickRandomizeCancel() {
	auto& walk = deluge::storage::load::randomizeDrums;
	if (g_rdCancelFinalPressed) {
		return; // the real walk is running; legEnded() waits for it
	}
	if (!g_rdCancelCancelled) {
		if (++g_rdCancelPasses < kRandomizeCancelPasses) {
			return; // this round's open has not reached the channel yet
		}
		deluge::app::root_focus_regained();
		g_rdCancelCancelled = true;
		return;
	}
	if (walk.draining()) {
		return; // waiting for the handle the cancelled open still produces
	}
	g_rdCancelRound++;
	g_rdCancelCancelled = false;
	g_rdCancelPasses = 0;
	if (g_rdCancelRound < kRandomizeCancelRounds) {
		pressRandomize(/*affectEntire=*/false);
		return;
	}
	// Read before the real walk runs: it reads a folder and rebinds the row, which is exactly what a cancelled one
	// must not have done.
	g_rdCancelDrained = walk.scansRun() - g_rdCancelScansBefore;
	SoundDrum* drum = kitDrum();
	AudioFileHolder* holder = (drum != nullptr) ? firstHolder(*drum, 0) : nullptr;
	g_rdCancelRowUntouched = holder != nullptr && holder->audioFile == nullptr
	                         && holder->filePath == kRandomizeFirstSample && drum->name() == kRandomizeDrums[0].name;
	deluge_file_directory_set_latency_ms(0);
	pressRandomize(/*affectEntire=*/false);
	g_rdCancelFinalPressed = true;
}

/// Whether the leg's item is a folder, which no favourite can hold (a favourite names a file).
bool legItemIsFolder() {
	return g_leg == Leg::ImportEmpty;
}

/// The file a leg's favourite holds: the leg's own, or for a folder item a file in the folder beside it, whose own
/// folder BACK leaves for the one the item is in.
const char* recallFile() {
	return legItemIsFolder() ? kImportKitFile : legFile();
}

/// What one step of bringing the browser to its item came to.
enum class LandState : uint8_t { Done, Waiting, GaveUp };

/// One step of bringing the browser to the leg's item, which it opened beside the file the sound holds: a favourite
/// holding the file recalled, and for a folder item BACK out of the file's folder and a turn onto the item.
/// @return Done when the browser is on the item or the leg is to go on regardless; Waiting while a step waits, or after
///         one that started a listing (the step goes back to the listing wait); GaveUp when the wait or the step bound
///         ran out, already reported.
LandState landStep() {
	const std::string target = legFile();
	if (guestSelectedPath() == target) {
		return LandState::Done;
	}
	if (g_browseSteps >= kMaxBrowseSteps) {
		g_report.fail("the browser never reached %s", target.c_str());
		return LandState::GaveUp;
	}
	const std::string_view dir = std::string_view{target}.substr(0, target.rfind('/'));
	const std::string_view current = deluge::ui::scenes::browser::browser_scene().current_dir();
	if (legItemIsFolder() && current == dir
	    && deluge::harness::guestTurnTo(std::string_view{target}.substr(dir.size() + 1))) {
		g_browseSteps++;
		return LandState::Done;
	}
	if (legItemIsFolder() && current.size() > dir.size() && current.starts_with(dir) && current[dir.size()] == '/') {
		g_browseSteps++;
		guestBack();
		startWait("a browser listing finishing", kMaxListingTicks);
		g_step = Step::Listing;
		return LandState::Waiting;
	}
	if (!deluge::harness::guestRecallFavourite(recallFile())) {
		// The favourites bank is still loading.
		return g_wait.poll(false) == WaitState::Expired ? LandState::GaveUp : LandState::Waiting;
	}
	g_browseSteps++;
	startWait("a browser listing finishing", kMaxListingTicks);
	g_step = Step::Listing;
	return LandState::Waiting;
}

void nextLeg() {
	// Whatever the leg did to a sound, its record, slot and snapshot say what it plays.
	g_report.count(deluge::harness::expectSongCoherent(*currentSong, legName(g_leg)));
	// SC-NOTICE: what the leg's claims and imports showed. A "Working" the leg raised is down by its end. What the leg
	// reported reaches the presenters first, as the shell's next tick would take it.
	deluge::app::ui_host().shell().drain_outcomes();
	printf("SC-NOTICE leg=%s seq=%s\n", legName(g_leg), g_noticeSeq.c_str());
	// An open held past the stall bound says the card's error, which the slicer's host carries to the browser.
	if (const std::string card_error = "E" + std::to_string(static_cast<int>(Error::SD_CARD));
	    g_leg == Leg::ShellSliceFail && g_noticeSeq.find(card_error) == std::string::npos) {
		g_report.fail("SC-NOTICE leg=%s gave up without saying %s (%s)", legName(g_leg), card_error.c_str(),
		              g_noticeSeq.c_str());
	}
	if (const size_t working = g_noticeSeq.rfind('W');
	    working != std::string::npos && g_noticeSeq.find('C', working) == std::string::npos) {
		g_report.fail("SC-NOTICE leg=%s ended with \"Working\" up (%s)", legName(g_leg), g_noticeSeq.c_str());
	}
	g_noticeSeq.clear();
	g_leg = static_cast<Leg>(static_cast<uint8_t>(g_leg) + 1);
	g_step = Step::Prepare;
	startWait("a claim from the leg before ending", kMaxLegTicks);
}

/// Whether the blank song's own preset request has landed. The boot song starts on the built-in default synth and asks
/// InstrumentLoad for the first SYNTHS preset on the interaction tier; a scenario that acted on the boot clip before
/// that landed would be working on an Instrument about to be replaced, which no user can do.
WaitState pollBoot() {
	return g_bootWait.poll(currentSong == nullptr
	                       || !(currentSong->blankPresetPending || deluge::storage::load::instrumentLoad.inFlight()));
}

void runTick() {
	if (checkKitUndoLoad() || checkTakeEvict()) {
		return;
	}
	if (g_leg == Leg::Synth && g_step == Step::Prepare) {
		// Only the first leg starts on the boot clip; later legs leave the loader alone for their own waits.
		switch (pollBoot()) {
		case WaitState::Pending:
			return;
		case WaitState::Met:
			break;
		case WaitState::Expired:
			g_leg = Leg::Done;
			return;
		}
	}
	if (g_leg == Leg::Done) {
		// SC-LISTING-TIER: each leg's browser, from its open to its first folder landed, made no card call on the
		// interaction tier.
		if (g_listingTier.report("SC-LISTING") != 0) {
			g_report.fail("LISTING-TIER a browser's listing made synchronous card calls on the interaction tier");
		}
		g_report.printResult();
		fflush(stdout);
		g_summaryPrinted = true;
		return;
	}
	switch (g_step) {
	case Step::Prepare:
		prepareLeg();
		g_step = Step::Open;
		break;
	case Step::Open:
		// A claim still in flight from the leg before -- one that timed out -- would act on this leg's clip.
		switch (g_wait.poll(!deluge::storage::browse::sampleClaim.inFlight())) {
		case WaitState::Pending:
			return;
		case WaitState::Met:
			break;
		case WaitState::Expired:
			nextLeg();
			return;
		}
		startWait("a browser listing finishing", kMaxListingTicks);
		g_browseSteps = 0;
		if (openLeg()) {
			// The randomizer legs press a pad in the clip view, and the slicer scene's host opens the file itself: no
			// listing, no file to select, no preview to draw.
			g_step = (isRandomize() || isShellSlice() || isOsc2Claim()) ? Step::Act : Step::Listing;
		}
		else {
			nextLeg();
		}
		break;
	case Step::Listing:
		switch (g_wait.poll(!listingBusy())) {
		case WaitState::Pending:
			return;
		case WaitState::Met:
			g_listingTier.close(); // the browser's opening listing has landed
			break;
		case WaitState::Expired:
			nextLeg();
			return;
		}
		startWait("the favourites bank loading", kMaxLegTicks);
		g_step = Step::Select;
		break;
	case Step::Select: {
		const LandState landed = landStep();
		if (landed == LandState::Waiting) {
			break;
		}
		if (landed == LandState::GaveUp) {
			nextLeg();
			break;
		}
		deluge::harness::guestHideKeyboard();
		const std::string selected = guestSelectedPath();
		printf("SC-SELECT leg=%s file=%s steps=%d\n", legName(g_leg), selected.c_str(), g_browseSteps);
		if (selected != legFile()) {
			g_report.fail("SELECT leg=%s the browser could not be brought to the leg's item", legName(g_leg));
			nextLeg();
			break;
		}
		startWait("the browser's preview landing on the file", kMaxLegTicks);
		// The resident-wavetable leg claims a file the preview has made resident as a Sample.
		g_step = (isSupersede() || g_leg == Leg::WaveTableResident || g_leg == Leg::WaveTableConverted)
		             ? Step::PreviewWait
		             : Step::Act;
		break;
	}
	case Step::PreviewWait: {
		// The legs that claim a previewed file wait for the browser's preview of it to land.
		const Sample* landed = previewedSample();
		const bool previewed = landed != nullptr && landed->filePath == legFile();
		if (!previewed) {
			guestTick();
		}
		switch (g_wait.poll(previewed)) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			printf("SC-PROBE leg=%s preview landed ticks=%d\n", legName(g_leg), g_wait.ticks());
			checkPreviewPlays();
			g_step = (g_leg == Leg::WaveTableConverted) ? Step::ResidentWait : Step::Act;
			startWait("the file becoming fully resident", kMaxLegTicks);
			break;
		case WaitState::Expired:
			nextLeg();
			break;
		}
		break;
	}
	case Step::ResidentWait: {
		// The converted leg claims a file every cluster of which is cached: ask for each until all are there at once.
		Sample* previewed = previewedSample();
		const bool resident =
		    previewed != nullptr && previewed->filePath == legFile() && acquireAllClusters(*previewed);
		switch (g_wait.poll(resident)) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			printf("SC-PROBE leg=%s fully resident ticks=%d\n", legName(g_leg), g_wait.ticks());
			g_step = Step::Act;
			break;
		case WaitState::Expired:
			nextLeg();
			break;
		}
		break;
	}
	case Step::Act:
		actLeg();
		startWait("the leg's claim ending",
		          (g_leg == Leg::Stall || g_leg == Leg::RandomizeStall || g_leg == Leg::ImportStall
		           || g_leg == Leg::PitchStall || g_leg == Leg::ShellSliceFail)
		              ? kMaxStallTicks
					  : kMaxLegTicks);
		g_step = Step::Wait;
		break;
	case Step::Wait:
		// The guest's own clock: a scene files what its load's end asks for (a browser closing) from its render, which
		// a frozen clock never asks for.
		if (deluge::harness::guestOpen()) {
			guestTick();
		}
		if (isSupersede()) {
			tickSupersede();
		}
		if (g_leg == Leg::CancelLoading) {
			tickCancelLoading();
		}
		if (g_leg == Leg::ImportGate) {
			tickImportGate();
		}
		if (isRandomize() && deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kInstrumentClip)) {
			// A randomize may walk on the clip view's graphics routine: ticked here, as the slice legs tick the
			// slicer's.
			deluge::app::root_frame();
			if (g_leg == Leg::RandomizeGate) {
				tickRandomizeGate();
			}
			if (g_leg == Leg::RandomizeCancelScan) {
				tickRandomizeCancel();
			}
		}
		if (isShellSlice()) {
			tickShellSlice();
		}
		switch (g_wait.poll(legEnded())) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			checkLeg();
			nextLeg();
			break;
		case WaitState::Expired:
			nextLeg();
			break;
		}
		break;
	}
}

} // namespace

extern "C" {

void deluge_scenario_sample_claim_begin(void) {
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_noticeSeq.clear();
	deluge::base::notify::set_notice_observer(&recordNotice);
	g_leg = Leg::Synth;
	g_step = Step::Prepare;
	g_stepDone = false;
	g_summaryPrinted = false;
	g_report.reset();
	g_bootWait = Wait{g_report, "the boot song's preset arriving", kMaxBootTicks};
	startWait("a claim from the leg before ending", kMaxLegTicks);
	g_synth = nullptr;
	g_kitClip = nullptr;
	g_audioClip = nullptr;
	g_tierMark = {};
	g_gateMoved = false;
	g_gateClaimOut = false;
	g_supersedeFired = false;
}

bool deluge_scenario_sample_claim_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_sample_claim_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}
	g_stepDone = false;
	runTick();
	// Nothing this tick queued runs anywhere else: the step is done when the tick returns.
	g_stepDone = true;
}

bool deluge_scenario_sample_claim_step_done(void) {
	if (runPendingFixture()) {
		return false;
	}
	return g_stepDone;
}

int32_t deluge_scenario_sample_claim_failures(void) {
	return g_report.failures();
}

} // extern "C"
