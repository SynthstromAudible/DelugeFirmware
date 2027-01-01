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
/// @brief Host-only C ABI for the preset-load gate: load synth and kit presets through the real preset browser into a
///        clip, a kit row and a clone, and report what each load bound and on which tier its card work began.
///
/// @note Runs as a step machine: each `dispatch_step()` runs one stage inline on the calling tick, and the platform
///       driver waits for `step_done()` -- which first runs any fixture builds the stage queued -- before dispatching
///       again.
///
/// @note `DELUGE_HOST`-only, compiled into `deluge_app` (the harness directory is globbed into the app's sources).

#include "app/hosts.h"
#include "base/notify/notice_queue.h"
#include "board_layout.hpp"
#include "effects/words.h"
#include "libdeluge/file_io.h"
#include "memory/heaps.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_held.h"
#include "ports/clip_transition_running.h"
#include "ports/engine_host.h"
#include "ports/view.h"
#include "processing/engines/audio_engine.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "scenarios/guest_drive.h"
#include "scenarios/slot_coherence.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "scenarios/support/tier_window.h"
#include "storage/preset_acquisition.h"
#include "support/held_gestures.h"
#include "support/shell_drive.h"
#include "support/sound_fixtures.h"
#include "ui/scenes/root_kinds.h"

#include "app/ui_host.h"
#include "definitions_cxx.hpp"
#include "io/file.hpp"
#include "libdeluge/audio_load.h"     // deluge_audio_load_set_latency_ms
#include "libdeluge/file_bytes.h"     // deluge_file_bytes_set_latency_ms
#include "libdeluge/file_directory.h" // deluge_file_directory_set_latency_ms
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "ports/clip_output.h"
#include "ports/clip_screen.h"
#include "ports/host_lister.h"
#include "ports/instance_lookup.h"
#include "ports/instrument_clip_view.h"
#include "ports/load_browser_opens.h"
#include "ports/notify_drain.h"
#include "ports/preset_load.h"
#include "ports/session_edits.h"
#include "ports/session_root.h"
#include "ports/track_audition.h"
#include "ports/track_edits.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/sound/source_resources.h"
#include "scenarios/preset_fixture_loader.h"
#include "storage/audio/audio_file_holder.h"
#include "storage/browse/walks/preset_navigation.h"
#include "storage/browse/walks/preset_walk.h"
#include "storage/byte_channel.h" // bytes::interactionTierIo
#include "storage/directory_open.h"
#include "storage/flash_storage.h"
#include "storage/load/instrument_load.h"
#include "storage/load/preset_acquirer.h"
#include "storage/load/preset_load_session.h"
#include "storage/multi_range/multi_range.h"
#include "storage/storage_manager.h"
#include "ui/scenes/bind/ports/preset_load.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/browser/browser_scene.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/preset_load/preset_load_scene.h"
#include "ui/scenes/session/session_scene.h"
#include "util/functions.h" // getInstrumentFolder

#include "board_layout.hpp"
#include "effects/state.h"
#include "effects/words.h"
#include "memory/heaps.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "storage/load/song_actions.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/track_edits.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

import deluge.serialization.value;
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;
import deluge.ui.shell.surfaces;

// The GUI headers above reach `third_party/printf/printf.h`, which soft-aliases printf to an implementation this
// harness has no `putchar_` for -- every line below would become an undefined symbol at link time.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(preset_load);

/// Drives the session's and the arranger's acquisition gestures for the AQ legs: each makes the call into the host the
/// scene's press or turn makes.
class PresetAcquireProbe {
	/// @brief The track kind the scene asks the host for, for @p type.
	static deluge::project::TrackKind kindOf(OutputType type) {
		using deluge::project::TrackKind;
		switch (type) {
		case OutputType::KIT:
			return TrackKind::KIT;
		case OutputType::MIDI_OUT:
			return TrackKind::MIDI_OUT;
		case OutputType::CV:
			return TrackKind::CV;
		case OutputType::AUDIO:
			return TrackKind::AUDIO;
		default:
			return TrackKind::SYNTH;
		}
	}

public:
	/// An empty pad pressed in Rows layout: the new-track gesture, making a track of @p type (the session scene's
	///        call into the host for it).
	static void pressEmptyRow(int32_t yDisplay, OutputType type = OutputType::SYNTH, int32_t /*velocity*/ = 1) {
		currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
		currentSong->persistentView.songViewYScroll = 0;
		deluge::ui::scenes::spec::stage({});
		(void)deluge::ports::session_edits().create_clip(kindOf(type),
		                                                 deluge::ui::scenes::bind::ClipPlace{.row = yDisplay});
	}

	/// The pad at @p yDisplay let go, in Rows layout: the scene's press, nothing of the host's.
	static void releaseRow(int32_t /*yDisplay*/) {}

	/// An empty row's pad pressed on the session view, which makes a synth track there (its press, ticked).
	static void pressRowOnView(int32_t yDisplay) {
		currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
		currentSong->persistentView.songViewYScroll = 0;
		FlashStorage::defaultUseLastClipType = false;
		FlashStorage::defaultNewClipType = OutputType::SYNTH;
		// The pads are the transition's until it ends, as on the device: a tap that entered a clip is still animating.
		for (int32_t t = 0; t < 200 && deluge::gui::clip_transition_running(); t++) {
			deluge::harness::guestTick();
		}
		deluge::harness::guestPad(0, static_cast<uint8_t>(yDisplay), 64, 1);
	}

	/// The session view's row pad at @p yDisplay let go (its release, ticked).
	static void releaseRowOnView(int32_t yDisplay) {
		deluge::harness::guestPad(0, static_cast<uint8_t>(yDisplay), 0, 1);
	}

	/// Let go of whatever clip press a gesture left held, and go back to Rows layout.
	static void releasePress() {
		deluge::ui::scenes::spec::stage({});
		currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
	}

	/// @p source copied onto the grid's new-track column, in its own section (the scene's call into the host).
	static bool cloneIntoEmptyColumn(Clip* source) {
		currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
		deluge::ui::scenes::spec::stage({});
		(void)deluge::ports::session_edits().clone_clip(
		    deluge::project::ClipAddress{.clip_id = source->id()},
		    deluge::ui::scenes::bind::ClipPlace{.section = static_cast<uint8_t>(source->section())});
		return true;
	}

	/// The select encoder turned while @p clip's grid pad is held: its track's preset stepped (the scene's call into
	///        the host).
	static bool turnInGrid(Clip* clip, int8_t offset) {
		currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
		(void)deluge::ports::track_edits().navigate_preset(deluge::project::ClipAddress{.clip_id = clip->id()}, offset);
		return true;
	}

	/// The select encoder turned while @p output's arranger row is auditioned: its track's preset stepped (the
	///        arranger scene's call into the host).
	static void turnInArranger(Output* output, int8_t offset) {
		auditioned_ = deluge::ports::track_of(*output);
		deluge::ports::track_edits().step_track_preset(*auditioned_, offset);
	}

	/// Let go of the arranger row's audition.
	static void endArrangerAudition() {
		if (const std::optional<deluge::project::TrackId> track = std::exchange(auditioned_, std::nullopt)) {
			deluge::ports::end_track_audition(*track);
		}
	}

private:
	/// The track whose arranger row a turn auditioned.
	static inline std::optional<deluge::project::TrackId> auditioned_;
};

namespace {
/// Each leg's browser, from its open to its first folder landed.
deluge::harness::TierWindow g_listingTier;
} // namespace

namespace {

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

/// Each leg's samples, in folders of their own (see pack_preset_load_image in the harness).
constexpr const char* kSynthSample = "SAMPLES/PL/PLSYN.WAV";
constexpr const char* kKitSamples[] = {"SAMPLES/PL/PLKA.WAV", "SAMPLES/PL/PLKB.WAV", "SAMPLES/PL/PLKC.WAV"};
constexpr const char* kKitDrumNames[] = {"PLKA", "PLKB", "PLKC"};
constexpr int32_t kKitDrumCount = 3;
constexpr const char* kRowSample = "SAMPLES/PL/PLROW.WAV";
constexpr const char* kCloneSample = "SAMPLES/PL/PLCLN.WAV";
constexpr const char* kBaseKitSample = "SAMPLES/PL/PLBASE.WAV";

/// The presets, written through the firmware's own serialisers in the first leg's preparation.
constexpr const char* kSynthPreset = "SYNTHS/PLSYN.XML";
constexpr const char* kSynthName = "PLSYN";
constexpr const char* kKitPreset = "KITS/PLKIT.XML";
constexpr const char* kKitName = "PLKIT";
constexpr const char* kRowPreset = "SYNTHS/PLROW.XML";
constexpr const char* kRowName = "PLROW";
constexpr const char* kClonePreset = "SYNTHS/PLCLN.XML";
constexpr const char* kCloneName = "PLCLN";
/// The kit clip's own one-drum preset, the one the new-kit-track gesture picks up: it sorts before kKitPreset.
constexpr const char* kBaseKitPreset = "KITS/PLBASE.XML";

/// The race leg's synth preset: cloned without waiting for the selection's scroll-load.
constexpr const char* kRacePreset = "SYNTHS/PLRACE.XML";

/// Reachable ONLY by descending into a subfolder. The walk's recursion has no other coverage:
/// every other gate reaches depth 1 and the reference card's SYNTHS is flat, so a
/// walk that silently stopped recursing would look perfect until a user with subfolders found
/// their presets gone.
/// The walk starts HERE: a folder with no presets of its own, only a subfolder. That is what forces
/// the descent -- with a usable preset at the start folder the walk returns it and never recurses,
/// which is why this leg cannot simply search SYNTHS.
constexpr const char* kWalkStartDir = "SYNTHS/WALK";
constexpr const char* kNestedPreset = "SYNTHS/WALK/ZNEST/PLNEST.XML";
/// The folder the nested preset lives in: where a correct search must END.
constexpr const char* kNestedPresetDir = "SYNTHS/WALK/ZNEST";
constexpr const char* kNestedSample = "SAMPLES/PL/PLNEST.WAV";
/// What the walk must find: only a descent can produce it.
constexpr const char* kNestedFilename = "PLNEST.XML";
/// Subfolders the walk's start folder holds: 24 empty fillers plus ZNEST, which sorts last.
constexpr int32_t kWalkFolderCount = 25;
constexpr const char* kRaceSample = "SAMPLES/PL/PLRACE.WAV";
constexpr const char* kRaceName = "PLRACE";
/// The supersession leg's kits: a heavy one whose samples nothing loads before it, and a light one scrolled on to. Both
/// sort after PLBASE, so neither is the kit clip's own.
constexpr const char* kHeavyPreset = "KITS/PLHEAVY.XML";
constexpr const char* kHeavyName = "PLHEAVY";
constexpr const char* kHeavySamples[] = {"SAMPLES/PLH/PLHA.WAV", "SAMPLES/PLH/PLHB.WAV", "SAMPLES/PLH/PLHC.WAV"};
constexpr const char* kHeavyDrumNames[] = {"PLHA", "PLHB", "PLHC"};
constexpr const char* kLitePreset = "KITS/PLLITE.XML";
constexpr const char* kLiteName = "PLLITE";
constexpr const char* kLiteSample = "SAMPLES/PLL/PLLITE.WAV";
/// The gate and stall legs' synth presets, each naming a sample nothing loads before it.
constexpr const char* kGatePreset = "SYNTHS/PLGATE.XML";
constexpr const char* kGateName = "PLGATE";
constexpr const char* kGateSample = "SAMPLES/PLG/PLGATE.WAV";
constexpr const char* kStallPreset = "SYNTHS/PLSTALL.XML";
constexpr const char* kStallName = "PLSTALL";
constexpr const char* kStallSample = "SAMPLES/PLS/PLSTALL.WAV";
/// How long the loader holds each load in the supersession and gate legs, and in the stall leg.
constexpr uint32_t kHoldMs = 400;
constexpr uint32_t kStallHoldMs = 30000;
/// How long the byte channel holds each operation while a leg needs a document read still out on its next tick: the
/// revert's and the blank song's preset, each staged in a few operations. The load runs when its channel answers, so
/// with no hold it can land before the scenario ticks again.
constexpr uint32_t kDocumentHoldMs = 20;
/// Scenario ticks the stall leg's commit may take to give up before it is called wedged: far past its stall bound.
constexpr int32_t kMaxStallTicks = 20000;

/// Scenario ticks a browser listing may take before it is called wedged.
constexpr int32_t kMaxListingTicks = 20000;
/// Scenario ticks a load may take before it is called wedged.
constexpr int32_t kMaxLegTicks = 2000;
/// Pinned: the name Shift+SYNTH's slot scan gives the new synth on this fixture.
constexpr const char* kAqSlotName = "SYNT1";
/// A kit subfolder bigger than a navigation window (FILE_ITEMS_MAX_NUM_ELEMENTS_FOR_NAVIGATION, 20), so a navigate
/// in it reads a trimmed window. NAV00..NAV24.
constexpr const char* kNavDir = "KITS/AQNAV";
constexpr int32_t kNavCount = 25;
constexpr const char* kNavFirst = "NAV00";
constexpr const char* kNavLast = "NAV24";
/// Three turns on from kNavLast made at once: the first loading, the second waiting behind it and the third added to
/// the second, they land three on, round the end.
constexpr const char* kNavThreeOn = "NAV02";
/// On from kNavThreeOn, on again and back, at once: the turn back cancels the one waiting, and the first turn's preset
/// is where they land.
constexpr const char* kNavOnAndBack = "NAV03";
/// On from kNavOnAndBack by a two-detent turn with nothing loading: one preset on, as main's first move is.
constexpr const char* kNavOneOn = "NAV04";
/// The synth clip turned twice, the second turn waiting behind the first, and the kit turned: the kit turn replaces the
/// synth's waiting one rather than adding to it, and moves one preset on from kNavOneOn.
constexpr const char* kNavPastOtherOutput = "NAV05";
/// A two-detent turn made while the synth clip's turn loads: main's detents pile up only behind a turn of the same
/// output, so it moves one preset, from kNavPastOtherOutput.
constexpr const char* kNavBehindOther = "NAV06";
/// The pile's edges. From kNavPileFrom, on and then three more at once: the first lands on NAV23, in a window read from
/// NAV22 that ends at the folder's end, and three past that is past the end, which main answers with the folder's
/// first preset.
constexpr const char* kNavPileFrom = "NAV22";
constexpr const char* kNavPileWrapped = "NAV00";
/// From kNavPileWrapped, on and then seventy more at once: the pile moves from the landed NAV01 by all seventy, past
/// the folder's end to its start, which is NAV01, the clip's NAV00 left out as it plays in the session. `main` reads
/// again at its 20-entry window's edge and takes the preset past NAV01, NAV02, dropping the rest of the pile.
constexpr const char* kNavPileReadAgain = "NAV01";
constexpr int32_t kNavLongPile = 70;
/// From kNavPileBackFrom, back and then three more back at once: the first lands on NAV09, the last entry of the window
/// read leftwards from NAV10, and the pile moves from there.
constexpr const char* kNavPileBackFrom = "NAV10";
constexpr const char* kNavPileBack = "NAV06";
/// A pile whose landing is an Instrument in memory moves from that Instrument, found by it. The clip's kit,
/// renamed kNavHibernateName and edited, hibernates when a turn back replaces it with kNavHibernateTurn. Then from
/// kNavInstrumentFrom, on lands on NAV03; two more, made behind it, land on the hibernating kit; thirty
/// more, made behind that, move from it by all thirty, past the folder's end to its start, NAV00. `main` reads
/// again at its 20-entry window's edge from NAV03 and takes the first preset past it, NAV04.
constexpr const char* kNavHibernateName = "NAV05";
constexpr const char* kNavHibernateTurn = "NAV04";
constexpr const char* kNavInstrumentFrom = "NAV02";
constexpr int32_t kNavInstrumentPile = 2;
constexpr int32_t kNavPastWindowPile = 30;
constexpr const char* kNavFromInstrument = "NAV00";
/// A pile behind a turn whose load fails: main's `doPresetNavigation` returns the error, and the detents that piled up
/// arrive as a turn of their own, which moves one preset from the clip's own kit. kNavFailDir holds FAIL0..FAIL4, of
/// which kNavFailBroken is no preset at all: from kNavFailFrom, a turn on, and two more made while its load reads the
/// broken document, both reach it, and the clip keeps its kit.
constexpr const char* kNavFailDir = "KITS/AQNAVFAIL";
constexpr int32_t kNavFailCount = 5;
constexpr const char* kNavFailFrom = "FAIL0";
constexpr const char* kNavFailBroken = "KITS/AQNAVFAIL/FAIL1.XML";
/// A pile behind a turn whose document loads: main's `doPresetNavigation` takes the pending detents once the document
/// is read and before `loadAllAudioFiles`, so the preset turned past never loads its samples. From kNavLoadedFrom, a
/// turn on onto FAIL3, and one more made while its document is read, land on kNavLoadedLands with one sample load.
constexpr const char* kNavLoadedFrom = "FAIL2";
constexpr const char* kNavLoadedLands = "FAIL4";
/// A pile whose walk fails: main's `doPresetNavigation` returns the error before it takes the detents that piled up
/// behind it, and they arrive as a turn of their own, which moves one preset from the clip's own kit. kNavGoneDir holds
/// GONE0..GONE3: from kNavGoneFrom, a turn on and one more at once. The first lands on GONE1, and the second's walk
/// reads its window again with the folder renamed to kNavGoneAway, so it fails. A third turn, made behind that walk,
/// starts once the error is shown, with the folder back: one on from the clip's kit is kNavGoneLands, where one on
/// from GONE1, the landing the failed walk moved from, would be GONE2.
constexpr const char* kNavGoneDir = "KITS/AQNAVGONE";
constexpr const char* kNavGoneAway = "KITS/AQNAVGONX";
constexpr int32_t kNavGoneCount = 4;
constexpr const char* kNavGoneFrom = "GONE0";
constexpr const char* kNavGoneLands = "GONE1";
/// Each folder open of that act held this long, so the second turn's walk is still reading when the first's preset
/// lands, and the third turn can be made behind it.
constexpr uint32_t kNavReadHoldMs = 50;
/// A pile carries the wraps its landing made, as main's `wrapped` survives its pending detents
/// (`LoadInstrumentPresetUI::doPresetNavigation`
/// (`origin/main:src/deluge/gui/ui/load/load_instrument_preset_ui.cpp`)): instruments already in the song are passed
/// over until the second wrap. kNavWrapDir holds WRAP0..WRAP4, few enough for one window. The clip's kit is WRAP4, and
/// another kit of the song, its clips not active in session, is WRAP0, so every read lists WRAP0 (in the song) and
/// WRAP1..WRAP3. On from WRAP4 reads past the end, starts again from the folder's start, passes WRAP0 and lands on
/// WRAP1. Three more, piled behind it, wrap once, pass WRAP0 and land on WRAP3. One more, piled behind that, wraps a
/// second time and takes the in-song kit; a pile that forgot its landing's wrap would pass it again and land on WRAP1.
///
/// Run twice: on the walk itself, and then as turns of the clip's held grid pad, the second made with the first out and
/// the third behind the pile's walk, so InstrumentLoad hands each pile its landing's wraps. A landing on an in-song
/// instrument only happens where the walk passes them over, which is a turn from the session or arranger view (main's
/// `Song::navigateThroughPresetsForInstrument`); the clip view's turn goes through `View::changeInstrument`, which does
/// not reach that freeze. From those views main's `Song::replaceInstrument` freezes with i009 on an instrument already
/// in the song; ours leaves the clip on the kit it had, its name on the OLED and no working notice up, as a walk that
/// found nowhere to go does, so the turns end with the clip still on kNavWrapFrom.
constexpr const char* kNavWrapDir = "KITS/AQWRAP";
constexpr int32_t kNavWrapCount = 5;
constexpr const char* kNavWrapFrom = "WRAP4";
constexpr const char* kNavWrapInSong = "WRAP0";
constexpr int32_t kNavWrapPile = 3;
/// AqChangeCases' remembered kit presets: one there, one absent (sorting just after NAV05), one in a folder that
/// does not exist.
constexpr const char* kChangeNamed = "NAV05";
constexpr const char* kChangeAbsent = "NAV05X";
constexpr const char* kChangeMissingDir = "KITS/NOSUCH";
/// Pinned: where the named and the absent-name confirms land.
constexpr const char* kChangeNamedLands = "NAV05";
constexpr const char* kChangeNextLands = "NAV06";
/// Pinned: where the whole-type Unlaunched search lands.
constexpr const char* kChangeMissingLands = "AQKB";
static_assert(kNavCount > 20, "the folder must overflow main's 20-entry navigation window");

enum class Leg : uint8_t {
	BlankBoot,
	Synth,
	/// The preset search over the nested walk fixture, run through PresetWalk and ticked from here, on the
	/// interaction tier. Placed right after Synth because Synth's prepare writes the fixture.
	WalkMachine,
	Kit,
	Row,
	Clone,
	Race,
	Supersede,
	Gate,
	AqNew,
	AqChange,
	AqNavigate,
	AqSupersede,
	AqRefuse,
	AqClone,
	/// The new-track pad let go before its acquisition lands: quickly (a tap enters the clip), not at all (the clip
	/// is held), slowly (neither), quickly with another clip held since (the held gesture keeps the UI), and quickly
	/// with a second press queued behind it (that press's completion holds its own clip).
	AqTap,
	AqNavWrap,
	AqChangeCases,
	RevertCard,
	RevertMemory,
	Stall,
	AqStall,
	RevertStall,
	MidiDef,
	BlankClear,
	BlankEdited,
	/// Its held directory open outlives the leg, and would answer PENDING to any later read of SYNTHS -- so the
	/// only leg after it reads a folder nothing else asks for.
	AqSlotStall,
	/// Last. Queued behind AqSlotStall's held open, on a path of its own: the channel keys answers by path, so a
	/// navigate of SYNTHS here would collect AqSlotStall's open when its hold ended.
	AqNavStall,
	/// Last. A remembered kit folder of its own, for the same reason as AqNavStall.
	AqChangeStall,
	Done
};
enum class Step : uint8_t { Prepare, Open, Listing, Select, SelectWait, Settle, Act, Wait };

Leg g_leg = Leg::Synth;
Step g_step = Step::Prepare;
bool g_stepDone = false;
bool g_summaryPrinted = false;
ScenarioReport g_report{"PL"};
/// The wait of the stage running; each stage that waits starts a fresh one.
Wait g_wait{g_report, "a load from an earlier leg ending", kMaxStallTicks};

void startWait(const char* what, int32_t budgetTicks) {
	g_wait = Wait{g_report, what, budgetTicks};
}
SoundInstrument* g_synth = nullptr;
Clip* g_synthClip = nullptr;
Clip* g_kitClip = nullptr;
/// The clip AQ-NEW's new-track gesture makes, which AQ-CHANGE, AQ-NAVIGATE, AQ-SUPERSEDE and AQ-CLONE act on.
Clip* g_aqClip = nullptr;
int32_t g_outputsBefore = 0;
/// The kit row leg's NoteRow index, recorded when it opens: loading into a row replaces that row's drum, which the kit
/// then keeps at the end of its list rather than first.
int32_t g_rowIndex = -1;

/// Whether the supersession leg saw the heavy kit swapped into the kit clip on any tick.
bool g_heavySwapped = false;
/// The song's orphaned param managers when the supersession leg selected the heavy kit.
int32_t g_orphansBefore = 0;
/// The sample loads begun when the supersession leg selected the heavy kit: it scrolls on only once the heavy kit's own
/// has begun, so a kit has been parsed and is out loading when the scroll cancels it.
int32_t g_heavyLoadsBefore = 0;
/// The blank-song legs: the built-in synth a song with no preset starts on, and when a leg that acquires nothing is
/// settled. The tick count is part of what settled means for a leg that asks for no preset, not a bound on a wait.
constexpr const char* kDefaultSynthName = "0";
constexpr int32_t kBlankSettleTicks = 120;

/// The MIDI device-definition leg: the file it writes through the firmware, and the CC it labels in it.
constexpr const char* kMidiDefinition = "MIDI_DEVICES/DEFINITION/MDTEST.XML";
constexpr int32_t kMidiDefinitionCC = 74;
constexpr const char* kMidiDefinitionLabel = "CUTOFF";
int32_t g_midiDefReadsBefore = 0;

/// The revert legs: the clip's original, read as the leg opens, and what the exit was seen to do.
std::string g_revertName{};
std::string g_revertSample{};
bool g_revertTried = false;
bool g_revertClosedAtOnce = false;
bool g_revertGateClosed = false;
int32_t g_revertGiveUpsBefore = 0;

/// What the gate leg saw: whether its presses were tried, whether the commit was still out, and whether each was
/// refused.
bool g_gateTried = false;
bool g_gateWhileRunning = false;
bool g_gateTypeRefused = false;
bool g_gateEncoderRefused = false;

/// A leg's card work, read when the leg opens the browser: the loads' document reads and sample loads, and the
/// interaction tier's blocking sample reads.
struct TierMark {
	int32_t documentReads = 0;
	int32_t sampleLoads = 0;
	int32_t sampleIo = 0;
};
TierMark g_tierMark{};

const char* legName(Leg leg) {
	switch (leg) {
	case Leg::Synth:
		return "synth";
	case Leg::WalkMachine:
		return "walk-machine";
	case Leg::Kit:
		return "kit";
	case Leg::Row:
		return "row";
	case Leg::Clone:
		return "clone";
	case Leg::Race:
		return "race";
	case Leg::Supersede:
		return "supersede";
	case Leg::Gate:
		return "gate";
	case Leg::AqNew:
		return "aq-new";
	case Leg::AqChange:
		return "aq-change";
	case Leg::AqNavigate:
		return "aq-navigate";
	case Leg::AqSupersede:
		return "aq-supersede";
	case Leg::AqRefuse:
		return "aq-refuse";
	case Leg::AqClone:
		return "aq-clone";
	case Leg::AqTap:
		return "aq-tap";
	case Leg::AqNavWrap:
		return "aq-nav-wrap";
	case Leg::AqChangeCases:
		return "aq-change-cases";
	case Leg::RevertCard:
		return "revert-card";
	case Leg::RevertMemory:
		return "revert-memory";
	case Leg::RevertStall:
		return "revert-stall";
	case Leg::MidiDef:
		return "midi-def";
	case Leg::BlankBoot:
		return "blank-boot";
	case Leg::BlankClear:
		return "blank-clear";
	case Leg::BlankEdited:
		return "blank-edited";
	case Leg::Stall:
		return "stall";
	case Leg::AqStall:
		return "aq-stall";
	case Leg::AqNavStall:
		return "aq-nav-stall";
	case Leg::AqChangeStall:
		return "aq-change-stall";
	case Leg::AqSlotStall:
		return "aq-slot-stall";
	case Leg::Done:
		return "done";
	}
	return "?";
}

/// Whether the leg backs out of the browser, reverting to the clip's original.
bool isRevertLeg(Leg leg) {
	return leg == Leg::RevertCard || leg == Leg::RevertMemory || leg == Leg::RevertStall;
}

bool setupFailed(const char* leg, const char* what) {
	g_report.fail("SETUP leg=%s %s", leg, what);
	return false;
}

/// Names the leg a wait expired in: evidence only, the wait has counted the failure.
void probeExpired() {
	printf("PL-PROBE leg=%s expired\n", legName(g_leg));
}

TierMark markTier() {
	return {deluge::storage::load::instrumentLoad.documentReads(), deluge::storage::load::instrumentLoad.sampleLoads(),
	        deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::SampleLoad)};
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

AudioFileHolder* firstHolder(Sound& sound, int32_t s) {
	MultiRange* range = sound.getOrCreateFirstRange(s);
	return (range != nullptr) ? range->getAudioFileHolder() : nullptr;
}

int32_t countOutputs() {
	int32_t outputs = 0;
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		outputs++;
	}
	return outputs;
}

// ── Fixture construction ─────────────────────────────────────────────────────

/// Write @p instrument's document to @p path through the firmware serialiser.
bool writeInstrumentDocument(Instrument& instrument, const char* path, const char* closingTag) {
	Error error = StorageManager::createXMLFile(path, smSerializer, /*mayOverwrite=*/true, /*displayErrors=*/false);
	if (error != Error::NONE) {
		return setupFailed(legName(g_leg), "a preset file could not be created");
	}
	instrument.writeToFile(nullptr, currentSong);
	error = GetSerializer().closeFileAfterWriting(path, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n", closingTag);
	return error == Error::NONE || setupFailed(legName(g_leg), "a preset file could not be closed");
}

/// @brief Rewrite the preset at @p path in the form a firmware without the delay type saves it.
///
/// Each delay's `type` becomes the `analog` flag it replaced, so the delays' types are worked out when the preset
/// loads.
/// @param path Preset file to rewrite in place.
/// @return Whether the file was read back and rewritten; a failure is reported against the current leg.
bool writeLegacyDelay(const char* path) {
	std::string text;
	{
		auto opened = deluge::io::File::open(path, DELUGE_FILE_READ);
		if (!opened.has_value()) {
			return setupFailed(legName(g_leg), "a preset could not be read back");
		}
		auto size = opened->size();
		if (!size.has_value() || *size == 0) {
			return setupFailed(legName(g_leg), "a preset could not be read back");
		}
		text.resize(*size);
		auto read = opened->read(std::as_writable_bytes(std::span{text}));
		std::ignore = opened->close();
		if (!read.has_value() || read->size() != *size) {
			return setupFailed(legName(g_leg), "a preset could not be read back");
		}
	}
	for (const auto& [word, flag] :
	     {std::pair{"type=\"off\"", "analog=\"0\""}, std::pair{"type=\"digital\"", "analog=\"0\""},
	      std::pair{"type=\"analog\"", "analog=\"1\""}}) {
		for (std::size_t at = text.find(word); at != std::string::npos; at = text.find(word, at)) {
			text.replace(at, std::string_view{word}.size(), flag);
		}
	}
	auto opened = deluge::io::File::open(path, DELUGE_FILE_WRITE_CREATE);
	if (!opened.has_value()) {
		return setupFailed(legName(g_leg), "a preset could not be rewritten");
	}
	auto written = opened->write(std::as_bytes(std::span{text}));
	std::ignore = opened->close();
	return (written.has_value() && *written == text.size())
	       || setupFailed(legName(g_leg), "a preset could not be rewritten");
}

/// @brief Whether @p owner's delay type was worked out at its load as OFF, its feedback unable to sound.
/// @param owner The loaded sound, kit or drum to inspect.
/// @return True if the type is resolved and OFF.
bool delayResolvedOff(deluge::model::LaneOwner owner) {
	return !deluge::model::effects_owner_of(owner)->binding->delay_type_pending
	       && deluge::model::effects_owner_of(owner)->effects().delay.type == deluge::effects::DelayType::Off;
}

/// A synth preset whose first oscillator plays @p samplePath (see deluge::harness::writeSampleSynthPreset()).
bool writeSampleSynthPreset(const char* path, const char* samplePath) {
	return deluge::harness::writeSampleSynthPreset(path, samplePath)
	       || setupFailed(legName(g_leg), "a synth preset could not be written");
}

/// A sample drum, the way the slicer builds one, added to @p kit.
SoundDrum* addSampleDrum(Kit& kit, const char* name, const char* samplePath) {
	ParamManagerForTimeline paramManager;
	if (paramManager.setupWithPatching() != Error::NONE) {
		setupFailed(legName(g_leg), "a drum's ParamManager could not be set up");
		return nullptr;
	}
	void* memory = deluge::memory::alloc_fast(sizeof(SoundDrum));
	if (memory == nullptr) {
		setupFailed(legName(g_leg), "no memory for a drum");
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
		setupFailed(legName(g_leg), "a drum has no sample range");
		return nullptr;
	}
	holder->filePath = samplePath;
	// A bound source saves its ranges from its record: reseed it, as the sample browser's claim does.
	deluge::edits::recordRanges(*drum, 0);
	deluge::bridge::hold_params(drum, nullptr, &paramManager, true);
	return drum;
}

/// A kit preset of @p count sample drums, written through the firmware serialiser. The kit is leaked.
bool writeKitPreset(const char* path, const char* const* names, const char* const* samples, int32_t count) {
	ParamManagerForTimeline kitParams;
	Instrument* kitBase = StorageManager::createNewInstrument(OutputType::KIT, &kitParams);
	if (kitBase == nullptr) {
		return setupFailed(legName(g_leg), "no kit for a preset");
	}
	auto* kit = static_cast<Kit*>(kitBase);
	deluge::bridge::hold_params(*kit, nullptr, &kitParams, true);
	for (int32_t i = 0; i < count; i++) {
		if (addSampleDrum(*kit, names[i], samples[i]) == nullptr) {
			return false;
		}
	}
	return writeInstrumentDocument(*kit, path, "\n</kit>\n");
}

/// Write a MIDI device definition through the firmware's own serialiser: one labelled CC, and nothing else. The
/// Instrument it is written from is leaked, as the preset fixtures' are.
bool writeMidiDefinition(const char* path) {
	Instrument* instrument = StorageManager::createNewNonAudioInstrument(OutputType::MIDI_OUT, 2, -1);
	if (instrument == nullptr) {
		return setupFailed("midi-def", "no MIDI instrument for a definition");
	}
	auto* midiInstrument = static_cast<MIDIInstrument*>(instrument);
	midiInstrument->setNameForCC(kMidiDefinitionCC, kMidiDefinitionLabel);
	Error error = StorageManager::createXMLFile(path, smSerializer, /*mayOverwrite=*/true, /*displayErrors=*/false);
	if (error != Error::NONE) {
		return setupFailed("midi-def", "a definition file could not be created");
	}
	midiInstrument->writeDeviceDefinitionFile(GetSerializer(), /*writeFileNameToPresetOrSong=*/false);
	error = GetSerializer().closeFileAfterWriting(path, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n", "\n");
	return error == Error::NONE || setupFailed("midi-def", "a definition file could not be closed");
}

// ── Driving the browser ──────────────────────────────────────────────────────

/// The preset load browser.
deluge::ui::scenes::preset_load::PresetLoadScene& presetBrowser() {
	return deluge::ui::scenes::preset_load::preset_load_scene();
}

/// Whether the preset browser is up and taking the guest's input.
bool presetBrowserOnTop() {
	return deluge::harness::guestTop(deluge::ui::scenes::preset_load::kPresetLoadSceneKind);
}

/// The preset browser's selected entry's file name, its extension included; empty with nothing selected.
std::string presetBrowserFileName() {
	const auto entry = presetBrowser().selected();
	return entry.has_value() ? std::string{entry->name} : std::string{};
}

/// The shell's ticks when a scene is over the root: a press fed to it reaches the browser there, and a load's end
/// closes it there.
void tickGuest() {
	if (deluge::harness::guestOpen()) {
		deluge::harness::guestTick();
	}
}

/// Tick the guest while a browser listing runs, and say whether it still is: the preset and device-definition
/// browsers' listings move on the guest's tick.
bool listingBusy() {
	// The definition browser is ready once its listing has landed on the leg's file; before the guest's first tick
	// the listing has not even been asked for.
	const auto& definitions = deluge::ui::scenes::browser::browser_scene();
	const bool definitionsBusy =
	    g_leg == Leg::MidiDef && (definitions.listing_in_flight() || definitions.file_index() < 0);
	if (presetBrowser().listing_busy() || definitionsBusy) {
		tickGuest();
	}
	return presetBrowser().listing_busy() || definitionsBusy;
}

/// The Select encoder's press and release on the board, as a user's short press delivers them.
void pressSelect() {
	deluge::harness::guestTap(deluge::ui::shell::ButtonId::SelectEnc);
	tickGuest();
}

/// The kit clip's first drum and its NoteRow, or nulls.
SoundDrum* kitFirstDrum(NoteRow** row, int32_t* rowIndex) {
	auto* clip = static_cast<InstrumentClip*>(g_kitClip);
	auto* kit = static_cast<Kit*>(g_kitClip->output);
	Drum* drum = kit->drum_at(0);
	if (drum == nullptr || drum->type != DrumType::SOUND) {
		return nullptr;
	}
	*row = clip->getNoteRowForDrum(drum, rowIndex);
	return (*row != nullptr) ? static_cast<SoundDrum*>(drum) : nullptr;
}

const char* legPreset();

/// Make the leg's clip current under the clip view and open the preset browser on it, as the clip view's LOAD
/// gestures do.
bool openLeg() {
	const char* leg = legName(g_leg);
	if (g_leg == Leg::MidiDef) {
		// The definition browser opens on a clip minder whose Output is the MIDI Instrument.
		currentSong->setCurrentClip(g_synthClip);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		deluge::ui::scenes::spec::stage({});
		// Linked to the leg's file first, so the browser lands on it, as it lands on a linked track's file.
		deluge::edits::trackSettingFor(*g_synthClip->output, "deviceDefinitionFileName",
		                               deluge::serialization::Value::make_text(std::string{legPreset()}));
		const bool opened = deluge::gui::ui::openMidiDeviceLoadBrowser();
		printf("PL-SETUP leg=%s opened=%d browserOnTop=%d outputs=%d\n", leg, opened ? 1 : 0,
		       deluge::harness::browserOnTop() ? 1 : 0, countOutputs());
		return opened || setupFailed(leg, "the device-definition browser could not be opened");
	}
	Clip* clip = (g_leg == Leg::Kit || g_leg == Leg::Row || g_leg == Leg::Supersede) ? g_kitClip : g_synthClip;
	if (clip == nullptr || clip->output == nullptr) {
		return setupFailed(leg, "the leg's clip is missing");
	}
	currentSong->setCurrentClip(clip);
	deluge::app::change_root(deluge::ui::scenes::root_kind::kInstrumentClip);
	auto* instrumentClip = static_cast<InstrumentClip*>(clip);
	auto* instrument = static_cast<Instrument*>(clip->output);
	NoteRow* row = nullptr;
	int32_t rowIndex = 0;
	SoundDrum* drum = nullptr;
	if (g_leg == Leg::Row) {
		drum = kitFirstDrum(&row, &rowIndex);
		if (drum == nullptr) {
			return setupFailed(leg, "the kit clip has no first drum with a NoteRow");
		}
		g_rowIndex = rowIndex;
	}
	g_outputsBefore = countOutputs();
	g_tierMark = markTier();
	g_listingTier.open();
	const bool opened =
	    (g_leg == Leg::Row ? deluge::gui::ui::openSynthToKitRowBrowser(*instrument, *instrumentClip, drum, *row)
		                   : deluge::gui::ui::openPresetLoadBrowser(instrument->type, *instrument, instrumentClip))
	    && presetBrowser().is_open();
	printf("PL-SETUP leg=%s opened=%d browserOnTop=%d outputs=%d\n", leg, opened ? 1 : 0, presetBrowserOnTop() ? 1 : 0,
	       g_outputsBefore);
	return opened || setupFailed(leg, "the preset browser could not be opened");
}

const char* legPreset() {
	switch (g_leg) {
	case Leg::Synth:
		return kSynthPreset;
	case Leg::Kit:
		return kKitPreset;
	case Leg::Row:
		return kRowPreset;
	case Leg::Clone:
		return kClonePreset;
	case Leg::Race:
		return kRacePreset;
	case Leg::Supersede:
		return kHeavyPreset;
	case Leg::Gate:
		return kGatePreset;
	case Leg::Stall:
		return kStallPreset;
	case Leg::AqNew:
	case Leg::AqChange:
	case Leg::AqNavigate:
	case Leg::AqSupersede:
	case Leg::AqRefuse:
	case Leg::AqClone:
	case Leg::AqTap:
	case Leg::AqNavWrap:
	case Leg::AqChangeCases:
	case Leg::AqStall:
	case Leg::AqNavStall:
	case Leg::AqChangeStall:
	case Leg::AqSlotStall:
	case Leg::WalkMachine:
	case Leg::Done:
		break;
	case Leg::RevertCard:
	case Leg::RevertMemory:
	case Leg::RevertStall:
		// The preset the browser scrolls to before backing out; the revert puts the original back.
		return kSynthPreset;
	case Leg::MidiDef:
		return kMidiDefinition;
	case Leg::BlankBoot:
	case Leg::BlankClear:
	case Leg::BlankEdited:
		// The blank-song legs open no browser: the song asks for its own preset.
		return "";
	}
	return "";
}

// ── The legs ─────────────────────────────────────────────────────────────────

void prepareLeg() {
	if (isRevertLeg(g_leg)) {
		auto* instrument = static_cast<Instrument*>(g_synthClip->output);
		g_revertName = instrument->name;
		AudioFileHolder* holder = (instrument->type == OutputType::SYNTH)
		                              ? firstHolder(*static_cast<SoundInstrument*>(instrument), 0)
		                              : nullptr;
		g_revertSample = (holder != nullptr) ? holder->filePath : "";
		if (g_leg == Leg::RevertMemory) {
			// An edited Instrument hibernates rather than leaves when it is replaced, so its revert needs no card.
			instrument->editedByUser = true;
		}
		g_revertTried = false;
		g_revertClosedAtOnce = false;
		g_revertGateClosed = false;
		g_revertGiveUpsBefore = deluge::storage::load::instrumentLoad.giveUps();
		printf("PL-PROBE leg=%s original=%s sample=%s\n", legName(g_leg), g_revertName.c_str(), g_revertSample.c_str());
		return;
	}
	if (g_leg == Leg::MidiDef) {
		buildFixture([] {
			(void)deluge::io::mkdir("MIDI_DEVICES");
			(void)deluge::io::mkdir("MIDI_DEVICES/DEFINITION");
			const bool written = writeMidiDefinition(kMidiDefinition);
			// The clip becomes a MIDI one, which is what the definition browser opens on. MIDI reads no card, so this
			// arm is synchronous.
			alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStack = setupModelStackWithTimelineCounter(
			    modelStackMemory, currentSong, static_cast<InstrumentClip*>(g_synthClip));
			Instrument* midi =
			    static_cast<InstrumentClip*>(g_synthClip)->changeOutputType(modelStack, OutputType::MIDI_OUT, false);
			printf("PL-PROBE leg=midi-def written=%d midi=%d\n", written ? 1 : 0, midi != nullptr ? 1 : 0);
		});
		g_midiDefReadsBefore = deluge::storage::load::instrumentLoad.documentReads();
		return;
	}
	if (g_leg != Leg::Synth) {
		return;
	}
	buildFixture([] {
		bool ok = writeSampleSynthPreset(kSynthPreset, kSynthSample) && writeSampleSynthPreset(kRowPreset, kRowSample)
		          && writeSampleSynthPreset(kClonePreset, kCloneSample)
		          && writeKitPreset(kKitPreset, kKitDrumNames, kKitSamples, kKitDrumCount);
		// The synth, the kit and the row load as files from a firmware without the delay type do.
		ok = ok && writeLegacyDelay(kSynthPreset) && writeLegacyDelay(kKitPreset) && writeLegacyDelay(kRowPreset);
		const char* baseName = "PLBASE";
		const char* liteName = kLiteName;
		ok = ok && writeKitPreset(kBaseKitPreset, &baseName, &kBaseKitSample, 1)
		     && writeSampleSynthPreset(kNestedPreset, kNestedSample) && writeSampleSynthPreset(kRacePreset, kRaceSample)
		     && writeSampleSynthPreset(kGatePreset, kGateSample) && writeSampleSynthPreset(kStallPreset, kStallSample)
		     && writeKitPreset(kHeavyPreset, kHeavyDrumNames, kHeavySamples, 3)
		     && writeKitPreset(kLitePreset, &liteName, &kLiteSample, 1);
		if (ok) {
			// The new-kit-track gesture, which loads kBaseKitPreset.
			g_kitClip = deluge::harness::createNewInstrumentClip(OutputType::KIT, 1, kBaseKitPreset);
		}
		for (Output* output = currentSong->live.media.first_output; output != nullptr && g_synth == nullptr;
		     output = output->next) {
			if (output->type == OutputType::SYNTH) {
				g_synth = static_cast<SoundInstrument*>(output);
			}
		}
		g_synthClip = (g_synth != nullptr) ? currentSong->getClipWithOutput(g_synth) : nullptr;
		printf("PL-PROBE prepared presets=%d kitClip=%d synthClip=%d\n", ok ? 1 : 0, g_kitClip != nullptr ? 1 : 0,
		       g_synthClip != nullptr ? 1 : 0);
	});
}

/// Whether the leg holds the loader from its selection on, and so acts without waiting for the scroll-load: the race
/// leg because not waiting is the point, the held legs because the wait is the hold. The supersession leg waits only
/// for the heavy kit's sample load to begin (see g_heavyLoadsBefore).
bool actsWithoutSettling() {
	return g_leg == Leg::Race || g_leg == Leg::Gate || g_leg == Leg::Stall;
}

/// Every instrument in the song, active or hibernating, named @p name.
int32_t instrumentsNamed(const char* name) {
	int32_t found = 0;
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		found += (output->name == name) ? 1 : 0;
	}
	for (Output* output = currentSong->live.parked.parked().head(); output != nullptr; output = output->next) {
		found += (output->name == name) ? 1 : 0;
	}
	return found;
}

/// The song's backed-up param managers whose owner is not the song's: what an Instrument parsed and then dropped
/// without being deleted leaves behind.
int32_t orphanedParamManagers() {
	int32_t orphans = 0;
	// Every owner the song holds, and whether a backup is one of theirs: by address once adopted, else by itself.
	const auto heldBySong = [](auto matches) {
		for (Output* list : {currentSong->live.media.first_output.head(), currentSong->live.parked.parked().head()}) {
			for (Output* output = list; output != nullptr; output = output->next) {
				if (matches(deluge::bridge::ParamHolder{output})) {
					return true;
				}
				if (output->type == OutputType::KIT) {
					for (Drum* drum : static_cast<Kit*>(output)->drums()) {
						if (matches(deluge::bridge::ParamHolder{drum})) {
							return true;
						}
					}
				}
			}
		}
		return false;
	};
	// Every held set lives on its owner, so none outlives it: an orphan cannot be made.
	(void)heldBySong;
	return orphans;
}

/// The revert legs' first wait tick: whether the browser had already closed, and whether the revert holds the gate.
void tickRevert() {
	if (g_revertTried) {
		return;
	}
	g_revertTried = true;
	g_revertClosedAtOnce = !presetBrowser().is_open();
	g_revertGateClosed = deluge::ports::load_gate_closed();
	deluge_file_bytes_set_latency_ms(0);
}

/// The gate leg's first wait tick: while the commit is still out, an output-type button and an encoder turn.
void tickGate() {
	if (g_gateTried) {
		return;
	}
	g_gateTried = true;
	g_gateWhileRunning = deluge::ports::load_gate_closed();
	if (!g_gateWhileRunning) {
		return;
	}
	// Each fed to the browser through the guest, and delivered by the tick after it.
	const OutputType typeBefore = deluge::storage::load::presetLoadSession.outputType();
	const std::string dirBefore{presetBrowser().current_dir()};
	deluge::harness::guestTap(deluge::ui::shell::ButtonId::Kit);
	tickGuest();
	g_gateTypeRefused = deluge::storage::load::presetLoadSession.outputType() == typeBefore
	                    && presetBrowser().current_dir() == dirBefore;
	const std::string before = presetBrowserFileName();
	deluge::test::ShellDrive::queue_turn(deluge::ui::widgets::core::EncoderRole::Select, -1);
	deluge::test::ShellDrive::pass();
	tickGuest();
	g_gateEncoderRefused = before == presetBrowserFileName();
}

void actLeg() {
	if (isRevertLeg(g_leg)) {
		if (g_leg == Leg::RevertCard) {
			// The original's document is still being read on the first wait tick, where the gate is looked at.
			deluge_file_bytes_set_latency_ms(kDocumentHoldMs);
		}
		// What the visit landed with its browser up is its step
		const bool stepped = actionLogger.preview_open() && actionLogger.firstAction[BEFORE] != nullptr;
		printf("RV-STEP leg=%s stepped=%d\n", legName(g_leg), stepped ? 1 : 0);
		if (!stepped) {
			g_report.fail("RV-STEP the visit's landing opened no undo step under its browser");
		}
		// The visit's step undoes a back-out that has one; a history wipe lets go of it, and the back-out then puts the
		// original back by itself, which is what these legs measure.
		actionLogger.deleteAllLogs();
		// The mute pad, which is what backs out of the browser, and the guest tick that delivers it.
		deluge::test::ShellDrive::queue_pad(kDisplayWidth, 0, 1);
		deluge::test::ShellDrive::pass();
		tickGuest();
		return;
	}
	if (g_leg == Leg::Supersede) {
		// On to the light kit before the heavy kit's samples land.
		presetBrowser().select_path(kLitePreset);
		return;
	}
	if (g_leg == Leg::Clone || g_leg == Leg::Race) {
		// Select held past the browser's long press on the guest's ticks, which opens LOAD PRESET, then let go; its
		// one option, CLONE, is the one Select accepts. The ticks run no load job, so the race leg's scroll-load is
		// still out when the clone is asked for.
		deluge::harness::guestLongPressSelect();
		const bool menuOnTop = deluge::harness::guestTop(deluge::ui::scenes::context_menu::kContextMenuSceneKind);
		printf("PL-SETUP leg=%s menuOnTop=%d\n", legName(g_leg), menuOnTop ? 1 : 0);
		if (menuOnTop) {
			pressSelect();
		}
		return;
	}
	pressSelect();
}

bool legEnded() {
	if (g_leg == Leg::MidiDef) {
		return !deluge::harness::browserOnTop() && !deluge::storage::load::instrumentLoad.inFlight();
	}
	if (isRevertLeg(g_leg)) {
		return !presetBrowser().is_open() && !deluge::storage::load::instrumentLoad.inFlight();
	}
	if (g_leg == Leg::Supersede) {
		// The light kit's load settled, with the browser left open on it.
		return !listingBusy() && !deluge::ports::preset_load().in_flight()
		       && static_cast<Instrument*>(g_kitClip->output)->name == kLiteName;
	}
	if (g_leg == Leg::Gate) {
		return g_gateTried && !presetBrowser().is_open();
	}
	return !presetBrowser().is_open();
}

/// PL-TIER: since the leg opened the browser, loads read documents and loaded samples, and no sample was read from the
/// card on the interaction tier.
void checkTier() {
	const TierMark now = markTier();
	const int32_t reads = now.documentReads - g_tierMark.documentReads;
	const int32_t loads = now.sampleLoads - g_tierMark.sampleLoads;
	const int32_t sampleIo = now.sampleIo - g_tierMark.sampleIo;
	printf("PL-TIER leg=%s documentReads=%d sampleLoads=%d sampleIo=%d\n", legName(g_leg), reads, loads, sampleIo);
	if (reads == 0 || loads == 0) {
		g_report.fail("TIER leg=%s the leg read no document or loaded no samples", legName(g_leg));
	}
	if (sampleIo != 0) {
		g_report.fail("TIER leg=%s %d sample read(s) went to the card on the interaction tier -- a preset load "
		              "belongs on "
		              "the interaction tier",
		              legName(g_leg), sampleIo);
	}
}

/// Whether @p holder is bound to @p path.
bool boundTo(AudioFileHolder* holder, const char* path) {
	return holder != nullptr && holder->audioFile != nullptr && holder->filePath == path;
}

/// The revert legs: what the exit put back, and who read it.
void checkRevert() {
	auto* instrument = static_cast<Instrument*>(g_synthClip->output);
	AudioFileHolder* holder =
	    (instrument->type == OutputType::SYNTH) ? firstHolder(*static_cast<SoundInstrument*>(instrument), 0) : nullptr;
	const bool reverted = instrument->name == g_revertName;
	const bool bound = boundTo(holder, g_revertSample.c_str());
	const bool holderEmpty = holder != nullptr && holder->audioFile == nullptr;
	const bool released = !deluge::ports::load_gate_closed();
	const int32_t giveUps = deluge::storage::load::instrumentLoad.giveUps() - g_revertGiveUpsBefore;
	if (g_leg == Leg::RevertCard) {
		printf("RV-CARD reverted=%d bound=%d closedAtOnce=%d gateClosed=%d released=%d name=%s ticks=%d\n",
		       reverted ? 1 : 0, bound ? 1 : 0, g_revertClosedAtOnce ? 1 : 0, g_revertGateClosed ? 1 : 0,
		       released ? 1 : 0, instrument->name.c_str(), g_wait.ticks());
		if (!reverted || !bound || !g_revertClosedAtOnce || !g_revertGateClosed || !released) {
			g_report.fail("RV-CARD backing out did not close the browser at once and put the original back through "
			              "the channels with its gate closed while it loaded");
		}
		return;
	}
	if (g_leg == Leg::RevertMemory) {
		printf("RV-MEMORY reverted=%d bound=%d closedAtOnce=%d name=%s ticks=%d\n", reverted ? 1 : 0, bound ? 1 : 0,
		       g_revertClosedAtOnce ? 1 : 0, instrument->name.c_str(), g_wait.ticks());
		if (!reverted || !bound || !g_revertClosedAtOnce) {
			g_report.fail("RV-MEMORY backing out did not put the hibernating original back, with no document read at "
			              "all");
		}
		return;
	}
	deluge_audio_load_set_latency_ms(0);
	printf("RV-STALL reverted=%d holderEmpty=%d released=%d giveUps=%d name=%s\n", reverted ? 1 : 0,
	       holderEmpty ? 1 : 0, released ? 1 : 0, giveUps, instrument->name.c_str());
	if (!reverted || !holderEmpty || !released || giveUps != 1) {
		g_report.fail("RV-STALL a revert whose sample load never answered did not put the original back with that "
		              "holder empty on the stall bound");
	}
}

/// @brief Keeps each clip the legs follow current: a replace with a kit on either side swaps a track's clips for
/// copies,
///        each in its original's place in the session list (P5-5 2b-ii-b), so a followed clip no longer listed is
///        followed to the clip now in its place, where it was last seen.
void followSwappedClips() {
	static std::array<int32_t, 3> places{-1, -1, -1};
	const ClipArray& list = currentSong->live.clips.session_clips;
	std::array<Clip**, 3> followed{&g_kitClip, &g_synthClip, &g_aqClip};
	for (std::size_t i = 0; i < followed.size(); ++i) {
		Clip*& clip = *followed[i];
		if (clip == nullptr) {
			places[i] = -1;
			continue;
		}
		// Found by address, never read: a clip the swap replaced has been freed.
		const int32_t at = list.getIndexForClip(clip);
		if (at >= 0 || currentSong->live.clips.arrangement_only_clips.getIndexForClip(clip) >= 0) {
			places[i] = at;
		}
		else if (places[i] >= 0 && static_cast<std::size_t>(places[i]) < list.size()) {
			clip = list[places[i]];
		}
	}
}

/// MD-BROWSER: the definition the browser loaded, and who staged it.
void checkMidiDefinition() {
	auto* output = g_synthClip->output;
	const bool isMidi = output->type == OutputType::MIDI_OUT;
	const bool labelled =
	    isMidi && static_cast<MIDIInstrument*>(output)->getNameFromCC(kMidiDefinitionCC) == kMidiDefinitionLabel;
	const bool closed = !deluge::harness::browserOnTop();
	const int32_t reads = deluge::storage::load::instrumentLoad.documentReads() - g_midiDefReadsBefore;
	printf("MD-BROWSER midi=%d labelled=%d closed=%d reads=%d ticks=%d\n", isMidi ? 1 : 0, labelled ? 1 : 0,
	       closed ? 1 : 0, reads, g_wait.ticks());
	if (!isMidi || !labelled || !closed || reads != 1) {
		g_report.fail("MD-BROWSER the definition browser did not stage its file through InstrumentLoad and label the "
		              "instrument from it");
	}
}

void checkLeg() {
	followSwappedClips();
	// What loading made of each sound is what its record and slot say.
	g_report.count(deluge::harness::expectSongCoherent(*currentSong, "preset", {.parked = true}));
	if (g_leg == Leg::MidiDef) {
		// Nothing of the preset kind is read: a definition carries no samples.
		checkMidiDefinition();
		return;
	}
	if (g_leg == Leg::RevertMemory) {
		// Nothing is read: its original hibernates in memory.
		checkRevert();
		return;
	}
	checkTier();
	if (isRevertLeg(g_leg)) {
		checkRevert();
		return;
	}
	const bool browserClosed = !presetBrowser().is_open();
	switch (g_leg) {
	case Leg::Race: {
		auto* instrument = static_cast<Instrument*>(g_synthClip->output);
		const bool isSynth = instrument->type == OutputType::SYNTH;
		AudioFileHolder* holder = isSynth ? firstHolder(*static_cast<SoundInstrument*>(instrument), 0) : nullptr;
		const bool renamed = instrument->name != kRaceName && instrument->name.starts_with(kRaceName);
		const bool bound = boundTo(holder, kRaceSample);
		printf("PL-PROBE leg=race name=%s edited=%d\n", instrument->name.c_str(), instrument->editedByUser ? 1 : 0);
		printf("PL-RACE renamed=%d bound=%d edited=%d browserClosed=%d ticks=%d\n", renamed ? 1 : 0, bound ? 1 : 0,
		       instrument->editedByUser ? 1 : 0, browserClosed ? 1 : 0, g_wait.ticks());
		if (!isSynth || !renamed || !bound || !instrument->editedByUser || !browserClosed) {
			g_report.fail("RACE a clone made while the selection's scroll-load was still out did not survive it");
		}
		break;
	}
	case Leg::Supersede: {
		deluge_audio_load_set_latency_ms(0);
		auto* kit = static_cast<Instrument*>(g_kitClip->output);
		const bool lite = kit->name == kLiteName;
		const int32_t heavyLeft = instrumentsNamed(kHeavyName);
		const bool outputsKept = countOutputs() == g_outputsBefore;
		const int32_t orphansLeft = orphanedParamManagers() - g_orphansBefore;
		printf("PL-SUPERSEDE lite=%d heavySwapped=%d heavyLeft=%d orphansLeft=%d outputsKept=%d ticks=%d\n",
		       lite ? 1 : 0, g_heavySwapped ? 1 : 0, heavyLeft, orphansLeft, outputsKept ? 1 : 0, g_wait.ticks());
		if (!lite || g_heavySwapped || heavyLeft != 0 || orphansLeft != 0 || !outputsKept) {
			g_report.fail("SUPERSEDE a scroll that moved on before the heavy kit's samples landed still swapped the "
			              "heavy "
			              "kit in, or left it in the song");
		}
		// Closed as its long-press BACK closes it: the light kit, landed, stays.
		deluge::harness::guestClose();
		break;
	}
	case Leg::Gate: {
		deluge_audio_load_set_latency_ms(0);
		const bool released = !deluge::ports::load_gate_closed();
		auto* instrument = static_cast<Instrument*>(g_synthClip->output);
		const bool loaded = instrument->name == kGateName;
		printf("PL-GATE whileRunning=%d typeRefused=%d encoderRefused=%d released=%d loaded=%d browserClosed=%d "
		       "ticks=%d\n",
		       g_gateWhileRunning ? 1 : 0, g_gateTypeRefused ? 1 : 0, g_gateEncoderRefused ? 1 : 0, released ? 1 : 0,
		       loaded ? 1 : 0, browserClosed ? 1 : 0, g_wait.ticks());
		if (!g_gateWhileRunning) {
			g_report.fail("GATE the commit had ended before its held sample could land: a commit must wait on its load "
			              "with the gate closed");
		}
		else if (!g_gateTypeRefused || !g_gateEncoderRefused || !released || !loaded || !browserClosed) {
			g_report.fail(
			    "GATE an output-type button or an encoder turn was taken while the commit was out, or the gate "
			    "stayed closed, or the commit did not finish");
		}
		break;
	}
	case Leg::Stall: {
		deluge_audio_load_set_latency_ms(0);
		auto* instrument = static_cast<Instrument*>(g_synthClip->output);
		const bool swapped = instrument->name == kStallName;
		AudioFileHolder* holder = (instrument->type == OutputType::SYNTH)
		                              ? firstHolder(*static_cast<SoundInstrument*>(instrument), 0)
		                              : nullptr;
		const bool holderEmpty = holder != nullptr && holder->audioFile == nullptr;
		const bool released = !deluge::ports::load_gate_closed();
		// How the load ended: on the async sample load's stall bound, not on some other failure.
		printf("PL-PROBE leg=stall giveUps=%d supersessions=%d\n", deluge::storage::load::instrumentLoad.giveUps(),
		       deluge::storage::load::instrumentLoad.supersessions());
		printf("PL-STALL swapped=%d holderEmpty=%d released=%d browserClosed=%d\n", swapped ? 1 : 0,
		       holderEmpty ? 1 : 0, released ? 1 : 0, browserClosed ? 1 : 0);
		if (!swapped || !holderEmpty || !released || !browserClosed) {
			g_report.fail("STALL a commit whose sample load never answered did not keep its instrument: it must be "
			              "swapped in with that holder empty, the gate released and the browser closed");
		}
		break;
	}
	case Leg::Synth:
	case Leg::Clone: {
		auto* instrument = static_cast<Instrument*>(g_synthClip->output);
		const bool isSynth = instrument->type == OutputType::SYNTH;
		AudioFileHolder* holder = isSynth ? firstHolder(*static_cast<SoundInstrument*>(instrument), 0) : nullptr;
		const char* wantSample = (g_leg == Leg::Synth) ? kSynthSample : kCloneSample;
		const bool bound = boundTo(holder, wantSample);
		printf("PL-PROBE leg=%s name=%s path=%s outputs=%d\n", legName(g_leg), instrument->name.c_str(),
		       holder != nullptr ? holder->filePath.c_str() : "", countOutputs());
		if (g_leg == Leg::Synth) {
			const bool named = instrument->name == kSynthName;
			printf("PL-SYNTH synth=%d named=%d bound=%d browserClosed=%d ticks=%d\n", isSynth ? 1 : 0, named ? 1 : 0,
			       bound ? 1 : 0, browserClosed ? 1 : 0, g_wait.ticks());
			if (!isSynth || !named || !bound || !browserClosed) {
				g_report.fail(
				    "SYNTH the clip's instrument is not the loaded synth with its sample bound, or the browser "
				    "is still open");
			}
			const bool off = isSynth && delayResolvedOff(static_cast<SoundInstrument*>(instrument));
			printf("PL-DELAY leg=synth off=%d\n", off ? 1 : 0);
			if (!off) {
				g_report.fail("DELAY the loaded synth's delay type was not worked out as OFF at its load");
			}
		}
		else {
			// A clone takes an unused variation of the preset's name, never the name itself.
			const bool renamed = instrument->name != kCloneName && instrument->name.starts_with(kCloneName);
			printf("PL-CLONE synth=%d renamed=%d bound=%d edited=%d browserClosed=%d ticks=%d\n", isSynth ? 1 : 0,
			       renamed ? 1 : 0, bound ? 1 : 0, instrument->editedByUser ? 1 : 0, browserClosed ? 1 : 0,
			       g_wait.ticks());
			if (!isSynth || !renamed || !bound || !instrument->editedByUser || !browserClosed) {
				g_report.fail("CLONE the clone is not a new synth under a variation of the preset's name with its "
				              "sample bound, or the browser is still open");
			}
		}
		break;
	}
	case Leg::Kit: {
		auto* kit = static_cast<Kit*>(g_kitClip->output);
		const bool isKit = kit->type == OutputType::KIT;
		int32_t drums = 0;
		int32_t matched = 0;
		for (Drum* drum = kit->drum_at(drums); drum != nullptr; drum = kit->drum_at(++drums)) {
			if (drum->type != DrumType::SOUND || drums >= kKitDrumCount) {
				continue;
			}
			auto* soundDrum = static_cast<SoundDrum*>(drum);
			AudioFileHolder* holder = firstHolder(*soundDrum, 0);
			printf("PL-PROBE leg=kit drum=%d name=%s path=%s bound=%d\n", drums, soundDrum->name().c_str(),
			       holder != nullptr ? holder->filePath.c_str() : "",
			       (holder != nullptr && holder->audioFile != nullptr) ? 1 : 0);
			if (soundDrum->name() == kKitDrumNames[drums] && boundTo(holder, kKitSamples[drums])) {
				matched++;
			}
		}
		auto* clip = static_cast<InstrumentClip*>(g_kitClip);
		int32_t rowsWithDrum = 0;
		for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
			if (clip->noteRows[i].drum != nullptr) {
				rowsWithDrum++;
			}
		}
		const bool named = kit->name == kKitName;
		printf("PL-KIT kit=%d named=%d drums=%d matched=%d rowsWithDrum=%d browserClosed=%d ticks=%d\n", isKit ? 1 : 0,
		       named ? 1 : 0, drums, matched, rowsWithDrum, browserClosed ? 1 : 0, g_wait.ticks());
		if (!isKit || !named || drums != kKitDrumCount || matched != kKitDrumCount || rowsWithDrum < kKitDrumCount
		    || !browserClosed) {
			g_report.fail("KIT the clip's instrument is not the loaded kit with each drum bound to its sample and a "
			              "NoteRow, or the browser is still open");
		}
		bool off = isKit && delayResolvedOff(kit);
		for (Drum* drum : kit->drums()) {
			off = off && (drum->type != DrumType::SOUND || delayResolvedOff(static_cast<SoundDrum*>(drum)));
		}
		printf("PL-DELAY leg=kit off=%d\n", off ? 1 : 0);
		if (!off) {
			g_report.fail("DELAY the loaded kit's or a drum's delay type was not worked out as OFF at its load");
		}
		break;
	}
	case Leg::Row: {
		auto* clip = static_cast<InstrumentClip*>(g_kitClip);
		Drum* rowDrum =
		    (g_rowIndex >= 0 && g_rowIndex < std::ssize(clip->noteRows)) ? clip->noteRows[g_rowIndex].drum : nullptr;
		SoundDrum* drum =
		    (rowDrum != nullptr && rowDrum->type == DrumType::SOUND) ? static_cast<SoundDrum*>(rowDrum) : nullptr;
		AudioFileHolder* holder = (drum != nullptr) ? firstHolder(*drum, 0) : nullptr;
		const bool named = drum != nullptr && drum->name() == kRowName;
		const bool bound = boundTo(holder, kRowSample);
		printf("PL-PROBE leg=row name=%s path=%s\n", drum != nullptr ? drum->name().c_str() : "",
		       holder != nullptr ? holder->filePath.c_str() : "");
		printf("PL-ROW named=%d bound=%d browserClosed=%d ticks=%d\n", named ? 1 : 0, bound ? 1 : 0,
		       browserClosed ? 1 : 0, g_wait.ticks());
		if (!named || !bound || !browserClosed) {
			g_report.fail("ROW the kit row's drum is not the loaded synth, named after it with its sample bound, or "
			              "the browser is still open");
		}
		const bool off = drum != nullptr && delayResolvedOff(drum);
		printf("PL-DELAY leg=row off=%d\n", off ? 1 : 0);
		if (!off) {
			g_report.fail("DELAY the loaded row drum's delay type was not worked out as OFF at its load");
		}
		break;
	}
	case Leg::AqNew:
	case Leg::AqChange:
	case Leg::AqNavigate:
	case Leg::AqSupersede:
	case Leg::AqRefuse:
	case Leg::AqClone:
	case Leg::AqTap:
	case Leg::AqNavWrap:
	case Leg::AqChangeCases:
	case Leg::AqStall:
	case Leg::AqNavStall:
	case Leg::AqChangeStall:
	case Leg::AqSlotStall:
	case Leg::BlankBoot:
	case Leg::WalkMachine:
	case Leg::RevertCard:
	case Leg::RevertMemory:
	case Leg::RevertStall:
	case Leg::MidiDef:
	case Leg::BlankClear:
	case Leg::BlankEdited:
	case Leg::Done:
		break;
	}
}

// ── The acquisition legs ─────────────────────────────────────────────────────

/// The acquisition legs' presets, written when AQ-NEW prepares (after the browser legs, whose walks they would
/// otherwise join): a synth the new-track gesture picks up, a kit the change-type lands on and three navigated through,
/// a heavy kit and the light one after it, and the stall leg's synth, which sorts straight after PLSTALL so a turn from
/// the synth clip lands on it. Every other name sorts before the PL presets of its type.
constexpr const char* kAqSynthPreset = "SYNTHS/AQSA.XML";
constexpr const char* kAqSynthName = "AQSA";
constexpr const char* kAqSynthSample = "SAMPLES/AQ/AQSA.WAV";
constexpr const char* kAqKitPresets[] = {"KITS/AQKA.XML", "KITS/AQKB.XML", "KITS/AQKC.XML", "KITS/AQKD.XML"};
constexpr const char* kAqKitNames[] = {"AQKA", "AQKB", "AQKC", "AQKD"};
constexpr const char* kAqKitSamples[] = {"SAMPLES/AQ/AQKA.WAV", "SAMPLES/AQ/AQKB.WAV", "SAMPLES/AQ/AQKC.WAV",
                                         "SAMPLES/AQ/AQKD.WAV"};
constexpr int32_t kAqKitCount = 4;
constexpr const char* kAqHeavyPreset = "KITS/AQKH.XML";
constexpr const char* kAqHeavyName = "AQKH";
constexpr const char* kAqHeavySamples[] = {"SAMPLES/AQH/AQHA.WAV", "SAMPLES/AQH/AQHB.WAV", "SAMPLES/AQH/AQHC.WAV"};
constexpr const char* kAqHeavyDrumNames[] = {"AQHA", "AQHB", "AQHC"};
constexpr const char* kAqLitePreset = "KITS/AQKL.XML";
constexpr const char* kAqLiteName = "AQKL";
constexpr const char* kAqLiteSample = "SAMPLES/AQ/AQKL.WAV";
constexpr const char* kAqStallPreset = "SYNTHS/PLSTB.XML";
constexpr const char* kAqStallName = "PLSTB";
constexpr const char* kAqStallSample = "SAMPLES/AQS/PLSTB.WAV";

enum class AqStep : uint8_t { Prepare, Act, Wait };
AqStep g_aqStep = AqStep::Prepare;
/// Which of the leg's gestures is out.
int32_t g_aqAct = 0;
/// What AQ-SLOT reads around the Shift+SYNTH act: the slot counters and the channel's requests before it, and the
/// browser's list as it stood.
int32_t g_slotScansBefore = 0;
int32_t g_slotRequestsBefore = 0;
/// An extension list no browser uses, parked before each AQ-NEW act; and what was there before it.
/// What AQ-NAV-TIER reads around each AQ-NAVIGATE act, and the browser folder it parks the sentinel over.
int32_t g_navRunBefore = 0;
int32_t g_navRequestsBefore = 0;
/// What AQ-CHANGE-TIER reads around AQ-CHANGE's KIT press.
int32_t g_changeRunBefore = 0;
int32_t g_changeRequestsBefore = 0;
/// What AQ-SLOT-STALL's clip held before the gesture.
Output* g_slotStallOutputBefore = nullptr;
/// The session's clips, the clip's instrument name, the acquisition runs, supersessions, give-ups and orphaned param
/// managers, read as the gesture is made.
std::vector<Clip*> g_aqClipsBefore{};
std::string g_aqNameBefore{};
/// AQ-NAV-PILE: the synth clip's preset before its turn, which a kit turn made behind it supersedes.
std::string g_navOtherNameBefore{};
int32_t g_aqRunsBefore = 0;
int32_t g_aqSupersessionsBefore = 0;
int32_t g_aqGiveUpsBefore = 0;
int32_t g_aqOrphansBefore = 0;
/// AQ-SUPERSEDE: the sample loads begun before its first turn, whether its second turn has been made, and whether the
/// heavy kit was ever the clip's.
int32_t g_aqLoadsBefore = 0;
bool g_aqTurned = false;
/// AQ-NAV-PILE pile-from-instrument: whether its third turn was made while the second's walk was out.
bool g_navThirdBehindWalk = false;
/// AQ-NAV-PILE pile-wrapped-twice: the walk, which of its three moves is out, the ticks it has taken, what each move
/// landed on and the wraps it carried, and the other kit made kNavWrapInSong for it with what it was called, where,
/// and the clips of it the act stopped, all put back afterwards.
deluge::storage::browse::PresetNavigation g_navWrapWalk;
deluge::ports::HostLister g_navWrapLister;
int32_t g_navWrapMove = 0;
Wait g_navWrapWait{g_report, "the navigate walk finishing", kMaxLegTicks};
std::array<std::string, 3> g_navWrapLanded{};
std::array<int32_t, 3> g_navWrapWraps{};
Instrument* g_navWrapLandedInstrument = nullptr;
Instrument* g_navWrapOther = nullptr;
std::string g_navWrapOtherName{};
std::string g_navWrapOtherDir{};
std::vector<Clip*> g_navWrapStopped{};
/// AQ-NAV-PILE pile-behind-failed and pile-behind-loaded: the document reads and sample loads before it, and whether
/// its second turn was made during the load.
int32_t g_navDocumentReadsBefore = 0;
int32_t g_navSampleLoadsBefore = 0;
bool g_navSecondDuringLoad = false;
/// AQ-NAV-PILE pile-walk-failed: whether its folder is renamed away, whether its third turn was made behind the failing
/// walk, and the error InstrumentLoad had finished with when that turn's walk began.
bool g_navGoneAway = false;
bool g_navGoneThirdBehindWalk = false;
Error g_navGoneErrorShown = Error::NONE;
bool g_aqHeavySwapped = false;
TierMark g_aqTierMark{};
/// AQ-TAP: the synth presets written for its tracks, one per track its acts make.
constexpr int32_t kTapPresetCount = 6;
/// AQ-TAP: the row its press is on, and whether it has been let go.
int32_t g_tapRow = 0;
bool g_tapReleased = false;

bool isAcquireLeg(Leg leg) {
	switch (leg) {
	case Leg::AqNew:
	case Leg::AqChange:
	case Leg::AqNavigate:
	case Leg::AqSupersede:
	case Leg::AqRefuse:
	case Leg::AqClone:
	case Leg::AqTap:
	case Leg::AqNavWrap:
	case Leg::AqChangeCases:
	case Leg::AqStall:
	case Leg::AqNavStall:
	case Leg::AqChangeStall:
	case Leg::AqSlotStall:
		return true;
	default:
		return false;
	}
}

/// How many gestures the leg makes, one after another.
int32_t acquireActs(Leg leg) {
	return leg == Leg::AqChangeCases ? 6
	       : leg == Leg::AqTap       ? 5
	       : leg == Leg::AqNavWrap   ? 17
	       : leg == Leg::AqNavigate  ? 3
	       : leg == Leg::AqNew       ? 2
	                                 : 1;
}

/// What the acquisition legs count: InstrumentLoad's own reads and loads, which is all there is to count now.
TierMark markAcquireTier() {
	return markTier();
}

std::vector<Clip*> sessionClipList() {
	std::vector<Clip*> clips;
	for (int32_t i = 0; i < std::ssize(currentSong->live.clips.session_clips); i++) {
		clips.push_back(currentSong->live.clips.session_clips[i]);
	}
	return clips;
}

/// The session clips made since the gesture, in session order.
std::vector<Clip*> clipsAdded() {
	std::vector<Clip*> added;
	for (Clip* clip : sessionClipList()) {
		if (std::find(g_aqClipsBefore.begin(), g_aqClipsBefore.end(), clip) == g_aqClipsBefore.end()) {
			added.push_back(clip);
		}
	}
	return added;
}

/// Make @p clip current under the clip view, with no mode held, as a user who has opened it does.
/// A button on the clip root, ticked: its scene takes what is fed to it on the shell's tick, which the device's UI
/// routine runs and the harness does not.
void clipRootButton(deluge::ui::shell::ButtonId b, bool on) {
	deluge::harness::guestButton(b, on, 1);
}

/// A turn of the select encoder on the clip root, ticked as `clipRootButton` is.
void clipRootTurn(int32_t offset) {
	deluge::harness::guestTurn(offset, 1);
}

bool focusClip(Clip* clip) {
	if (clip == nullptr || clip->output == nullptr) {
		return false;
	}
	currentSong->setCurrentClip(clip);
	deluge::app::change_root(deluge::ui::scenes::root_kind::kInstrumentClip);
	deluge::ui::scenes::spec::stage({});
	return true;
}

void prepareAcquire() {
	g_aqAct = 0;
	if (g_leg == Leg::AqSlotStall || g_leg == Leg::AqNavStall || g_leg == Leg::AqChangeStall) {
		g_aqClip = nullptr; // the song was cleared by the blank-song legs; the act picks its own clip
	}
	g_aqTierMark = markAcquireTier();
	if (g_leg == Leg::AqTap) {
		// A synth preset for each track the leg makes, sorting after AQSA and before every PL preset, so its new
		// tracks take these rather than the presets later legs load by name.
		buildFixture([] {
			bool ok = true;
			for (int32_t i = 0; ok && i < kTapPresetCount; i++) {
				char path[32];
				snprintf(path, sizeof(path), "SYNTHS/AQT%d.XML", static_cast<int>(i));
				ok = writeSampleSynthPreset(path, kAqSynthSample);
			}
			printf("AQ-PROBE prepared tapPresets=%d\n", ok ? 1 : 0);
		});
		return;
	}
	if (g_leg != Leg::AqNew) {
		return;
	}
	buildFixture([] {
		bool ok = writeSampleSynthPreset(kAqSynthPreset, kAqSynthSample)
		          && writeSampleSynthPreset(kAqStallPreset, kAqStallSample);
		for (int32_t i = 0; ok && i < kAqKitCount; i++) {
			ok = writeKitPreset(kAqKitPresets[i], &kAqKitNames[i], &kAqKitSamples[i], 1);
		}
		const char* liteName = kAqLiteName;
		ok = ok && writeKitPreset(kAqHeavyPreset, kAqHeavyDrumNames, kAqHeavySamples, 3)
		     && writeKitPreset(kAqLitePreset, &liteName, &kAqLiteSample, 1);
		(void)deluge::io::mkdir(kNavDir);
		for (int32_t i = 0; ok && i < kNavCount; i++) {
			char path[48];
			snprintf(path, sizeof(path), "%s/NAV%02d.XML", kNavDir, static_cast<int>(i));
			const char* drumName = "NAVD";
			ok = writeKitPreset(path, &drumName, &kAqKitSamples[0], 1);
		}
		(void)deluge::io::mkdir(kNavWrapDir);
		for (int32_t i = 0; ok && i < kNavWrapCount; i++) {
			char path[48];
			snprintf(path, sizeof(path), "%s/WRAP%d.XML", kNavWrapDir, static_cast<int>(i));
			const char* drumName = "WRAPD";
			ok = writeKitPreset(path, &drumName, &kAqKitSamples[0], 1);
		}
		(void)deluge::io::mkdir(kNavFailDir);
		for (int32_t i = 0; ok && i < kNavFailCount; i++) {
			char path[48];
			snprintf(path, sizeof(path), "%s/FAIL%d.XML", kNavFailDir, static_cast<int>(i));
			const char* drumName = "FAILD";
			ok = writeKitPreset(path, &drumName, &kAqKitSamples[0], 1);
		}
		(void)deluge::io::mkdir(kNavGoneDir);
		for (int32_t i = 0; ok && i < kNavGoneCount; i++) {
			char path[48];
			snprintf(path, sizeof(path), "%s/GONE%d.XML", kNavGoneDir, static_cast<int>(i));
			const char* drumName = "GONED";
			ok = writeKitPreset(path, &drumName, &kAqKitSamples[0], 1);
		}
		if (ok) {
			// Overwritten with text that is no preset document, so its load fails.
			constexpr std::string_view kBroken = "not a preset";
			auto opened = deluge::io::File::open(kNavFailBroken, DELUGE_FILE_WRITE_CREATE);
			ok = opened.has_value() && opened->write(std::as_bytes(std::span{kBroken})).has_value();
			if (opened.has_value()) {
				std::ignore = opened->close();
			}
		}
		printf("AQ-PROBE prepared presets=%d\n", ok ? 1 : 0);
	});
}

/// The first Rows-layout pad with no clip on it.
int32_t emptyRow() {
	return static_cast<int32_t>(std::ssize(currentSong->live.clips.session_clips));
}

/// Mark the slot counters, just before a Shift+SYNTH.
void markSlotScan() {
	g_slotScansBefore = deluge::storage::load::instrumentLoad.slotScans();
	g_slotRequestsBefore = deluge::storage::directoryRequests();
}

/// The pile-wrapped-twice walk's moves: one on from the clip's kit, then each pile from the move before's landing.
constexpr std::array<int32_t, 3> kNavWrapMoves{1, kNavWrapPile, 1};

/// Make the other kit of the song kNavWrapInSong, its clips stopped, and put the clip's kit at kNavWrapFrom.
/// @return False when the song has no second kit to use.
bool placeNavWrapKits() {
	g_navWrapOther = nullptr;
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == OutputType::KIT && output != g_aqClip->output) {
			g_navWrapOther = static_cast<Instrument*>(output);
			break;
		}
	}
	if (g_navWrapOther == nullptr) {
		return false;
	}
	g_navWrapOtherName = g_navWrapOther->name;
	g_navWrapOtherDir = g_navWrapOther->dirPath;
	g_navWrapOther->name = kNavWrapInSong;
	g_navWrapOther->dirPath = kNavWrapDir;
	g_navWrapStopped.clear();
	for (Clip* clip : sessionClipList()) {
		if (clip->output == g_navWrapOther && clip->activeIfNoSolo) {
			clip->activeIfNoSolo = false;
			g_navWrapStopped.push_back(clip);
		}
	}
	auto* kit = static_cast<Instrument*>(g_aqClip->output);
	kit->dirPath = kNavWrapDir;
	kit->name = kNavWrapFrom;
	g_aqNameBefore = kNavWrapFrom;
	return true;
}

/// Put the other kit and its clips back as placeNavWrapKits() found them.
void restoreNavWrapKits() {
	for (Clip* clip : g_navWrapStopped) {
		clip->activeIfNoSolo = true;
	}
	g_navWrapStopped.clear();
	if (g_navWrapOther != nullptr) {
		g_navWrapOther->name = g_navWrapOtherName;
		g_navWrapOther->dirPath = g_navWrapOtherDir;
	}
	g_navWrapOther = nullptr;
}

/// Arm pile-wrapped-twice's walk for its next move.
void armNavWrapMove() {
	g_navWrapWait.restart();
	auto* kit = static_cast<Instrument*>(g_aqClip->output);
	deluge::storage::AcquireWalkSpec spec{.walk = deluge::storage::AcquireWalk::Navigate,
	                                      .outputType = OutputType::KIT,
	                                      .availability = Availability::INSTRUMENT_UNUSED,
	                                      .dirPath = kNavWrapDir,
	                                      .name = kNavWrapFrom,
	                                      .offset = kNavWrapMoves[g_navWrapMove],
	                                      .oldInstrument = kit};
	if (g_navWrapMove > 0) {
		spec.pile = g_navWrapWalk.landing();
	}
	g_navWrapWalk.arm(g_navWrapLister, spec);
}

/// Set pile-wrapped-twice up and start its first move. @return False when the song has no second kit to use.
bool armNavWrapMachine() {
	if (!placeNavWrapKits()) {
		return false;
	}
	g_navWrapMove = 0;
	g_navWrapLanded.fill("");
	g_navWrapWraps.fill(-1);
	g_navWrapLandedInstrument = nullptr;
	armNavWrapMove();
	return true;
}

/// Tick pile-wrapped-twice's walk, recording each move's landing and arming the next. @return Whether it is still out.
bool runNavWrapMachine() {
	if (g_navWrapMove >= static_cast<int32_t>(kNavWrapMoves.size())) {
		return false;
	}
	switch (g_navWrapWait.poll(!g_navWrapWalk.tick())) {
	case WaitState::Pending:
		return true;
	case WaitState::Met:
		break;
	case WaitState::Expired:
		probeExpired();
		g_navWrapMove = static_cast<int32_t>(kNavWrapMoves.size());
		return false;
	}
	const auto landed = g_navWrapWalk.result();
	if (!landed.has_value() || !g_navWrapWalk.landing().has_value()) {
		g_navWrapMove = static_cast<int32_t>(kNavWrapMoves.size());
		return false;
	}
	g_navWrapLanded[g_navWrapMove] = g_navWrapWalk.landing()->landed;
	g_navWrapWraps[g_navWrapMove] = g_navWrapWalk.landing()->wraps;
	g_navWrapLandedInstrument = landed->instrument;
	if (++g_navWrapMove < static_cast<int32_t>(kNavWrapMoves.size())) {
		armNavWrapMove();
		return true;
	}
	return false;
}

/// Check pile-wrapped-twice's landings, and put the song back as it was.
void checkNavWrapMachine() {
	if (g_navWrapWait.expired()) {
		// The walk never finished: its landings were never recorded, and the wait has said so.
		restoreNavWrapKits();
		return;
	}
	printf("AQ-NAV-PILE turns=pile-wrapped-twice landed=%s,%s,%s wraps=%d,%d,%d in-song=%d\n",
	       g_navWrapLanded[0].c_str(), g_navWrapLanded[1].c_str(), g_navWrapLanded[2].c_str(), g_navWrapWraps[0],
	       g_navWrapWraps[1], g_navWrapWraps[2], g_navWrapLandedInstrument == g_navWrapOther ? 1 : 0);
	// The landings are display names, which keep the file's extension.
	if (g_navWrapLanded[0] != "WRAP1.XML" || g_navWrapLanded[1] != "WRAP3.XML" || g_navWrapWraps[1] != 1) {
		g_report.fail("AQ-NAV-PILE on and three more did not pass the in-song kit, wrapping once, onto WRAP3");
	}
	if (g_navWrapLanded[2] != std::string{kNavWrapInSong} + ".XML" || g_navWrapLandedInstrument != g_navWrapOther) {
		g_report.fail("AQ-NAV-PILE a pile past a second wrap, from a landing that had wrapped once, did not take the "
		              "in-song kit");
	}
	restoreNavWrapKits();
}

/// The main panel's frame as the shell last drew it, byte for byte.
std::vector<uint8_t> oledMainImage() {
	const deluge::ui::shell::OledSurface* main =
	    deluge::app::ui_host().surfaces().oled(deluge::ui::shell::SurfaceRole::Main);
	if (main == nullptr) {
		return {};
	}
	const std::span<const uint8_t> bytes = main->canvas.bytes();
	return {bytes.begin(), bytes.end()};
}

/// Check pile-wrapped-twice made by turns: the third turn was made behind the pile's walk, and the landing on the
/// in-song kit left the clip on the kit it had, the screen naming it and no working notice left up.
void checkNavWrapTurned(const std::string& name) {
	const bool stayed = name == kNavWrapFrom && g_aqClip->output != g_navWrapOther;
	// The notices the turn raised reach the display at the tick's drain, which may not have run yet.
	drain_notifications();
	const bool working = deluge::base::notify::working_up();
	// The landing raised the output's change: a shell tick redraws the screen, which then stays as drawn, and the clip
	// screen names the kit the clip stayed on, with no candidate of the walk left over.
	deluge::harness::guestTick(1);
	const std::vector<uint8_t> shown = oledMainImage();
	deluge::harness::guestTick(1);
	const std::string screen_name{
	    deluge::ports::clip_screen().name(deluge::project::ClipAddress{.clip_id = g_aqClip->id()}).name};
	const bool nameShown =
	    shown == oledMainImage() && screen_name == kNavWrapFrom
	    && deluge::storage::load::instrumentLoad.walk_candidate(static_cast<InstrumentClip*>(g_aqClip)) == nullptr;
	printf("AQ-NAV-PILE turns=pile-wrapped-twice-turned before=%s name=%s want=%s third-behind-walk=%d oled-name=%d "
	       "working=%d\n",
	       g_aqNameBefore.c_str(), name.c_str(), kNavWrapFrom, g_navThirdBehindWalk ? 1 : 0, nameShown ? 1 : 0,
	       working ? 1 : 0);
	if (!nameShown) {
		g_report.fail("AQ-NAV-PILE the OLED did not show the name of the kit the clip stayed on");
	}
	if (working) {
		g_report.fail("AQ-NAV-PILE the working notice was left up after the turn stayed where it was");
	}
	if (!g_navThirdBehindWalk) {
		g_report.fail("AQ-NAV-PILE the third turn was not made behind the pile's walk");
	}
	if (!stayed) {
		g_report.fail(
		    "AQ-NAV-PILE turns whose pile wrapped twice onto the in-song kit did not leave the clip on its kit");
	}
	PresetAcquireProbe::releasePress();
	restoreNavWrapKits();
}

/// Make the leg's gesture. False when it could not be made, recorded as a failure.
bool actAcquire() {
	const char* leg = legName(g_leg);
	g_aqClipsBefore = sessionClipList();
	g_aqRunsBefore = deluge::storage::load::PresetAcquirer::acquisitionsRun();
	g_aqSupersessionsBefore = deluge::storage::load::instrumentLoad.supersessions();
	g_aqGiveUpsBefore = deluge::storage::load::instrumentLoad.giveUps();
	g_aqNameBefore = (g_aqClip != nullptr && g_aqClip->output != nullptr) ? g_aqClip->output->name : "";
	if (g_leg == Leg::AqChange) {
		g_changeRunBefore = deluge::storage::load::instrumentLoad.confirmsRun();
		g_changeRequestsBefore = deluge::storage::directoryRequests();
	}
	if (g_leg == Leg::AqNavigate) {
		g_navRunBefore = deluge::storage::load::instrumentLoad.navigationsRun();
		g_navRequestsBefore = deluge::storage::directoryRequests();
	}
	switch (g_leg) {
	case Leg::AqNew:
		if (g_aqAct == 0) {
			PresetAcquireProbe::pressEmptyRow(emptyRow());
			return true;
		}
		if (!focusClip(g_aqClip)) {
			return setupFailed(leg, "the new-track gesture made no clip");
		}
		// shift+SYNTH on the clip view.
		markSlotScan();
		(void)deluge::ports::begin_new_instrument(OutputType::SYNTH, false,
		                                          deluge::storage::PresetConsumer::KeyboardNewInstrument);
		return true;
	case Leg::AqChange:
		if (!focusClip(g_aqClip)) {
			return setupFailed(leg, "the new-track gesture made no clip");
		}
		clipRootButton(deluge::ui::shell::ButtonId::Kit, true);
		clipRootButton(deluge::ui::shell::ButtonId::Kit, false);
		return true;
	case Leg::AqNavigate:
		if (g_aqAct == 0) {
			if (!focusClip(g_aqClip)) {
				return setupFailed(leg, "the new-track gesture made no clip");
			}
			clipRootTurn(1);
			return true;
		}
		if (g_aqAct == 1) {
			return PresetAcquireProbe::turnInGrid(g_aqClip, 1)
			       || setupFailed(leg, "the clip's grid pad could not be held");
		}
		PresetAcquireProbe::turnInArranger(g_aqClip->output, 1);
		return true;
	case Leg::AqSupersede:
		if (!focusClip(g_aqClip)) {
			return setupFailed(leg, "the new-track gesture made no clip");
		}
		deluge_audio_load_set_latency_ms(kHoldMs);
		g_aqOrphansBefore = orphanedParamManagers();
		g_aqLoadsBefore = markAcquireTier().sampleLoads;
		g_aqTurned = false;
		g_aqHeavySwapped = false;
		clipRootTurn(1);
		return true;
	case Leg::AqRefuse:
		// A synth track, a kit track and a synth track: a third press that replaced the queued second would leave no
		// kit.
		PresetAcquireProbe::pressEmptyRow(emptyRow(), OutputType::SYNTH);
		PresetAcquireProbe::pressEmptyRow(emptyRow() + 1, OutputType::KIT);
		PresetAcquireProbe::pressEmptyRow(emptyRow() + 2, OutputType::SYNTH);
		return true;
	case Leg::AqTap:
		// Each act presses the first empty row on the idle song view. The tap and the slow release let go in the same
		// tick, before the acquisition the press dispatched has landed; the slow one after a press longer than a tap,
		// on the audio clock the pad handler times presses by. Nothing renders in this scenario, so that clock is moved
		// by hand. The busy tap then holds the song's first clip before the preset lands; the queued tap is followed
		// by a second new-track press, held, whose acquisition queues behind the first.
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		g_tapRow = emptyRow();
		g_tapReleased = false;
		PresetAcquireProbe::pressRowOnView(g_tapRow);
		if (g_aqAct != 1) {
			if (g_aqAct == 2) {
				AudioEngine::audioSampleTimer += kShortPressTime + 1;
			}
			PresetAcquireProbe::releaseRowOnView(g_tapRow);
			g_tapReleased = true;
			if (!deluge::storage::load::presetAcquirer.inFlight()) {
				g_report.fail("AQ-TAP the acquisition landed before the pad was let go, so nothing was tested");
			}
		}
		if (g_aqAct == 3) {
			deluge::harness::guestPad(0, 0, 64, 1);
		}
		if (g_aqAct == 4) {
			PresetAcquireProbe::pressRowOnView(g_tapRow + 1);
		}
		return true;
	case Leg::AqClone:
		if (g_aqClip == nullptr) {
			return setupFailed(leg, "the new-track gesture made no clip");
		}
		PresetAcquireProbe::pressEmptyRow(emptyRow());
		return PresetAcquireProbe::cloneIntoEmptyColumn(g_aqClip)
		       || setupFailed(leg, "the clip has no grid pad to copy");
	case Leg::AqStall:
		if (!focusClip(g_synthClip)) {
			return setupFailed(leg, "the synth clip is missing");
		}
		deluge_audio_load_set_latency_ms(kStallHoldMs);
		g_aqNameBefore = g_synthClip->output->name;
		clipRootTurn(1);
		return true;
	case Leg::AqChangeCases: {
		if (!focusClip(g_aqClip)) {
			return setupFailed(leg, "the new-track gesture made no clip");
		}
		if ((g_aqAct % 2) == 0) {
			clipRootButton(deluge::ui::shell::ButtonId::Synth, true);
			clipRootButton(deluge::ui::shell::ButtonId::Synth, false);
			return true;
		}
		auto* clip = static_cast<InstrumentClip*>(g_aqClip);
		const auto kitIdx = static_cast<size_t>(OutputType::KIT);
		if (g_aqAct == 1) {
			clip->backedUpInstrumentDirPath[kitIdx] = kNavDir;
			clip->backedUpInstrumentName[kitIdx] = kChangeNamed;
		}
		else if (g_aqAct == 3) {
			clip->backedUpInstrumentDirPath[kitIdx] = kNavDir;
			clip->backedUpInstrumentName[kitIdx] = kChangeAbsent;
		}
		else {
			clip->backedUpInstrumentDirPath[kitIdx] = kChangeMissingDir;
			clip->backedUpInstrumentName[kitIdx] = kChangeNamed;
		}
		clipRootButton(deluge::ui::shell::ButtonId::Kit, true);
		clipRootButton(deluge::ui::shell::ButtonId::Kit, false);
		return true;
	}
	case Leg::AqNavWrap: {
		if (!focusClip(g_aqClip)) {
			return setupFailed(leg, "the new-track gesture made no clip");
		}
		if (g_aqAct == 0) {
			// The clip's kit placed at the folder's last preset: what a navigate reads is its folder and name.
			auto* kit = static_cast<Instrument*>(g_aqClip->output);
			kit->dirPath = kNavDir;
			kit->name = kNavLast;
		}
		if (g_aqAct == 2) {
			// A quick turn of three detents, each its own dispatch, as the encoder task hands them over one by one.
			for (int32_t i = 0; i < 3; i++) {
				clipRootTurn(1);
			}
			return true;
		}
		if (g_aqAct == 3) {
			clipRootTurn(1);
			clipRootTurn(1);
			clipRootTurn(-1);
			return true;
		}
		if (g_aqAct == 4) {
			clipRootTurn(2);
			return true;
		}
		if (g_aqAct == 5 || g_aqAct == 6) {
			if (g_synthClip == nullptr || g_synthClip->output == nullptr) {
				return setupFailed(leg, "the synth clip is missing");
			}
			g_navOtherNameBefore = g_synthClip->output->name;
			(void)focusClip(g_synthClip);
			clipRootTurn(1);
			if (g_aqAct == 5) {
				clipRootTurn(1);
			}
			(void)focusClip(g_aqClip);
			clipRootTurn(g_aqAct == 5 ? 1 : 2);
			return true;
		}
		if (g_aqAct == 10) {
			auto* kit = static_cast<Instrument*>(g_aqClip->output);
			kit->name = kNavHibernateName;
			kit->editedByUser = true; // an edited Instrument hibernates when it is replaced
			g_aqNameBefore = kNavHibernateName;
			clipRootTurn(-1);
			return true;
		}
		if (g_aqAct == 12 || g_aqAct == 13) {
			const char* from = g_aqAct == 12 ? kNavFailFrom : kNavLoadedFrom;
			auto* kit = static_cast<Instrument*>(g_aqClip->output);
			kit->dirPath = kNavFailDir;
			kit->name = from;
			g_aqNameBefore = from;
			g_aqTurned = false;
			g_navSecondDuringLoad = false;
			g_navDocumentReadsBefore = deluge::storage::load::instrumentLoad.documentReads();
			g_navSampleLoadsBefore = markAcquireTier().sampleLoads;
			deluge_file_bytes_set_latency_ms(kDocumentHoldMs);
			clipRootTurn(1);
			return true; // the second turn waits for the first's load to begin (runAcquireTick)
		}
		if (g_aqAct == 14) {
			return armNavWrapMachine() || setupFailed(leg, "the song has no second kit to put in the wrap folder");
		}
		if (g_aqAct == 15) {
			if (!placeNavWrapKits()) {
				return setupFailed(leg, "the song has no second kit to put in the wrap folder");
			}
			g_aqTurned = false;
			g_navThirdBehindWalk = false;
			deluge_file_directory_set_latency_ms(kNavReadHoldMs);
			const bool held = PresetAcquireProbe::turnInGrid(g_aqClip, kNavWrapMoves[0])
			                  && PresetAcquireProbe::turnInGrid(g_aqClip, kNavWrapMoves[1]);
			return held || setupFailed(leg, "the clip's grid pad could not be held");
		}
		if (g_aqAct == 16) {
			auto* kit = static_cast<Instrument*>(g_aqClip->output);
			kit->dirPath = kNavGoneDir;
			kit->name = kNavGoneFrom;
			g_aqNameBefore = kNavGoneFrom;
			g_aqTurned = false;
			g_navGoneAway = false;
			g_navGoneThirdBehindWalk = false;
			g_navGoneErrorShown = Error::NONE;
			deluge_file_directory_set_latency_ms(kNavReadHoldMs);
			clipRootTurn(1);
			clipRootTurn(1);
			return true; // the folder goes, and the third turn is made, once the first has landed (runAcquireTick)
		}
		if (g_aqAct == 11) {
			static_cast<Instrument*>(g_aqClip->output)->name = kNavInstrumentFrom;
			g_aqNameBefore = kNavInstrumentFrom;
			g_aqTurned = false;
			g_navThirdBehindWalk = false;
			deluge_file_directory_set_latency_ms(kNavReadHoldMs);
			clipRootTurn(1);
			clipRootTurn(kNavInstrumentPile);
			return true; // the third turn waits for the first to land (runAcquireTick)
		}
		if (g_aqAct >= 7) {
			const char* from = g_aqAct == 7 ? kNavPileFrom : g_aqAct == 9 ? kNavPileBackFrom : nullptr;
			if (from != nullptr) {
				static_cast<Instrument*>(g_aqClip->output)->name = from;
				g_aqNameBefore = from;
			}
			const int32_t way = g_aqAct == 9 ? -1 : 1;
			clipRootTurn(way);
			clipRootTurn(g_aqAct == 8 ? kNavLongPile : 3 * way);
			return true;
		}
		clipRootTurn(g_aqAct == 0 ? 1 : -1);
		return true;
	}
	case Leg::AqChangeStall: {
		g_aqClip = (std::ssize(currentSong->live.clips.session_clips) > 0) ? currentSong->live.clips.session_clips[0]
		                                                                   : nullptr;
		if (!focusClip(g_aqClip) || g_aqClip->output->type != OutputType::SYNTH) {
			return setupFailed(leg, "the song has no synth clip to change to a kit");
		}
		auto* clip = static_cast<InstrumentClip*>(g_aqClip);
		clip->backedUpInstrumentDirPath[static_cast<size_t>(OutputType::KIT)] = "KITS/AQCHSTALL";
		clip->backedUpInstrumentName[static_cast<size_t>(OutputType::KIT)] = kChangeNamed;
		g_slotStallOutputBefore = g_aqClip->output;
		g_aqNameBefore = g_aqClip->output->name;
		deluge_file_directory_set_latency_ms(kStallHoldMs);
		clipRootButton(deluge::ui::shell::ButtonId::Kit, true);
		clipRootButton(deluge::ui::shell::ButtonId::Kit, false);
		return true;
	}
	case Leg::AqNavStall: {
		// The blank song's default synth, placed in a folder no other leg asks for, and turned with every directory
		// open held past the browser's bound. A folder of its own because answers are keyed by path: SYNTHS would
		// have this navigate collect AqSlotStall's held open when that hold ended, inside this leg's bound.
		g_aqClip = (std::ssize(currentSong->live.clips.session_clips) > 0) ? currentSong->live.clips.session_clips[0]
		                                                                   : nullptr;
		if (!focusClip(g_aqClip)) {
			return setupFailed(leg, "the song has no session clip to navigate");
		}
		auto* synth = static_cast<Instrument*>(g_aqClip->output);
		synth->dirPath = "SYNTHS/AQNAVSTALL";
		synth->name = kAqSynthName;
		g_slotStallOutputBefore = g_aqClip->output;
		g_aqNameBefore = synth->name;
		deluge_file_directory_set_latency_ms(kStallHoldMs);
		clipRootTurn(1);
		return true;
	}
	case Leg::AqSlotStall: {
		// The blank-song legs have just run: the song's first session clip is its default synth's. Made g_aqClip so
		// checkAcquireAct's `output`/`name` read this clip.
		g_aqClip = (std::ssize(currentSong->live.clips.session_clips) > 0) ? currentSong->live.clips.session_clips[0]
		                                                                   : nullptr;
		if (!focusClip(g_aqClip)) {
			return setupFailed(leg, "the song has no session clip to press Shift+SYNTH on");
		}
		g_slotStallOutputBefore = g_aqClip->output;
		g_aqNameBefore = g_aqClip->output->name;
		deluge_file_directory_set_latency_ms(kStallHoldMs);
		markSlotScan();
		(void)deluge::ports::begin_new_instrument(OutputType::SYNTH, false,
		                                          deluge::storage::PresetConsumer::KeyboardNewInstrument);
		return true;
	}
	default:
		return false;
	}
}

/// How many of @p output's first @p drums drums are sound drums bound to their sample in @p samples.
int32_t kitDrumsBound(Output* output, const char* const* samples, int32_t drums) {
	if (output == nullptr || output->type != OutputType::KIT) {
		return 0;
	}
	int32_t bound = 0;
	int32_t index = 0;
	for (Drum* drum = static_cast<Kit*>(output)->drum_at(index); drum != nullptr && index < drums;
	     drum = static_cast<Kit*>(output)->drum_at(++index)) {
		if (drum->type == DrumType::SOUND && boundTo(firstHolder(*static_cast<SoundDrum*>(drum), 0), samples[index])) {
			bound++;
		}
	}
	return bound;
}

bool synthBoundTo(Output* output, const char* sample) {
	return output != nullptr && output->type == OutputType::SYNTH
	       && boundTo(firstHolder(*static_cast<SoundInstrument*>(output), 0), sample);
}

/// Check the gesture's outcome, once its acquisition has ended.
void checkAcquireAct() {
	followSwappedClips();
	const std::vector<Clip*> added = clipsAdded();
	const int32_t runs = deluge::storage::load::PresetAcquirer::acquisitionsRun() - g_aqRunsBefore;
	Output* output = (g_aqClip != nullptr) ? g_aqClip->output : nullptr;
	const std::string name = (output != nullptr) ? output->name : "";
	if (g_leg == Leg::AqChange) {
		const int32_t run = deluge::storage::load::instrumentLoad.confirmsRun() - g_changeRunBefore;
		const int32_t requests = deluge::storage::directoryRequests() - g_changeRequestsBefore;
		printf("AQ-CHANGE-TIER run=%d requests=%d\n", run, requests);
		if (run != 1 || requests < 1) {
			g_report.fail("AQ-CHANGE-TIER a change-type must walk once, through the directory channel");
		}
	}
	if (g_leg == Leg::AqNavigate) {
		static constexpr const char* kNavGestures[] = {"clip", "grid", "arranger"};
		const int32_t run = deluge::storage::load::instrumentLoad.navigationsRun() - g_navRunBefore;
		const int32_t requests = deluge::storage::directoryRequests() - g_navRequestsBefore;
		printf("AQ-NAV-TIER gesture=%s run=%d requests=%d\n", kNavGestures[g_aqAct], run, requests);
		if (run != 1 || requests < 1) {
			g_report.fail("AQ-NAV-TIER a preset navigate must walk once, through the directory channel");
		}
	}
	switch (g_leg) {
	case Leg::AqNew: {
		if (g_aqAct == 0) {
			g_aqClip = (added.size() == 1) ? added[0] : nullptr;
			Output* created = (g_aqClip != nullptr) ? g_aqClip->output : nullptr;
			const bool named = created != nullptr && created->name == kAqSynthName;
			const bool bound = synthBoundTo(created, kAqSynthSample);
			printf("AQ-NEW gesture=track clipsAdded=%d named=%d bound=%d name=%s runs=%d\n",
			       static_cast<int32_t>(added.size()), named ? 1 : 0, bound ? 1 : 0,
			       created != nullptr ? created->name.c_str() : "", runs);
			PresetAcquireProbe::releasePress();
			if (added.size() != 1 || !named || !bound) {
				g_report.fail(
				    "AQ-NEW the new-track gesture did not make one synth track on the first unused synth preset "
				    "with its sample bound");
			}
			break;
		}
		const bool fresh = output != nullptr && output->type == OutputType::SYNTH && name != g_aqNameBefore
		                   && name.starts_with("SYNT");
		printf("AQ-NEW gesture=instrument fresh=%d before=%s name=%s runs=%d\n", fresh ? 1 : 0, g_aqNameBefore.c_str(),
		       name.c_str(), runs);
		if (!fresh) {
			g_report.fail("AQ-NEW shift+SYNTH did not give the clip a new synth under an unused slot name");
		}
		{
			const int32_t scans = deluge::storage::load::instrumentLoad.slotScans() - g_slotScansBefore;
			const int32_t requests = deluge::storage::directoryRequests() - g_slotRequestsBefore;
			printf("AQ-SLOT name=%s want=%s scans=%d requests=%d\n", name.c_str(), kAqSlotName, scans, requests);
			if (name != kAqSlotName || scans != 1 || requests < 1) {
				g_report.fail(
				    "AQ-SLOT the new instrument's slot name must be read once, through the directory channel, "
				    "and come out as the old walk named it");
			}
		}
		break;
	}
	case Leg::AqChange: {
		const bool isKit = output != nullptr && output->type == OutputType::KIT;
		const bool named = name == kAqKitNames[0];
		const int32_t bound = kitDrumsBound(output, &kAqKitSamples[0], 1);
		printf("AQ-CHANGE kit=%d named=%d bound=%d name=%s runs=%d\n", isKit ? 1 : 0, named ? 1 : 0, bound,
		       name.c_str(), runs);
		if (!isKit || !named || bound != 1) {
			g_report.fail(
			    "AQ-CHANGE the KIT button did not land the clip on the first unused kit preset with its drum bound");
		}
		break;
	}
	case Leg::AqNavigate: {
		static constexpr const char* kGestures[] = {"clip", "grid", "arranger"};
		const bool landed = name == kAqKitNames[g_aqAct + 1];
		const int32_t bound = kitDrumsBound(output, &kAqKitSamples[g_aqAct + 1], 1);
		printf("AQ-NAVIGATE gesture=%s before=%s name=%s landed=%d bound=%d runs=%d\n", kGestures[g_aqAct],
		       g_aqNameBefore.c_str(), name.c_str(), landed ? 1 : 0, bound, runs);
		if (g_aqAct == 1) {
			PresetAcquireProbe::releasePress();
		}
		if (g_aqAct == 2) {
			PresetAcquireProbe::endArrangerAudition();
		}
		if (!landed || bound != 1) {
			g_report.fail("AQ-NAVIGATE a turn did not land the clip on the next unused kit preset with its drum bound");
		}
		break;
	}
	case Leg::AqSupersede: {
		deluge_audio_load_set_latency_ms(0);
		const bool lite = name == kAqLiteName;
		const int32_t heavyLeft = instrumentsNamed(kAqHeavyName);
		const int32_t orphansLeft = orphanedParamManagers() - g_aqOrphansBefore;
		const int32_t supersessions = deluge::storage::load::instrumentLoad.supersessions() - g_aqSupersessionsBefore;
		printf("AQ-SUPERSEDE lite=%d heavySwapped=%d heavyLeft=%d orphansLeft=%d supersessions=%d name=%s runs=%d\n",
		       lite ? 1 : 0, g_aqHeavySwapped ? 1 : 0, heavyLeft, orphansLeft, supersessions, name.c_str(), runs);
		if (!lite || g_aqHeavySwapped || heavyLeft != 0 || orphansLeft != 0 || supersessions < 1) {
			g_report.fail(
			    "AQ-SUPERSEDE a turn made while the heavy kit's samples were loading did not cancel it: the heavy "
			    "kit swapped in, or something of it was left, or the clip missed the light kit");
		}
		break;
	}
	case Leg::AqRefuse: {
		int32_t synths = 0;
		int32_t kits = 0;
		for (Clip* clip : added) {
			synths += (clip->output != nullptr && clip->output->type == OutputType::SYNTH) ? 1 : 0;
			kits += (clip->output != nullptr && clip->output->type == OutputType::KIT) ? 1 : 0;
		}
		printf("AQ-REFUSE clipsAdded=%d synths=%d kits=%d runs=%d\n", static_cast<int32_t>(added.size()), synths, kits,
		       runs);
		PresetAcquireProbe::releasePress();
		if (added.size() != 2 || synths != 1 || kits != 1 || runs != 2) {
			g_report.fail(
			    "AQ-REFUSE three new-track presses in one tick did not keep the in-flight and the queued one and "
			    "refuse the third");
		}
		break;
	}
	case Leg::AqTap: {
		static constexpr const char* kTapGestures[] = {"tap", "hold", "slow", "busy", "queued"};
		const size_t wantAdded = (g_aqAct == 4) ? 2 : 1;
		// The queued act's held press is the second track's; every other act's press is the only track's.
		Clip* const made = (added.size() == wantAdded) ? added[wantAdded - 1] : nullptr;
		// The session scene takes what landed at its tick: held while its pad is down, entered after a tap (the
		// host's transition into the clip), nothing after a long press let go.
		deluge::harness::guestTick(1);
		const auto& sessionHeld = deluge::ui::scenes::session::session_scene().held_clip();
		const bool current = made != nullptr && currentSong->getCurrentClip() == made;
		const bool entered =
		    current && deluge::gui::clip_transition_hold() == deluge::gui::ClipTransitionHold::InstrumentClipExpanding;
		const bool held = made != nullptr && sessionHeld && sessionHeld->clip.clip_id == made->id();
		const bool otherHeld = sessionHeld && (made == nullptr || sessionHeld->clip.clip_id != made->id());
		printf("AQ-TAP gesture=%s clipsAdded=%d released=%d entered=%d held=%d mode=%d runs=%d name=%s\n",
		       kTapGestures[g_aqAct], static_cast<int32_t>(added.size()), g_tapReleased ? 1 : 0, entered ? 1 : 0,
		       held ? 1 : 0, static_cast<int>(deluge::ports::view::gestures().bits()), runs,
		       made != nullptr && made->output != nullptr ? made->output->name.c_str() : "");
		if (made == nullptr) {
			g_report.fail("AQ-TAP the new-track press made no track");
		}
		else if (g_aqAct == 0 && !entered) {
			g_report.fail("AQ-TAP a new-track pad tapped before its preset landed did not enter the clip once it did");
		}
		else if (g_aqAct == 1 && !held) {
			g_report.fail("AQ-TAP a new-track pad still held when its preset landed did not hold the clip");
		}
		else if (g_aqAct == 2 && (entered || held)) {
			g_report.fail(
			    "AQ-TAP a new-track pad let go slowly before its preset landed entered or held the clip once it did");
		}
		else if (g_aqAct == 3 && (!otherHeld || entered)) {
			g_report.fail(
			    "AQ-TAP a new-track tap whose preset landed while another clip was held took the UI from that "
			    "gesture");
		}
		else if (g_aqAct == 4 && !held) {
			g_report.fail(
			    "AQ-TAP a queued new-track press still held when its preset landed did not hold its own clip: "
			    "the first track's completion took its press");
		}
		if (g_aqAct == 1 || g_aqAct == 4) {
			PresetAcquireProbe::releaseRowOnView(g_aqAct == 4 ? g_tapRow + 1 : g_tapRow);
		}
		if (g_aqAct == 3) {
			PresetAcquireProbe::releaseRowOnView(0);
		}
		deluge::ui::scenes::session::session_scene().reset();
		PresetAcquireProbe::releasePress();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		deluge::ui::scenes::spec::stage({});
		break;
	}
	case Leg::AqClone: {
		int32_t synths = 0;
		int32_t kits = 0;
		for (Clip* clip : added) {
			synths += (clip->output != nullptr && clip->output->type == OutputType::SYNTH) ? 1 : 0;
			kits += (clip->output != nullptr && clip->output->type == OutputType::KIT) ? 1 : 0;
		}
		printf("AQ-CLONE clipsAdded=%d synths=%d kits=%d runs=%d\n", static_cast<int32_t>(added.size()), synths, kits,
		       runs);
		PresetAcquireProbe::releasePress();
		if (added.size() != 2 || synths != 1 || kits != 1 || runs != 2) {
			g_report.fail("AQ-CLONE a new-track press and a grid clone made in one tick did not both make their track");
		}
		// Every output, live or hibernating, keeps a durable id of its own, and so a record of its own.
		std::vector<uint32_t> ids;
		const auto collect = [&](Output* output) {
			if (output->id()) {
				ids.push_back(*output->id());
			}
		};
		for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
			collect(output);
		}
		for (Output* output = currentSong->live.parked.parked().head(); output != nullptr; output = output->next) {
			collect(output);
		}
		std::ranges::sort(ids);
		if (std::ranges::adjacent_find(ids) != ids.end()) {
			g_report.fail("AQ-CLONE two outputs share one durable id, and so one record");
		}
		break;
	}
	case Leg::AqStall: {
		deluge_audio_load_set_latency_ms(0);
		Output* synth = g_synthClip->output;
		const bool named = synth->name == kAqStallName;
		AudioFileHolder* holder =
		    (synth->type == OutputType::SYNTH) ? firstHolder(*static_cast<SoundInstrument*>(synth), 0) : nullptr;
		const bool holderEmpty = holder != nullptr && holder->audioFile == nullptr;
		const int32_t giveUps = deluge::storage::load::instrumentLoad.giveUps() - g_aqGiveUpsBefore;
		printf("AQ-STALL named=%d holderEmpty=%d giveUps=%d before=%s name=%s runs=%d\n", named ? 1 : 0,
		       holderEmpty ? 1 : 0, giveUps, g_aqNameBefore.c_str(), synth->name.c_str(), runs);
		if (!named || !holderEmpty || giveUps != 1) {
			g_report.fail("AQ-STALL a turn whose sample load never answered did not deliver the synth with that holder "
			              "empty on the stall bound");
		}
		break;
	}
	case Leg::AqChangeCases: {
		if ((g_aqAct % 2) == 0) {
			break; // the SYNTH press only sets up the next KIT
		}
		const char* marker = (g_aqAct == 1)   ? "AQ-CHANGE-NAMED"
		                     : (g_aqAct == 3) ? "AQ-CHANGE-NEXT"
		                                      : "AQ-CHANGE-MISSING";
		const std::string want = (g_aqAct == 1)   ? kChangeNamedLands
		                         : (g_aqAct == 3) ? kChangeNextLands
		                                          : kChangeMissingLands;
		const bool isKit = output != nullptr && output->type == OutputType::KIT;
		printf("%s name=%s want=%s kit=%d runs=%d\n", marker, name.c_str(), want.c_str(), isKit ? 1 : 0, runs);
		if (!isKit || name != want || want.empty()) {
			g_report.fail("%s the KIT press did not land on the preset its remembered folder and name call for",
			              marker);
		}
		break;
	}
	case Leg::AqNavWrap: {
		if (g_aqAct == 14) {
			checkNavWrapMachine();
			break;
		}
		if (g_aqAct == 15) {
			deluge_file_directory_set_latency_ms(0);
			checkNavWrapTurned(name);
			break;
		}
		if (g_aqAct == 16) {
			deluge_file_directory_set_latency_ms(0);
			if (g_navGoneAway) {
				(void)deluge::io::rename(kNavGoneAway, kNavGoneDir);
				g_navGoneAway = false;
			}
			printf("AQ-NAV-PILE turns=pile-walk-failed before=%s name=%s want=%s third-behind-walk=%d error-shown=%d "
			       "runs=%d\n",
			       g_aqNameBefore.c_str(), name.c_str(), kNavGoneLands, g_navGoneThirdBehindWalk ? 1 : 0,
			       static_cast<int>(g_navGoneErrorShown), runs);
			if (!g_navGoneThirdBehindWalk) {
				g_report.fail("AQ-NAV-PILE the third turn was not made behind the second's walk, with its folder gone");
			}
			if (g_navGoneErrorShown == Error::NONE) {
				g_report.fail(
				    "AQ-NAV-PILE a pile's failed walk did not end with its error before the turn behind it began");
			}
			if (name != kNavGoneLands) {
				g_report.fail(
				    "AQ-NAV-PILE the turn behind a failed pile did not move one preset from the clip's own kit");
			}
			break;
		}
		if (g_aqAct >= 5) {
			static constexpr const char* kTurns[] = {
			    "other-other-on", "two-behind-other",     "pile-past-end",      "pile-past-window",  "pile-back",
			    "hibernate-one",  "pile-from-instrument", "pile-behind-failed", "pile-behind-loaded"};
			static constexpr const char* kWants[] = {kNavPastOtherOutput, kNavBehindOther, kNavPileWrapped,
			                                         kNavPileReadAgain,   kNavPileBack,    kNavHibernateTurn,
			                                         kNavFromInstrument,  kNavFailFrom,    kNavLoadedLands};
			const char* want = kWants[g_aqAct - 5];
			const bool otherKept =
			    g_aqAct >= 7 || (g_synthClip != nullptr && g_synthClip->output->name == g_navOtherNameBefore);
			printf("AQ-NAV-PILE turns=%s before=%s name=%s want=%s other-kept=%d runs=%d\n", kTurns[g_aqAct - 5],
			       g_aqNameBefore.c_str(), name.c_str(), want, otherKept ? 1 : 0, runs);
			if (name != want || !otherKept) {
				g_report.fail("AQ-NAV-PILE a turn's pile did not move as main's pending detents do");
			}
			if (g_aqAct == 10 && instrumentsNamed(kNavHibernateName) != 1) {
				g_report.fail("AQ-NAV-PILE the edited kit turned away from did not hibernate");
			}
			if (g_aqAct == 11) {
				deluge_file_directory_set_latency_ms(0);
			}
			if (g_aqAct == 13) {
				deluge_file_bytes_set_latency_ms(0);
				const int32_t loads = markAcquireTier().sampleLoads - g_navSampleLoadsBefore;
				printf("AQ-NAV-PILE pile-behind-loaded sampleLoads=%d\n", loads);
				if (!g_navSecondDuringLoad) {
					g_report.fail("AQ-NAV-PILE the second turn was not made while the first's preset loaded");
				}
				if (loads != 1) {
					g_report.fail("AQ-NAV-PILE the preset a pile turned past loaded its samples");
				}
			}
			if (g_aqAct == 12) {
				deluge_file_bytes_set_latency_ms(0);
				if (!g_navSecondDuringLoad) {
					g_report.fail("AQ-NAV-PILE the second turn was not made while the first's preset loaded");
				}
				if (deluge::storage::load::instrumentLoad.lastError() == Error::NONE) {
					g_report.fail(
					    "AQ-NAV-PILE the turn behind the failed load did not move one, onto the broken preset");
				}
			}
			if (g_aqAct == 11 && !g_navThirdBehindWalk) {
				g_report.fail(
				    "AQ-NAV-PILE the third turn was not made behind the second's walk, after the first landed");
			}
			break;
		}
		if (g_aqAct >= 2) {
			static constexpr const char* kTurns[] = {"on-on-on", "on-on-back", "two-detents"};
			static constexpr const char* kWants[] = {kNavThreeOn, kNavOnAndBack, kNavOneOn};
			const char* want = kWants[g_aqAct - 2];
			printf("AQ-NAV-ADD turns=%s before=%s name=%s want=%s runs=%d\n", kTurns[g_aqAct - 2],
			       g_aqNameBefore.c_str(), name.c_str(), want, runs);
			if (name != want) {
				g_report.fail("AQ-NAV-ADD turns made while a navigate loaded did not move on by their detents' sum");
			}
			break;
		}
		// Pinned: the far-end reads land on the folder's first and last entries.
		const char* want = (g_aqAct == 0) ? kNavFirst : kNavLast;
		printf("AQ-NAV-WRAP turn=%s before=%s name=%s want=%s runs=%d\n", g_aqAct == 0 ? "forward" : "back",
		       g_aqNameBefore.c_str(), name.c_str(), want, runs);
		if (name != want) {
			g_report.fail("AQ-NAV-WRAP a navigate off the end of a folder bigger than its window did not wrap round to "
			              "the far end");
		}
		break;
	}
	case Leg::AqChangeStall: {
		deluge_file_directory_set_latency_ms(0);
		const Error error = deluge::storage::load::instrumentLoad.lastError();
		const bool kept = output == g_slotStallOutputBefore && name == g_aqNameBefore;
		const bool idle = !deluge::storage::load::presetAcquirer.inFlight();
		printf("AQ-CHANGE-STALL error=%d kept=%d idle=%d before=%s name=%s\n", static_cast<int>(error), kept ? 1 : 0,
		       idle ? 1 : 0, g_aqNameBefore.c_str(), name.c_str());
		if (error != Error::SD_CARD || !kept || !idle) {
			g_report.fail("AQ-CHANGE-STALL a change-type whose folder open never answered must give up with the card "
			              "error, leave the clip on the synth it had, and leave nothing in flight");
		}
		break;
	}
	case Leg::AqNavStall: {
		// Runs behind AqSlotStall's held open -- the directory task serves one at a time -- and then under its own
		// hold, so no answer can arrive inside this leg's bound (each stall leg's own SD_CARD shows a bound under the
		// 30 s hold). The folder does not exist: the direct open taken before boot fails FOLDER_DOESNT_EXIST instead.
		deluge_file_directory_set_latency_ms(0);
		const Error error = deluge::storage::load::instrumentLoad.lastError();
		const bool kept = output == g_slotStallOutputBefore && name == g_aqNameBefore;
		const bool idle = !deluge::storage::load::presetAcquirer.inFlight();
		printf("AQ-NAV-STALL error=%d kept=%d idle=%d before=%s name=%s\n", static_cast<int>(error), kept ? 1 : 0,
		       idle ? 1 : 0, g_aqNameBefore.c_str(), name.c_str());
		if (error != Error::SD_CARD || !kept || !idle) {
			g_report.fail("AQ-NAV-STALL a navigate whose folder open never answered must give up with the card error, "
			              "leave the clip on the instrument it had, and leave nothing in flight");
		}
		break;
	}
	case Leg::AqSlotStall: {
		deluge_file_directory_set_latency_ms(0);
		const Error error = deluge::storage::load::instrumentLoad.lastError();
		const bool kept = output == g_slotStallOutputBefore && name == g_aqNameBefore;
		const bool idle = !deluge::storage::load::presetAcquirer.inFlight();
		printf("AQ-SLOT-STALL error=%d kept=%d idle=%d before=%s name=%s\n", static_cast<int>(error), kept ? 1 : 0,
		       idle ? 1 : 0, g_aqNameBefore.c_str(), name.c_str());
		if (error != Error::SD_CARD || !kept || !idle) {
			g_report.fail("AQ-SLOT-STALL a Shift+SYNTH whose folder open never answered must give up with the card "
			              "error, leave the clip on the instrument it had, and leave nothing in flight");
		}
		break;
	}
	default:
		break;
	}
}

/// AQ-TIER: since the leg began, its acquisitions read documents and loaded samples, and no sample was read from the
/// card on the interaction tier.
void checkAcquireTier() {
	const TierMark now = markAcquireTier();
	const int32_t reads = now.documentReads - g_aqTierMark.documentReads;
	const int32_t loads = now.sampleLoads - g_aqTierMark.sampleLoads;
	const int32_t sampleIo = now.sampleIo - g_aqTierMark.sampleIo;
	printf("AQ-TIER leg=%s documentReads=%d sampleLoads=%d sampleIo=%d\n", legName(g_leg), reads, loads, sampleIo);
	if (reads == 0 || loads == 0) {
		g_report.fail("AQ-TIER leg=%s the leg read no document or loaded no samples", legName(g_leg));
	}
	if (sampleIo != 0) {
		g_report.fail("AQ-TIER leg=%s %d sample read(s) went to the card on the interaction tier -- an acquisition's "
		              "load belongs on "
		              "the interaction tier",
		              legName(g_leg), sampleIo);
	}
}

void nextLeg();

void runAcquireTick() {
	switch (g_aqStep) {
	case AqStep::Prepare:
		prepareAcquire();
		g_aqStep = AqStep::Act;
		break;
	case AqStep::Act:
		startWait("an acquisition ending", (g_leg == Leg::AqStall || g_leg == Leg::AqSlotStall
		                                    || g_leg == Leg::AqNavStall || g_leg == Leg::AqChangeStall)
		                                       ? kMaxStallTicks
											   : kMaxLegTicks);
		if (!actAcquire()) {
			nextLeg();
			break;
		}
		g_aqStep = AqStep::Wait;
		break;
	case AqStep::Wait: {
		if (g_leg == Leg::AqNavWrap && g_aqAct == 14 && runNavWrapMachine()) {
			break;
		}
		if (g_leg == Leg::AqNavWrap && g_aqAct == 11 && !g_aqTurned
		    && deluge::storage::load::PresetAcquirer::acquisitionsRun() - g_aqRunsBefore == 2) {
			// The first turn has landed and the pile behind it is walking: thirty more, behind that walk.
			g_navThirdBehindWalk = deluge::storage::load::presetAcquirer.inFlight()
			                       && static_cast<Instrument*>(g_aqClip->output)->name == kNavInstrumentFrom;
			(void)focusClip(g_aqClip);
			clipRootTurn(kNavPastWindowPile);
			g_aqTurned = true;
			break;
		}
		if (g_leg == Leg::AqNavWrap && g_aqAct == 15 && !g_aqTurned
		    && deluge::storage::load::PresetAcquirer::acquisitionsRun() - g_aqRunsBefore == 2) {
			// The first turn has landed and the pile behind it is walking: one more, behind that walk.
			g_navThirdBehindWalk =
			    deluge::storage::load::presetAcquirer.inFlight() && g_aqClip->output->name == kNavWrapFrom;
			(void)PresetAcquireProbe::turnInGrid(g_aqClip, kNavWrapMoves[2]);
			g_aqTurned = true;
			break;
		}
		if (g_leg == Leg::AqNavWrap && g_aqAct == 16) {
			const int32_t begun = deluge::storage::load::PresetAcquirer::acquisitionsRun() - g_aqRunsBefore;
			if (!g_aqTurned && begun == 2) {
				// The first turn has landed and the pile behind it is walking: its folder goes, and one more turn is
				// made behind that walk.
				g_navGoneThirdBehindWalk =
				    deluge::storage::load::presetAcquirer.inFlight() && g_aqClip->output->name == kNavGoneFrom;
				g_navGoneAway = deluge::io::rename(kNavGoneDir, kNavGoneAway).has_value();
				(void)focusClip(g_aqClip);
				clipRootTurn(1);
				g_aqTurned = true;
				break;
			}
			if (g_navGoneAway && begun == 3) {
				// The third turn's walk has begun, its open held: the folder comes back before it reads.
				g_navGoneErrorShown = deluge::storage::load::instrumentLoad.lastError();
				(void)deluge::io::rename(kNavGoneAway, kNavGoneDir);
				g_navGoneAway = false;
			}
		}
		if (g_leg == Leg::AqNavWrap && (g_aqAct == 12 || g_aqAct == 13) && !g_aqTurned
		    && deluge::storage::load::instrumentLoad.documentReads() > g_navDocumentReadsBefore) {
			// The first turn has landed and is reading its document (a broken one in pile-behind-failed): more, behind
			// that load.
			g_navSecondDuringLoad = deluge::storage::load::instrumentLoad.inFlight();
			(void)focusClip(g_aqClip);
			clipRootTurn(g_aqAct == 12 ? 2 : 1);
			g_aqTurned = true;
			break;
		}
		if (g_leg == Leg::AqSupersede) {
			if (g_aqClip->output->name == kAqHeavyName) {
				g_aqHeavySwapped = true;
			}
			if (!g_aqTurned && markAcquireTier().sampleLoads > g_aqLoadsBefore) {
				// On past the heavy kit, once its sample load has begun.
				(void)focusClip(g_aqClip);
				clipRootTurn(1);
				g_aqTurned = true;
				break;
			}
		}
		const bool ended = g_wait.ticks() >= 1 && !deluge::storage::load::presetAcquirer.inFlight()
		                   && (g_leg != Leg::AqSupersede || g_aqTurned);
		const WaitState waited = g_wait.poll(ended);
		if (waited == WaitState::Pending) {
			break;
		}
		if (waited == WaitState::Met) {
			checkAcquireAct();
		}
		else {
			probeExpired();
		}
		if (++g_aqAct < acquireActs(g_leg)) {
			g_aqStep = AqStep::Act;
			break;
		}
		if (g_leg != Leg::AqSlotStall && g_leg != Leg::AqNavStall && g_leg != Leg::AqChangeStall
		    && g_leg != Leg::AqTap) {
			// A slot scan loads nothing, which AQ-TIER would call a leg that did no work; AQ-TAP's tracks may find
			// every synth preset already in the song.
			checkAcquireTier();
		}
		nextLeg();
		break;
	}
	}
}

/// Where a blank-song leg has got to: the boot leg only ever waits.
enum class BlankStep : uint8_t { Prepare, Act, Wait };
BlankStep g_blankStep{BlankStep::Prepare};
int32_t g_blankRunsBefore = 0;
int32_t g_blankReadsBefore = 0;
bool g_blankEdited = false;

/// Whether @p leg is one of the blank-song legs, which drive no browser.
bool isBlankLeg(Leg leg) {
	return leg == Leg::BlankBoot || leg == Leg::BlankClear || leg == Leg::BlankEdited;
}

/// @name The preset search, run through PresetWalk
///
/// PresetWalk over the nested walk fixture, through the directory channel: it descends from a start folder with no
/// presets of its own, lists each parent again on the way back up, reports exhaustion for a folder with nothing usable,
/// and does all of it on the interaction tier, waiting instead of blocking.
/// @{
deluge::storage::browse::PresetWalk g_presetWalk;
/// The search's own lister, as `InstrumentLoad` has one for its walks.
deluge::ports::HostLister g_presetWalkLister;

enum class WalkMachineStep : uint8_t { ArmFound, RunFound, ArmExhaust, RunExhaust, Report };
WalkMachineStep g_walkStep = WalkMachineStep::ArmFound;
std::string g_walkFoundName;
std::string g_walkFoundDir;
bool g_walkFound = false;
Error g_walkExhaustError = Error::NONE;
bool g_walkExhausted = false;
int32_t g_walkTierBefore = 0;
/// Ticks the search spanned. Zero would mean it never suspended, which would make PW-WALK-TIER
/// vacuous -- a walk that finishes inside one tick has not shown it can be interrupted.
int32_t g_walkTicks = 0;
int32_t g_walkMaxDepth = 0;
int32_t g_walkReReads = 0;
int32_t g_walkGiveUps = 0;

/// A machine that never finished is a failure, not a hang. The recursive walk over this fixture
/// makes 26 folder reads and each one is at most a few ticks on the directory channel.
constexpr int32_t kMaxWalkMachineTicks = 4000;

void runWalkMachineTick() {
	switch (g_walkStep) {
	case WalkMachineStep::ArmFound:
		g_walkTierBefore = deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Browser);
		g_presetWalk.arm(g_presetWalkLister, kWalkStartDir, currentSong != nullptr, OutputType::SYNTH,
		                 Availability::ANY);
		startWait("the preset search machine finishing", kMaxWalkMachineTicks);
		g_walkStep = WalkMachineStep::RunFound;
		break;

	case WalkMachineStep::RunFound:
		switch (g_wait.poll(!g_presetWalk.tick())) {
		case WaitState::Pending:
			return;
		case WaitState::Met:
			break;
		case WaitState::Expired:
			probeExpired();
			g_walkStep = WalkMachineStep::Report;
			return;
		}
		{
			const auto found = g_presetWalk.result();
			g_walkFound = found.has_value();
			g_walkFoundName = g_walkFound ? found->fileName : "";
			// Where the search ENDED: the folder the found preset lives in, not the one it started at. Every
			// acquisition fixture keeps its presets at the top level, so this leg is what holds the hit to it.
			g_walkFoundDir = g_walkFound ? found->dir : "";
		}
		g_walkTicks = g_wait.ticks();
		g_walkMaxDepth = g_presetWalk.maxDepthReached();
		g_walkReReads = g_presetWalk.reReads();
		g_walkGiveUps = g_presetWalk.depthGiveUps();
		g_walkStep = WalkMachineStep::ArmExhaust;
		break;

	case WalkMachineStep::ArmExhaust:
		// A real, empty filler folder -- NOT a missing one. The PL sibling's first draft searched a
		// folder that never existed and passed on FOLDER_DOESNT_EXIST (10), which tests a missing
		// folder rather than an exhausted search.
		g_presetWalk.arm(g_presetWalkLister, "SYNTHS/WALK/W01", currentSong != nullptr, OutputType::SYNTH,
		                 Availability::ANY);
		startWait("the exhausting preset search machine finishing", kMaxWalkMachineTicks);
		g_walkStep = WalkMachineStep::RunExhaust;
		break;

	case WalkMachineStep::RunExhaust:
		switch (g_wait.poll(!g_presetWalk.tick())) {
		case WaitState::Pending:
			return;
		case WaitState::Met:
			break;
		case WaitState::Expired:
			probeExpired();
			g_walkStep = WalkMachineStep::Report;
			return;
		}
		{
			const auto none = g_presetWalk.result();
			g_walkExhausted = !none.has_value() && none.error() == Error::NO_FURTHER_FILES_THIS_DIRECTION;
			g_walkExhaustError = none.has_value() ? Error::NONE : none.error();
		}
		g_walkStep = WalkMachineStep::Report;
		break;

	case WalkMachineStep::Report: {

		const bool descended = g_walkFound && g_walkFoundName == std::string(kNestedFilename);
		const bool endedInNested = g_walkFoundDir == std::string(kNestedPresetDir);
		printf("PW-WALK-FOUND ok=%d name=%s dir=%s\n", (int)(g_walkFound && endedInNested),
		       g_walkFound ? g_walkFoundName.c_str() : "-", g_walkFoundDir.c_str());
		// Measured directly here, unlike the PL sibling: the machine counts how deep its frame stack
		// got, so "it descended" is a fact rather than an inference from which preset came back.
		printf("PW-WALK-DEPTH ok=%d descended=%d depth=%d\n", (int)(descended && g_walkMaxDepth >= 2), (int)descended,
		       (int)g_walkMaxDepth);
		// Exactly one per filler: reaching ZNEST means climbing back out of each of the 24 empty fillers, each with a
		// folder after it, and each climb lists the parent again. A walk that gave up on a failed descent, or listed
		// a parent it had no reason to, lands off that count.
		printf("PW-WALK-REREAD ok=%d reads=%d folders=%d giveUps=%d\n", (int)(g_walkReReads == kWalkFolderCount - 1),
		       (int)g_walkReReads, (int)kWalkFolderCount, (int)g_walkGiveUps);
		printf("PW-WALK-EXHAUST ok=%d error=%d\n", (int)g_walkExhausted, (int)g_walkExhaustError);

		const int32_t tierIo =
		    deluge::storage::bytes::interactionTierIo(deluge::storage::bytes::IoTier::Browser) - g_walkTierBefore;
		// tierIo == 0 alone cannot tell "deferred properly" from "never suspended". The tick count is
		// what separates them: a search spanning ticks did no blocking card I/O BECAUSE it gave the
		// tier back between folders, which is the claim being made.
		printf("PW-WALK-TIER ok=%d tierIo=%d ticks=%d\n", (int)(tierIo == 0 && g_walkTicks > 0), (int)tierIo,
		       (int)g_walkTicks);

		if (!descended) {
			setupFailed(legName(g_leg), "the preset search machine did not reach the nested preset");
		}
		if (!endedInNested) {
			setupFailed(legName(g_leg), "the preset search machine did not name the folder it found the preset in");
		}
		if (g_walkMaxDepth < 2) {
			setupFailed(legName(g_leg), "the preset search machine never pushed a frame");
		}
		if (g_walkReReads != kWalkFolderCount - 1) {
			setupFailed(legName(g_leg), "the preset search machine did not re-read a parent for every folder it left");
		}
		if (g_walkGiveUps != 0) {
			setupFailed(legName(g_leg), "the preset search machine hit its depth bound on a one-deep fixture");
		}
		if (!g_walkExhausted) {
			setupFailed(legName(g_leg), "an exhausted search machine did not report NO_FURTHER_FILES_THIS_DIRECTION");
		}
		if (tierIo != 0) {
			setupFailed(legName(g_leg), "the preset search machine did card I/O on the interaction tier");
		}
		if (g_walkTicks == 0) {
			setupFailed(legName(g_leg), "the preset search machine never suspended, so its tier leg proves nothing");
		}
		nextLeg();
		break;
	}
	}
}
/// @}

/// The clip a blank song starts with: its first session clip. Null while a clear is between songs.
InstrumentClip* blankClip() {
	if (currentSong == nullptr || currentSong->live.clips.session_clips.empty()) {
		return nullptr;
	}
	return static_cast<InstrumentClip*>(currentSong->live.clips.session_clips[0]);
}

/// The Instrument that clip plays.
Instrument* blankInstrument() {
	InstrumentClip* clip = blankClip();
	return (clip != nullptr && clip->output != nullptr) ? static_cast<Instrument*>(clip->output) : nullptr;
}

/// Whether that Instrument is a synth with its first source bound to a file.
bool blankBound() {
	Instrument* instrument = blankInstrument();
	if (instrument == nullptr || instrument->type != OutputType::SYNTH) {
		return false;
	}
	AudioFileHolder* holder = firstHolder(*static_cast<SoundInstrument*>(instrument), 0);
	return holder != nullptr && !holder->filePath.empty();
}

/// BS-BOOT: the boot song starts on the default synth and asks for a preset once -- finding none, SYNTHS being empty
/// until the first leg writes into it.
void checkBlankBoot() {
	Instrument* instrument = blankInstrument();
	const bool isDefault =
	    instrument != nullptr && instrument->type == OutputType::SYNTH && instrument->name == kDefaultSynthName;
	const int32_t walks = deluge::storage::load::PresetAcquirer::acquisitionsRun();
	printf("BS-BOOT default=%d walks=%d outputs=%d ticks=%d\n", isDefault ? 1 : 0, walks, countOutputs(),
	       g_wait.ticks());
	if (!isDefault || walks != 1) {
		g_report.fail("BS-BOOT the boot song did not start on the default synth and ask for a preset exactly once");
	}
}

/// BS-CLEAR and BS-EDITED: what the cleared song's clip ended up holding, and at what cost.
void checkBlankClear() {
	Instrument* instrument = blankInstrument();
	const std::string name = (instrument != nullptr) ? instrument->name : "";
	const int32_t reads = deluge::storage::load::instrumentLoad.documentReads() - g_blankReadsBefore;
	if (g_leg == Leg::BlankClear) {
		printf("BS-CLEAR name=%s bound=%d reads=%d outputs=%d ticks=%d\n", name.c_str(), blankBound() ? 1 : 0, reads,
		       countOutputs(), g_wait.ticks());
		if (name.empty() || name == kDefaultSynthName || !blankBound() || reads < 1) {
			g_report.fail("BS-CLEAR a cleared song did not land on a SYNTHS preset staged by InstrumentLoad");
		}
		return;
	}
	const int32_t orphans = orphanedParamManagers();
	const int32_t outputs = countOutputs();
	printf("BS-EDITED name=%s edited=%d orphans=%d outputs=%d ticks=%d\n", name.c_str(), g_blankEdited ? 1 : 0, orphans,
	       outputs, g_wait.ticks());
	if (name != kDefaultSynthName || !g_blankEdited || orphans != 0 || outputs != 1) {
		g_report.fail("BS-EDITED a preset was swapped over an edited default synth, or something of it was left "
		              "behind");
	}
}

/// The blank-song legs: BS-BOOT waits for what boot asked for, and the two clear legs clear the song and wait for what
/// the new one asks for.
void runBlankTick() {
	switch (g_blankStep) {
	case BlankStep::Prepare:
		if (g_leg == Leg::BlankBoot) {
			startWait("the boot song's preset arriving", kMaxLegTicks);
			g_blankStep = BlankStep::Wait;
			break;
		}
		// The stall legs leave the loader holding, and a clear needs it moving again with nothing of theirs in flight.
		deluge_audio_load_set_latency_ms(0);
		switch (g_wait.poll(!deluge::storage::load::instrumentLoad.inFlight())) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			g_blankStep = BlankStep::Act;
			break;
		case WaitState::Expired:
			probeExpired();
			nextLeg();
			break;
		}
		break;
	case BlankStep::Act:
		g_blankRunsBefore = deluge::storage::load::PresetAcquirer::acquisitionsRun();
		g_blankReadsBefore = deluge::storage::load::instrumentLoad.documentReads();
		g_blankEdited = false;
		if (g_leg == Leg::BlankEdited) {
			// The preset's document and sample are held, so the default synth can be edited while the song's request is
			// still out.
			deluge_audio_load_set_latency_ms(kHoldMs);
			deluge_file_bytes_set_latency_ms(kDocumentHoldMs);
		}
		deluge::storage::load::clearSong();
		printf("PL-PROBE leg=%s cleared=1\n", legName(g_leg));
		startWait("the cleared song's preset arriving", kMaxLegTicks);
		g_blankStep = BlankStep::Wait;
		break;
	case BlankStep::Wait: {
		// The clear runs as one operation behind the gate it closes: the gate reopening is the new song arriving.
		const bool cleared = !deluge::ports::load_gate_closed();
		if (g_leg == Leg::BlankEdited && !g_blankEdited && cleared) {
			// The user edits the new song's default synth while the preset it asked for is still being read.
			Instrument* instrument = blankInstrument();
			if (instrument != nullptr) {
				instrument->editedByUser = true;
				g_blankEdited = true;
				deluge_audio_load_set_latency_ms(0);
				deluge_file_bytes_set_latency_ms(0);
			}
		}
		const bool acquired = deluge::storage::load::PresetAcquirer::acquisitionsRun() > g_blankRunsBefore;
		const bool settled = acquired || g_wait.ticks() > kBlankSettleTicks;
		const bool ready = (g_leg == Leg::BlankBoot) || cleared;
		const bool ended = ready && settled && !deluge::storage::load::instrumentLoad.inFlight();
		switch (g_wait.poll(ended)) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			if (g_leg == Leg::BlankBoot) {
				checkBlankBoot();
			}
			else {
				checkBlankClear();
			}
			nextLeg();
			break;
		case WaitState::Expired:
			probeExpired();
			nextLeg();
			break;
		}
		break;
	}
	}
}

void nextLeg() {
	// A leg's document hold ends with it, however the leg ended.
	deluge_file_bytes_set_latency_ms(0);
	g_leg = static_cast<Leg>(static_cast<uint8_t>(g_leg) + 1);
	g_walkStep = WalkMachineStep::ArmFound;
	g_step = Step::Prepare;
	g_aqStep = AqStep::Prepare;
	g_blankStep = BlankStep::Prepare;
	startWait("a load from an earlier leg ending", kMaxStallTicks);
}

void runTick() {
	followSwappedClips();
	if (g_leg == Leg::Done) {
		// PL-LISTING-TIER: each leg's browser, from its open to its first folder landed, made no card call on the
		// interaction tier: the folder was listed through the directory channel.
		if (g_listingTier.report("PL-LISTING") != 0) {
			g_report.fail("LISTING-TIER a browser's listing made synchronous card calls on the interaction tier");
		}
		g_report.printResult();
		fflush(stdout);
		g_summaryPrinted = true;
		return;
	}
	if (isAcquireLeg(g_leg)) {
		runAcquireTick();
		return;
	}
	if (isBlankLeg(g_leg)) {
		runBlankTick();
		return;
	}
	if (g_leg == Leg::WalkMachine) {
		runWalkMachineTick();
		return;
	}
	switch (g_step) {
	case Step::Prepare:
		prepareLeg();
		g_step = Step::Open;
		break;
	case Step::Open:
		startWait("a browser listing finishing", kMaxListingTicks);
		g_step = openLeg() ? Step::Listing : Step::Prepare;
		if (g_step == Step::Prepare) {
			nextLeg();
		}
		break;
	case Step::Listing:
	case Step::SelectWait:
		if (g_leg == Leg::Supersede && static_cast<Instrument*>(g_kitClip->output)->name == kHeavyName) {
			g_heavySwapped = true;
		}
		switch (g_wait.poll(!listingBusy())) {
		case WaitState::Pending:
			return;
		case WaitState::Met:
			g_listingTier.close(); // the browser's opening listing has landed
			break;
		case WaitState::Expired:
			probeExpired();
			nextLeg();
			return;
		}
		if (g_step == Step::Listing) {
			g_step = Step::Select;
			break;
		}
		if (g_leg == Leg::MidiDef) {
			const auto& browser = deluge::ui::scenes::browser::browser_scene();
			printf("PL-SELECT leg=%s file=%s/%s\n", legName(g_leg), std::string{browser.current_dir()}.c_str(),
			       std::string{browser.entered_text()}.c_str());
		}
		else {
			printf("PL-SELECT leg=%s file=%s/%s\n", legName(g_leg), std::string{presetBrowser().current_dir()}.c_str(),
			       presetBrowserFileName().c_str());
		}
		startWait("the selection's scroll-load finishing", kMaxLegTicks);
		g_step = actsWithoutSettling() ? Step::Act : Step::Settle;
		break;
	case Step::Settle:
		// The load the selection started, left to finish as a user waits for it before pressing anything: a
		// scroll-load still in flight would otherwise land after the leg's own load.
		switch (g_wait.poll(!(g_leg == Leg::Supersede
		                          ? markTier().sampleLoads == g_heavyLoadsBefore
								  : g_leg != Leg::MidiDef && deluge::ports::preset_load().in_flight()))) {
		case WaitState::Pending:
			return;
		case WaitState::Met:
			break;
		case WaitState::Expired:
			probeExpired();
			nextLeg();
			return;
		}
		printf("PL-PROBE leg=%s settled ticks=%d\n", legName(g_leg), g_wait.ticks());
		g_step = Step::Act;
		break;
	case Step::Select:
		// The held legs hold the loader from the selection on, so the scroll-load it starts is held too.
		if (g_leg == Leg::Supersede || g_leg == Leg::Gate) {
			deluge_audio_load_set_latency_ms(kHoldMs);
		}
		else if (g_leg == Leg::Stall || g_leg == Leg::RevertStall) {
			deluge_audio_load_set_latency_ms(kStallHoldMs);
		}
		g_heavySwapped = false;
		g_orphansBefore = orphanedParamManagers();
		g_heavyLoadsBefore = markTier().sampleLoads;
		g_gateTried = false;
		g_gateWhileRunning = false;
		g_gateTypeRefused = false;
		g_gateEncoderRefused = false;
		if (g_leg != Leg::MidiDef) {
			presetBrowser().select_path(legPreset());
		}
		startWait("a browser listing finishing", kMaxListingTicks);
		g_step = Step::SelectWait;
		break;
	case Step::Act:
		actLeg();
		startWait("the leg's load ending",
		          (g_leg == Leg::Stall || g_leg == Leg::RevertStall) ? kMaxStallTicks : kMaxLegTicks);
		g_step = Step::Wait;
		break;
	case Step::Wait:
		if (g_leg == Leg::Supersede) {
			listingBusy();
			if (static_cast<Instrument*>(g_kitClip->output)->name == kHeavyName) {
				g_heavySwapped = true;
			}
		}
		if (g_leg == Leg::Gate) {
			tickGate();
		}
		if (isRevertLeg(g_leg)) {
			tickRevert();
		}
		// A load's end closes the browser on the guest's tick after it.
		tickGuest();
		switch (g_wait.poll(legEnded())) {
		case WaitState::Pending:
			break;
		case WaitState::Met:
			checkLeg();
			nextLeg();
			break;
		case WaitState::Expired:
			probeExpired();
			nextLeg();
			break;
		}
		break;
	}
}

} // namespace

extern "C" {

void deluge_scenario_preset_load_begin(void) {
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_leg = Leg::BlankBoot;
	g_step = Step::Prepare;
	g_blankStep = BlankStep::Prepare;
	g_stepDone = false;
	g_summaryPrinted = false;
	g_report.reset();
	startWait("a load from an earlier leg ending", kMaxStallTicks);
	g_synth = nullptr;
	g_synthClip = nullptr;
	g_kitClip = nullptr;
	g_tierMark = {};
	g_aqStep = AqStep::Prepare;
	g_aqClip = nullptr;
}

bool deluge_scenario_preset_load_complete(void) {
	return g_summaryPrinted;
}

void deluge_scenario_preset_load_dispatch_step(void) {
	if (g_summaryPrinted) {
		return;
	}
	g_stepDone = false;
	runTick();
	// Nothing this tick queued runs anywhere else: the step is done when the tick returns.
	g_stepDone = true;
}

bool deluge_scenario_preset_load_step_done(void) {
	if (runPendingFixture()) {
		return false;
	}
	return g_stepDone;
}

int32_t deluge_scenario_preset_load_failures(void) {
	return g_report.failures();
}

} // extern "C"
