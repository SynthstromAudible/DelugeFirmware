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
/// @brief A song load takes every UI down for its whole length. While the UI stack is empty, input and UI timers
/// must reach no UI that was open before the load (SU-INERT), the arming gestures the load itself answers must still
/// reach it (SU-REPEATS, SU-HOLD) and its popup stay up under a knob turn (SU-POPUP), and once the outgoing song has
/// been swapped out nothing the empty stack reaches may still point into it (SU-RETIRED). Pads held when the UIs go
/// down are released through them (SU-AUDITION) with no undo action left against the outgoing song (SU-UNDO), and a
/// load that fails after that puts the surviving song's UI back (SU-FAILED).
///
/// Gate stale-ui:
///     a song load takes every UI down for its whole length, and while the UI stack is empty nothing may act on a UI
///     the load took down. inert_while_empty: with a probe UI open over the clip view and the song playing, a learned
///     MIDI NEXT_SONG arrives on DIN; on every step the stack is empty, a button, a pad, the scroll and mod encoders
///     are delivered through the app's own dispatchers and the UI-specific and BACK long-press timers are set to fire,
///     and a mod encoder button is pressed before the swap and released after it; neither getCurrentUI() nor any of
///     those, nor the graphics routine, may reach the probe (SU-INERT). The armed swap's loop count must still follow
///     the select encoder, though the UI the load took down was not the load browser (SU-REPEATS), and a knob turn on
///     the still-playing song must leave the load's LOADING popup up (SU-POPUP), and once the load is over no action
///     the knobs logged against the outgoing song may be left in the undo history (SU-KNOBUNDO). retired_song: with the
///     menu open on a synth clip, as the clip view's SELECT opens it, NEXT_SONG loads the next song; on both sides of
///     the swap the stack is empty, and getCurrentUI() must not report the menu, whose sound belongs to the outgoing
///     song the load frees; once the load is over the menu must not be open on that song, and the view must no longer
///     point into it (SU-RETIRED). swap_work: in the same leg, MIDI follow holds the outgoing song's clip for a
///     note-off when NEXT_SONG arrives; the render makes the armed swap and only asks the interaction tier for its side
///     of it, so at the first interaction-tier entry after the swap -- where any MIDI handler or other job would run --
///     no stored clip may name a clip outside the current song, the mode must be the load's new-song-playing mode, the
///     load's screen must be up (the loading animation, or as on `main` since #5456 the armed launch's own popup, which
///     the animation no longer replaces), the instrument load
///     must have been told a song was made current, and a note an
///     external MIDI keyboard auditioned on the outgoing song's synth while the load waited on the armed swap must no
///     longer be auditioning once the swap's interaction side has run (SU-SWAPWORK). held_audition: an audition pad
///     held on the clip view when NEXT_SONG arrives must be released, its pad no longer pressed and its instrument no
///     longer auditioning, by the first step the stack is empty, while the song it plays is still current
///     (SU-AUDITION). dropped_swap: in the same leg the request queue is flooded (a host-only knob) at the render's
///     swap, so the swap's place in it is lost; its own slot must still carry it: the queue overflowed, the load ended
///     (its mode moved on), and an external MIDI audition on the outgoing song was stopped (SU-SWAPDROP). tapped_note:
///     a note on the clip is tapped again and NEXT_SONG arrives before the tap ends; the release the load gives that
///     pad deletes the note and records an undo action against the outgoing song, and no action may be left in the undo
///     history once the load ends (SU-UNDO). hold_load_to_launch: LOAD pressed in the load browser starts a load and,
///     held, keeps the swap waiting; its release, with the stack empty, must arm the swap and the load must end
///     (SU-HOLD). failed_load: playing, NEXT_SONG moves on to a song whose one clip names an instrument it lacks, so
///     the parse fails after every UI was taken down; the old song must survive and be back in front of a root UI that
///     getCurrentUI() reports (SU-FAILED). arrangement_record: an audio clip is recorded into the arranger through the
///     session view's own gesture (RECORD held, SESSION pressed) and a knob turn writes the arrangement-only clip it
///     records into; at the loop end the render moves the recording on to a new clone, and the knobs, still on the
///     session clip, must resolve to the new clip, its param manager and its output (SU-ARRANGE). Only the interaction
///     tier writes the knobs' render-visible words (the song they are in, the param manager automation is compared
///     against) -- the render asks for a release and the interaction tier makes it before its next job -- so across the
///     whole run, both armed swaps and the arranger recording included, no render block may change them (SU-STACK
///     renderWrites=0, a host-only probe around every render block). Nor may any render block write the other state a
///     swap changes that only the interaction tier owns: MIDI follow's stored clips, the loading animation (an armed
///     launch's repeat countdown included), the instrument load's notification, currentUIMode, the load's deleted-parts
///     flag or the outgoing song's auditioning (SU-SWAP, all six counts 0: the writers that are functions count a call
///     made on the audio tier, the globals are compared across each render block).

#include "base/notify/outcome.h"
#include "board_config.h"
#include "board_layout.hpp"
#include "gui/ui/shell_host/knob_focus.h"
#include "libdeluge/file_io.h"
#include "libdeluge/system.h"
#include "model/lane_owner.h"
#include "project/device_settings.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "session_clips.h"
#include "support/midi_settings_held.h"

#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/session_root.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/encoder_input.h"
#include "hid/encoders.h"
#include "hid/matrix/matrix_driver.h"
#include "io/file.hpp"
#include "io/midi/midi_engine.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/instrument/instrument.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "playback/render_requests.h"
#include "storage/load/instrument_load.h"
#include "storage/load/song_loader.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/registry.h"
#include "util/menu_entry.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>

import deluge.ui.gfx.color;

using deluge::storage::load::songLoader;
using deluge::ui::gfx::Color;

// See staging_release_scenario.cpp: the app's printf alias has no provider in this harness.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(stale_ui);

// MIDI follow's stored clips, one per note, for the note-off (io/midi/midi_follow.cpp).
extern Clip* clipForLastNoteReceived[kMaxMIDIValue + 1];

// The harness's DIN note script (audio/host.rs).
extern "C" {
int32_t deluge_host_midi_script_start(const char* path);
uint32_t deluge_host_midi_script_released(void);
}

namespace Buttons {
/// What `Buttons::buttonAction` records of each button before it dispatches the press (`hid/buttons.cpp`).
extern bool buttonStates[NUM_BUTTON_COLS + 1][NUM_BUTTON_ROWS];
} // namespace Buttons

namespace {

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

/// @brief The knobs' owner lane, resolved now from View's focus: none unless the focus is on the current song.
struct KnobOwner {
	std::optional<deluge::bridge::LaneTarget> lane = deluge::gui::shell_host::knob_owner_lane();
	/// @brief The owner the knobs move, or null.
	[[nodiscard]] deluge::model::LaneOwner owner() const { return lane ? lane->owner : deluge::model::LaneOwner{}; }
	/// @brief The owner's param manager, or null.
	[[nodiscard]] ParamManager* params() const { return lane ? lane->engine_manager : nullptr; }
	/// @brief The clip or song the owner is in, or null.
	[[nodiscard]] TimelineCounter* counter() const { return lane ? lane->timeline : nullptr; }
};

/// A UI that counts every call made into it after it has left the UI stack. Anything that reaches it then is acting
/// on a UI the user can no longer see, against whatever song it was opened over.
class StaleProbeUI final : public UI {
public:
	int32_t stale = 0;
	int32_t calls = 0;

	ActionResult padAction(int32_t, int32_t, int32_t) override {
		note();
		return ActionResult::DEALT_WITH;
	}
	ActionResult buttonAction(deluge::hid::Button, bool) override {
		note();
		return ActionResult::NOT_DEALT_WITH;
	}
	ActionResult horizontalEncoderAction(int32_t) override {
		note();
		return ActionResult::DEALT_WITH;
	}
	ActionResult verticalEncoderAction(int32_t) override {
		note();
		return ActionResult::DEALT_WITH;
	}
	void selectEncoderAction(int8_t) override { note(); }
	void modEncoderAction(int32_t, int32_t) override { note(); }
	void modButtonAction(uint8_t, bool) override { note(); }
	void modEncoderButtonAction(uint8_t, bool) override { note(); }
	void graphicsRoutine() override { note(); }
	ActionResult timerCallback() override {
		note();
		return ActionResult::DEALT_WITH;
	}
	ActionResult exitUI() override {
		note();
		return ActionResult::DEALT_WITH;
	}
	void scrollFinished() override { note(); }
	bool renderMainPads(uint32_t, Color image[][kDisplayWidth + kSideBarWidth],
	                    uint8_t[][kDisplayWidth + kSideBarWidth], bool) override {
		if (image != nullptr) {
			note();
		}
		return true;
	}
	void renderOLED(deluge::hid::display::oled_canvas::Canvas&) override { note(); }
	UIType getUIType() override { return UIType::NONE; }

private:
	void note() {
		calls++;
		if (!isUIOpen(this)) {
			stale++;
		}
	}
};

StaleProbeUI g_probe;

enum class Stage : uint8_t {
	Loading,       ///< The blank song's preset load.
	Listing,       ///< NEXT_SONG is set up and sent, the folder holding the song it moves on to.
	InertRun,      ///< inert_while_empty: a probe UI on top, MIDI NEXT_SONG, input and timers during the load.
	EditorSetup,   ///< retired_song: the loaded song is given a synth clip.
	EditorRun,     ///< ...the menu on top, NEXT_SONG, and the swap watched.
	AuditionSetup, ///< held_audition: an audition pad held on the clip view when NEXT_SONG arrives.
	AuditionRun,   ///< ...the note must end when the UIs are taken down, not at the swap.
	NoteSetup,     ///< tapped_note: a note pad tapped on the clip view when NEXT_SONG arrives.
	NoteRun,       ///< ...the undo action its release records must not outlive the outgoing song.
	HoldStart,     ///< hold_load_to_launch: LOAD pressed in the load browser and held through the load.
	HoldRelease,   ///< ...released once the load waits on it; the swap must arm and the load end.
	FailedRun,     ///< failed_load: NEXT_SONG onto a song that cannot be read; the surviving song gets its UI back.
	ArrangeSetup,  ///< arrangement_record: an audio clip recorded into the arranger, the knobs on its recording.
	ArrangeRun,    ///< ...the render moves the recording on to a new clip at the loop end; the knobs must follow.
	Report,
	Done,
};

/// Steps the blank song's preset load is given. A step is about two virtual milliseconds.
constexpr int32_t kMaxLoadSteps = 20000;
/// Steps a listing, or a whole song load, is given to settle.
constexpr int32_t kMaxSettleSteps = 20000;

constexpr const char* kSongA = "SONGS/SUA.XML";
constexpr const char* kSongB = "SONGS/SUB.XML";
constexpr const char* kSongText = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<song\n\tfirmwareVersion=\"c1.3.0\"\n"
                                  "\tearliestCompatibleFirmware=\"4.1.0-alpha\"\n>\n</song>\n";
/// A song whose parse fails after the load has taken every UI down: its one clip names an instrument it does not
/// have, which the song's read reports as corrupt.
constexpr const char* kUnreadableSongText =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<song\n\tfirmwareVersion=\"c1.3.0\"\n"
    "\tearliestCompatibleFirmware=\"4.1.0-alpha\"\n>\n\t<sessionClips>\n"
    "\t\t<instrumentClip instrumentPresetName=\"SUMISSING\" />\n\t</sessionClips>\n</song>\n";
constexpr uint8_t kNextSongNote = 0x30;
/// The clip view's audition column.
constexpr int32_t kAuditionX = kDisplayWidth + 1;

Stage g_stage = Stage::Loading;
bool g_stepDone = false;
ScenarioReport g_report{"SU"};
/// The wait of the stage running; each stage that waits starts its own.
Wait g_wait{g_report, "SETUP the blank song's preset load", kMaxLoadSteps};

std::string g_scriptPath;
int32_t g_events = 0;
Song* g_songBefore = nullptr;
Clip* g_clipBefore = nullptr;
/// Compared by address only: once the old song is freed, nothing it held may be dereferenced.
deluge::model::LaneOwner g_modBefore;
/// The old song's record, which the menu's context names; compared by address only, as `g_modBefore` is.
const deluge::project::Song* g_modelBefore = nullptr;
bool g_loadSeen = false;

/// inert_while_empty: what was delivered while the stack was empty, and what reached a UI from before the load.
int32_t g_emptySteps = 0;
int32_t g_staleCurrent = 0;
bool g_repeatsTried = false;
bool g_repeatsMoved = false;
/// The armed swap's LOADING popup, and whether a knob turn left it up.
bool g_popupTried = false;
bool g_popupKept = false;
/// A mod encoder button pressed before the swap and released after it.
bool g_modButtonPressed = false;
bool g_modButtonReleased = false;

/// retired_song: steps seen before and after the swap with the stack empty, and what they found.
int32_t g_preSwapSteps = 0;
int32_t g_postSwapSteps = 0;
int32_t g_staleEditor = 0;
/// retired_song: whether the menu was still open, editing the outgoing song, once the load was over.
bool g_guestOnOldSong = false;
int32_t g_staleView = 0;

/// hold_load_to_launch.
bool g_unarmedSeen = false;

/// held_audition: the instrument auditioned (compared, and read only while its song is current), and what the first
/// step with the stack empty found.
Instrument* g_auditioned = nullptr;
bool g_auditionChecked = false;
bool g_padStillPressed = false;
bool g_stillAuditioning = false;
/// arrangement_record: the session clip recorded from, the arrangement-only clip the knobs were put on, and what the
/// render moved the recording on to.
Clip* g_recordedFrom = nullptr;
Clip* g_recordingInto = nullptr;
Clip* g_movedTo = nullptr;

/// deluge::playback::renderStackWrites() when the running leg began, so a leg's line says which leg the render wrote
/// in.
int32_t g_stackWritesAtLegStart = 0;

/// retired_song, swap_work: the note MIDI follow is given a stored clip of the outgoing song for, the swap's
/// instrument-load notifications before the leg, and what the first interaction-tier entry after the swap found.
constexpr int32_t kPlantedNote = 60;
int32_t g_madeCurrentAtLegStart = 0;
bool g_swapWorkChecked = false;
int32_t g_staleFollowClips = 0;
bool g_armedAfterSwap = false;
bool g_animationAfterSwap = false;
/// swap_work: whether the load's own popup was up at the first interaction-tier entry after the swap.
bool g_loadPopupAfterSwap = false;
int32_t g_madeCurrentAfterSwap = 0;
/// swap_work, dropped_swap: a note an external MIDI keyboard auditions on the outgoing song's instrument while the load
/// waits on its armed swap, and whether the outgoing song was still auditioning once the swap's interaction side ran.
constexpr int32_t kExternalNote = 72;
constexpr int32_t kExternalChannel = 1;
bool g_externalAuditioned = false;
int32_t g_outgoingAuditioning = -1;
/// dropped_swap: the queue is flooded at the swap, so only the swap's own slot carries it.
int32_t g_overflowsAtLegStart = 0;
bool g_dropAuditioned = false;
int32_t g_dropOutgoingAuditioning = -1;

/// swap_clock: the current song's set tempo and the clock's, read at the first interaction-tier step after an armed
/// swap (its interaction side has run): the swap must leave them the same (SU-SWAPCLOCK).
struct SwapClock {
	bool seen = false;
	uint64_t settings = 0;
	uint64_t clock = 0;
};
SwapClock g_editorSwapClock;
SwapClock g_floodedSwapClock;

/// @brief [interaction] The current song's set tempo and the clock's, now.
SwapClock swapClockNow() {
	return {.seen = true,
	        .settings = currentSong->settings().samples_per_timer_tick_big,
	        .clock = playbackHandler.clock().samples_per_timer_tick_big};
}

/// @brief Prints @p seen under @p stage, and fails the run when the swap left the set tempo and the clock apart.
void reportSwapClock(const char* stage, const SwapClock& seen) {
	printf("SU-SWAPCLOCK stage=%s seen=%d settings=%llu clock=%llu\n", stage, seen.seen ? 1 : 0,
	       static_cast<unsigned long long>(seen.settings), static_cast<unsigned long long>(seen.clock));
	if (!seen.seen) {
		g_report.fail("SWAPCLOCK %s no step saw the song after its swap, so nothing was tested", stage);
	}
	else if (seen.settings != seen.clock) {
		g_report.fail("SWAPCLOCK %s the swapped-in song's set tempo is not the tempo its clock plays", stage);
	}
}

/// The note pad tapped just before NEXT_SONG: its release deletes the note and records an undo action.
constexpr int32_t kNoteX = 0;
constexpr int32_t kNoteY = 3;
bool g_noteTapped = false;

/// Starts the next stage's wait: @p what is the stage's tag and what it awaits ("INERT the NEXT_SONG load").
/// The load's popups and animation are notices: what the screen will show is what was raised last.
/// The token of the LOADING popup raised last, or 0.
deluge::base::notify::PopupToken g_loadingPopup = 0;
/// Whether the working animation was raised and not cleared since.
bool g_workingRaised = false;

/// @brief Watches the notices the load raises; installed for the run.
void watchLoadNotices(const deluge::base::notify::Notice& n, deluge::base::notify::NoticeTurn turn) {
	using deluge::base::notify::Notice;
	if (turn != deluge::base::notify::NoticeTurn::Pushed) {
		return;
	}
	if (n.kind == Notice::Kind::Text && n.popup_type == static_cast<uint8_t>(PopupType::LOADING)) {
		g_loadingPopup = n.token;
	}
	else if (n.kind == Notice::Kind::Working) {
		g_workingRaised = true;
	}
	else if (n.kind == Notice::Kind::ClearWorking) {
		g_workingRaised = false;
	}
}

/// @return Whether the load's LOADING popup is the one in the popup slot.
bool loadingPopupUp() {
	return deluge::base::notify::popup_up(g_loadingPopup);
}

void startWait(const char* what) {
	g_wait = Wait{g_report, what, kMaxSettleSteps};
}

/// Polls the stage's wait with whether its condition holds now; true once it does. A wait that runs out ends the run at
/// the report, having recorded its failure.
bool settled(bool met) {
	const WaitState state = g_wait.poll(met);
	if (state == WaitState::Expired) {
		g_stage = Stage::Report;
	}
	return state == WaitState::Met;
}

bool stackEmpty() {
	return getRootUI() == nullptr;
}

/// An external MIDI keyboard's note on @p output (a melodic instrument of the current song), as MIDI input auditions
/// it; returns whether it is auditioning.
bool auditionFromExternalMidi(Output* output) {
	if (output == nullptr || output->type != OutputType::SYNTH) {
		return false;
	}
	auto* instrument = static_cast<MelodicInstrument*>(output);
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
	instrument->beginAuditioningForNote(modelStack, kExternalNote, 100, zeroMPEValues, kExternalChannel);
	return instrument->isNoteAuditioning(kExternalNote);
}

/// MIDI follow's stored clips that are not one of the current song's: each would send a note-off into another song.
/// Compared by address only.
int32_t staleFollowClips() {
	int32_t stale = 0;
	for (Clip* stored : clipForLastNoteReceived) {
		if (stored == nullptr) {
			continue;
		}
		const bool ofCurrentSong = std::ranges::contains(currentSong->live.clips.session_clips, stored)
		                           || std::ranges::contains(currentSong->live.clips.arrangement_only_clips, stored);
		stale += ofCurrentSong ? 0 : 1;
	}
	return stale;
}

void writeSong(const char* path, std::string_view text = kSongText) {
	if (auto file = deluge::io::File::open(path, DELUGE_FILE_WRITE_CREATE); file.has_value()) {
		(void)file->write(std::as_bytes(std::span{text.data(), text.size()}));
	}
}

/// The DIN script: one press of the note the learned NEXT_SONG command listens for.
std::string writeNextSongScript() {
	std::error_code error;
	const std::filesystem::path path =
	    std::filesystem::temp_directory_path(error) / ("deluge-stale-ui-" + std::to_string(::getpid()) + ".notes");
	if (error) {
		return {};
	}
	FILE* file = std::fopen(path.c_str(), "w");
	if (file == nullptr) {
		return {};
	}
	std::fprintf(file, "0 90 %02X 64\n2000 80 %02X 00\n", kNextSongNote, kNextSongNote);
	std::fclose(file);
	return path.string();
}

/// The clip view in front of the song's first clip.
Clip* frontClip(const char* stage) {
	Clip* clip = currentSong->live.clips.session_clips.empty() ? nullptr : currentSong->live.clips.session_clips[0];
	if (clip == nullptr || clip->output == nullptr || clip->output->type != OutputType::SYNTH) {
		g_report.fail("%s the song has no synth clip", stage);
		return nullptr;
	}
	currentSong->setCurrentClip(clip);
	changeRootUI(&instrumentClipRootView());
	return clip;
}

/// A load is over once its completion has run and the song it brought in is in front of a root UI.
bool loadOver() {
	return !songLoader.loadInFlight() && currentSong != g_songBefore && !stackEmpty();
}

/// Every kind of input and UI timer the app delivers, through the app's own dispatchers.
void deliverEverything() {
	using namespace deluge::hid;
	(void)Buttons::buttonAction(button::SYNTH, true);
	(void)Buttons::buttonAction(button::SYNTH, false);
	(void)matrixDriver.padAction(3, 3, 64);
	(void)matrixDriver.padAction(3, 3, 0);
	encoders::functionEncoderAt(1).applyEdges(4); // scrollX
	encoders::functionEncoderAt(0).applyEdges(4); // scrollY
	encoders::modEncoderAt(0).applyEdges(1);
	(void)encoders::interpretEncoders();
	uiTimerManager.setTimer(TimerName::UI_SPECIFIC, 1);
	uiTimerManager.setTimer(TimerName::BACK_MENU_EXIT, 1);
}

void stepLoading() {
	if (!settled(!currentSong->blankPresetPending && !deluge::storage::load::instrumentLoad.acquisitionInFlight())) {
		return;
	}
	if (frontClip("SETUP") == nullptr) {
		g_stage = Stage::Report;
		return;
	}
	(void)deluge::io::mkdir("SONGS");
	writeSong(kSongA);
	writeSong(kSongB);
	currentSong->setSongFullPath(kSongA);
	g_stage = Stage::Listing;
}

/// NEXT_SONG walks the current song's folder, which now holds the two songs it moves between.
void stepListing() {
	deluge::test::midi_settings::learn_command(deluge::project::GlobalCommand::NEXT_SONG, nullptr, 0, kNextSongNote);

	// inert_while_empty: NEXT_SONG moves on only while the song plays.
	playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
	if (frontClip("INERT") == nullptr || !openUI(&g_probe) || getCurrentUI() != &g_probe) {
		g_report.fail("INERT the probe UI could not be opened over the clip view");
		g_stage = Stage::Report;
		return;
	}
	g_probe.stale = 0;
	g_probe.calls = 0;
	g_songBefore = currentSong;
	g_scriptPath = writeNextSongScript();
	g_events = g_scriptPath.empty() ? -1 : deluge_host_midi_script_start(g_scriptPath.c_str());
	if (g_events <= 0) {
		g_report.fail("INERT the DIN script could not be written or armed");
		g_stage = Stage::Report;
		return;
	}
	startWait("INERT the MIDI NEXT_SONG load");
	g_stage = Stage::InertRun;
}

/// While the load has the stack empty, deliver every kind of input and timer; none may reach the probe.
void stepInertRun() {
	g_loadSeen = g_loadSeen || songLoader.loadInFlight();
	if (songLoader.loadInFlight() && stackEmpty()) {
		g_emptySteps++;
		if (getCurrentUI() == &g_probe) {
			g_staleCurrent++;
		}
		deliverEverything();
		// The armed swap's loop count is the select encoder's to change, whichever UI the load took down.
		if (!g_repeatsTried && songLoader.arm_state() == deluge::base::notify::ArmState::Armed) {
			g_repeatsTried = true;
			const int32_t before = session.numRepeatsTilLaunch;
			deluge::hid::encoders::functionEncoderAt(3).applyEdges(4);
			(void)deluge::hid::encoders::interpretEncoders();
			g_repeatsMoved = session.numRepeatsTilLaunch == before + 1;
			// That raised the LOADING popup; a knob turn on the still-playing song must leave it the one shown once the
			// pass's outcomes are presented.
			g_popupTried = true;
			deluge::hid::encoders::modEncoderAt(0).applyEdges(1);
			(void)deluge::hid::encoders::interpretEncoders();
			deluge::gui::ui::shellRuntime().shell().drain_outcomes();
			g_popupKept = loadingPopupUp();
		}
		// A mod encoder button held across the swap: pressed on the playing song, released once it is swapped out.
		const bool swapped = currentSong != g_songBefore;
		if (!swapped && !g_modButtonPressed) {
			g_modButtonPressed = true;
			(void)Buttons::buttonAction(deluge::hid::button::MOD_ENCODER_0, true);
		}
		else if (swapped && g_modButtonPressed && !g_modButtonReleased) {
			g_modButtonReleased = true;
			(void)Buttons::buttonAction(deluge::hid::button::MOD_ENCODER_0, false);
		}
	}
	if (!settled(loadOver())) {
		return;
	}
	printf("SU-INERT loadSeen=%d emptySteps=%d staleCurrent=%d probeStale=%d probeCalls=%d modButton=%d/%d steps=%d\n",
	       g_loadSeen ? 1 : 0, g_emptySteps, g_staleCurrent, g_probe.stale, g_probe.calls, g_modButtonPressed ? 1 : 0,
	       g_modButtonReleased ? 1 : 0, g_wait.ticks());
	if (!g_loadSeen || g_emptySteps == 0) {
		g_report.fail("INERT no step saw the load with the UI stack empty, so nothing was tested");
	}
	if (!g_modButtonReleased) {
		g_report.fail("INERT no mod encoder button was held across the swap, so that was not tested");
	}
	if (g_staleCurrent != 0) {
		g_report.fail("INERT getCurrentUI() reported a UI from before the load while the stack was empty");
	}
	if (g_probe.stale != 0) {
		g_report.fail("INERT input or a UI timer reached a UI the load had taken down");
	}
	printf("SU-REPEATS tried=%d moved=%d repeats=%d\n", g_repeatsTried ? 1 : 0, g_repeatsMoved ? 1 : 0,
	       static_cast<int>(session.numRepeatsTilLaunch));
	if (!g_repeatsTried) {
		g_report.fail("REPEATS the swap was never armed while the stack was empty, so nothing was tested");
	}
	else if (!g_repeatsMoved) {
		g_report.fail("REPEATS the select encoder did not change the armed swap's loop count");
	}
	printf("SU-POPUP tried=%d kept=%d\n", g_popupTried ? 1 : 0, g_popupKept ? 1 : 0);
	// The knobs went on adjusting the outgoing song while it played, before and across the swap; an action they
	// logged would revert into that song after the load freed it.
	const bool undoEmpty = actionLogger.firstAction[0] == nullptr && actionLogger.firstAction[1] == nullptr;
	printf("SU-KNOBUNDO undoEmpty=%d\n", undoEmpty ? 1 : 0);
	if (!undoEmpty) {
		g_report.fail("KNOBUNDO an action logged by a knob turn on the outgoing song survived the load");
	}
	if (g_popupTried && !g_popupKept) {
		g_report.fail("POPUP a knob turn during the load replaced its LOADING popup");
	}
	if (isUIOpen(&g_probe)) {
		g_report.fail("INERT the probe UI is still on the stack after the load");
	}
	g_stage = Stage::EditorSetup;
}

/// The song NEXT_SONG brought in has no clips; give it the built-in default synth clip a new song starts with. The
/// preset that would replace that synth is not asked for: its arrival would swap the clip's output mid-leg.
void stepEditorSetup() {
	if (currentSong->live.clips.session_clips.empty()) {
		(void)currentSong->ensureAtLeastOneSessionClip();
		currentSong->blankPresetPending = false;
	}
	Clip* clip = frontClip("RETIRED");
	if (clip == nullptr) {
		g_stage = Stage::Report;
		return;
	}
	// The swap the load arms waits for the clip's loop to come round, and swap_work plays the outgoing song across
	// that wait: playback starts here, so the wait is the loop less the load, wherever earlier legs left the clock.
	if (playbackHandler.isEitherClockActive()) {
		playbackHandler.endPlayback();
	}
	playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
	// Site 6's open: the clip view's SELECT on a synth clip, which resolves the sound root over the clip.
	if (!deluge::gui::ui::openMenu(clip, /*sourceIndex=*/0, /*performanceView=*/false,
	                               /*sessionOrArrangerRoot=*/false, /*sessionViewRoot=*/false,
	                               /*kitGlobalFx=*/false)
	    || getCurrentUI() != &shellHostUI
	    || deluge::ui::scenes::menu_scene().menu_context().model != &currentSong->project) {
		g_report.fail("RETIRED the menu could not be opened on the synth clip");
		g_stage = Stage::Report;
		return;
	}
	g_songBefore = currentSong;
	g_modelBefore = &currentSong->project;
	g_clipBefore = clip;
	g_modBefore = deluge::model::owner_of(*clip->output);
	g_stackWritesAtLegStart = deluge::playback::renderStackWrites();
	// swap_work: a note-on MIDI follow sent to the outgoing song's clip, whose note-off has not come yet.
	clipForLastNoteReceived[kPlantedNote] = clip;
	g_madeCurrentAtLegStart =
	    deluge::playback::interactionOwnedWrites(deluge::playback::InteractionOwned::InstrumentLoadNotified);
	(void)deluge::playback::outgoingAuditioningAfterLastSwap();
	g_loadSeen = false;
	currentSong->loadNextSong();
	startWait("RETIRED the NEXT_SONG load");
	g_stage = Stage::EditorRun;
}

/// Once the outgoing song has been swapped out it is on its way to being freed; nothing the empty stack reaches may
/// still point into it.
void stepEditorRun() {
	g_loadSeen = g_loadSeen || songLoader.loadInFlight();
	if (songLoader.loadInFlight() && stackEmpty()) {
		const bool swapped = currentSong != g_songBefore;
		(swapped ? g_postSwapSteps : g_preSwapSteps)++;
		// swap_work: while the load waits on the armed swap, an external keyboard plays the outgoing song's synth.
		if (!swapped && !g_externalAuditioned && songLoader.arm_state() == deluge::base::notify::ArmState::Armed) {
			g_externalAuditioned = auditionFromExternalMidi(g_clipBefore->output);
		}
		if (getCurrentUI() == &shellHostUI) {
			g_staleEditor++;
		}
		if (swapped && (KnobOwner{}.counter() == g_clipBefore || KnobOwner{}.owner() == g_modBefore)) {
			g_staleView++;
		}
		// swap_work: the first interaction-tier entry after an armed swap the render made. Each is one, as every
		// app-loop job is, so what it finds is what any MIDI handler or other job would.
		if (swapped && !g_swapWorkChecked) {
			g_swapWorkChecked = true;
			g_editorSwapClock = swapClockNow();
			g_staleFollowClips = staleFollowClips();
			g_armedAfterSwap =
			    songLoader.arm_engaged() && songLoader.arm_state() == deluge::base::notify::ArmState::NewSongPlaying;
			g_animationAfterSwap = g_workingRaised;
			g_loadPopupAfterSwap = loadingPopupUp();
			g_madeCurrentAfterSwap =
			    deluge::playback::interactionOwnedWrites(deluge::playback::InteractionOwned::InstrumentLoadNotified)
			    - g_madeCurrentAtLegStart;
			g_outgoingAuditioning = deluge::playback::outgoingAuditioningAfterLastSwap();
		}
	}
	if (!settled(loadOver())) {
		return;
	}
	// The load took every UI down; nothing may have put the menu back on the song it freed.
	g_guestOnOldSong = isUIOpen(&shellHostUI) && deluge::ui::scenes::menu_scene().menu_context().model == g_modelBefore;
	printf("SU-RETIRED loadSeen=%d preSwap=%d postSwap=%d staleEditor=%d staleView=%d guestOnOldSong=%d "
	       "renderWrites=%d steps=%d\n",
	       g_loadSeen ? 1 : 0, g_preSwapSteps, g_postSwapSteps, g_staleEditor, g_staleView, g_guestOnOldSong ? 1 : 0,
	       deluge::playback::renderStackWrites() - g_stackWritesAtLegStart, g_wait.ticks());
	if (g_preSwapSteps == 0 || g_postSwapSteps == 0) {
		g_report.fail("RETIRED no step saw the stack empty on both sides of the swap, so nothing was tested");
	}
	if (g_staleEditor != 0) {
		g_report.fail("RETIRED input would have reached the menu on the outgoing song while the stack was empty");
	}
	if (g_staleView != 0) {
		g_report.fail("RETIRED the view still pointed into the swapped-out song");
	}
	if (g_guestOnOldSong) {
		g_report.fail("RETIRED the menu was left open on the song the load freed");
	}
	const bool loadingMode = g_armedAfterSwap;
	printf("SU-SWAPWORK checked=%d staleFollowClips=%d loadingMode=%d animation=%d loadPopup=%d "
	       "madeCurrent=%d externalAudition=%d outgoingAuditioning=%d\n",
	       g_swapWorkChecked ? 1 : 0, g_staleFollowClips, loadingMode ? 1 : 0, g_animationAfterSwap ? 1 : 0,
	       g_loadPopupAfterSwap ? 1 : 0, g_madeCurrentAfterSwap, g_externalAuditioned ? 1 : 0, g_outgoingAuditioning);
	reportSwapClock("editor", g_editorSwapClock);
	if (!g_swapWorkChecked) {
		g_report.fail("SWAPWORK no step saw the load in flight after the swap, so nothing was tested");
	}
	else {
		if (g_staleFollowClips != 0) {
			g_report.fail("SWAPWORK MIDI follow still stored a swapped-out song's clip for a note-off");
		}
		if (!loadingMode) {
			g_report.fail("SWAPWORK the swap did not put the load in its new-song-playing mode");
		}
		if (!g_animationAfterSwap && !g_loadPopupAfterSwap) {
			g_report.fail("SWAPWORK the swap left neither the loading animation nor the load's own popup up");
		}
		if (g_madeCurrentAfterSwap <= 0) {
			g_report.fail("SWAPWORK the instrument load was not told a song was made current");
		}
		if (!g_externalAuditioned) {
			g_report.fail(
			    "SWAPWORK no external MIDI audition was started on the outgoing song, so that was not tested");
		}
		else if (g_outgoingAuditioning != 0) {
			g_report.fail("SWAPWORK the outgoing song was still auditioning after the swap's interaction side ran");
		}
	}
	g_stage = Stage::AuditionSetup;
}

/// An audition pad held on the clip view, on a playing song, when NEXT_SONG arrives.
void stepAuditionSetup() {
	if (currentSong->live.clips.session_clips.empty()) {
		(void)currentSong->ensureAtLeastOneSessionClip();
		currentSong->blankPresetPending = false;
	}
	Clip* clip = frontClip("AUDITION");
	if (clip == nullptr) {
		g_stage = Stage::Report;
		return;
	}
	if (!playbackHandler.isEitherClockActive()) {
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
	}
	g_auditioned = static_cast<Instrument*>(clip->output);
	(void)matrixDriver.padAction(kAuditionX, 0, 64);
	if (!deluge::gui::ui::note_edit::row_auditioned(0) || !g_auditioned->isAnyAuditioningHappening()) {
		g_report.fail("AUDITION the audition pad did not start an audition, so nothing was tested");
		(void)matrixDriver.padAction(kAuditionX, 0, 0);
		g_stage = Stage::Report;
		return;
	}
	g_songBefore = currentSong;
	g_loadSeen = false;
	// dropped_swap: the render's swap finds the request queue full.
	g_overflowsAtLegStart = deluge::playback::renderRequestOverflows();
	deluge::playback::floodRenderRequestsAtNextSwap();
	(void)deluge::playback::outgoingAuditioningAfterLastSwap();
	currentSong->loadNextSong();
	startWait("AUDITION the NEXT_SONG load");
	g_stage = Stage::AuditionRun;
}

void stepAuditionRun() {
	g_loadSeen = g_loadSeen || songLoader.loadInFlight();
	if (!g_auditionChecked && songLoader.loadInFlight() && stackEmpty() && currentSong == g_songBefore) {
		g_auditionChecked = true;
		g_padStillPressed = deluge::gui::ui::note_edit::row_auditioned(0) || matrixDriver.isPadPressed(kAuditionX, 0);
		g_stillAuditioning = g_auditioned->isAnyAuditioningHappening();
	}
	if (songLoader.loadInFlight() && stackEmpty()) {
		if (currentSong == g_songBefore) {
			if (g_auditionChecked && !g_dropAuditioned
			    && songLoader.arm_state() == deluge::base::notify::ArmState::Armed) {
				g_dropAuditioned = auditionFromExternalMidi(g_auditioned);
				// flooded_swap: armed, the load has set whether the swap keeps the tempo; this one keeps it, and
				// tempo automation moves it after the arm, so the incoming song's own does not match it and only
				// the swap's own slot can carry the tempo its record must take
				playbackHandler.songSwapShouldPreserveTempo = true;
				{
					AudioExcludedSection section;
					playbackHandler.play_automated_tempo(playbackHandler.clock().samples_per_timer_tick_big * 2 / 3);
				}
			}
		}
		else if (g_dropOutgoingAuditioning < 0) {
			g_dropOutgoingAuditioning = deluge::playback::outgoingAuditioningAfterLastSwap();
			g_floodedSwapClock = swapClockNow();
		}
	}
	if (!settled(loadOver())) {
		return;
	}
	// The finger lifts once the new song's UI is up.
	(void)matrixDriver.padAction(kAuditionX, 0, 0);
	printf("SU-AUDITION checked=%d padStillPressed=%d stillAuditioning=%d steps=%d\n", g_auditionChecked ? 1 : 0,
	       g_padStillPressed ? 1 : 0, g_stillAuditioning ? 1 : 0, g_wait.ticks());
	if (!g_auditionChecked) {
		g_report.fail("AUDITION no step saw the stack empty before the swap, so nothing was tested");
	}
	if (g_padStillPressed || g_stillAuditioning) {
		g_report.fail(
		    "AUDITION an audition held when the load took the UIs down was still sounding or pressed after it");
	}
	const int32_t overflows = deluge::playback::renderRequestOverflows() - g_overflowsAtLegStart;
	printf("SU-SWAPDROP overflows=%d externalAudition=%d outgoingAuditioning=%d loadEnded=1\n", overflows,
	       g_dropAuditioned ? 1 : 0, g_dropOutgoingAuditioning);
	if (overflows == 0 || !g_dropAuditioned) {
		g_report.fail(
		    "SWAPDROP the swap did not overflow the queue with an external audition on, so nothing was tested");
	}
	else if (g_dropOutgoingAuditioning != 0) {
		g_report.fail("SWAPDROP a swap whose place the full queue lost did not stop the outgoing song's auditioning");
	}
	reportSwapClock("flooded", g_floodedSwapClock);
	g_stage = Stage::NoteSetup;
}

/// A note on the clip, then a tap on it that NEXT_SONG arrives in the middle of: the load's release of that pad is a
/// short tap on an existing note, which deletes it and records an undo action against the outgoing song.
void stepNoteSetup() {
	if (currentSong->live.clips.session_clips.empty()) {
		(void)currentSong->ensureAtLeastOneSessionClip();
		currentSong->blankPresetPending = false;
	}
	if (frontClip("UNDO") == nullptr) {
		g_stage = Stage::Report;
		return;
	}
	if (!playbackHandler.isEitherClockActive()) {
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
	}
	(void)matrixDriver.padAction(kNoteX, kNoteY, 64);
	(void)matrixDriver.padAction(kNoteX, kNoteY, 0);
	(void)matrixDriver.padAction(kNoteX, kNoteY, 64);
	g_noteTapped = matrixDriver.isPadPressed(kNoteX, kNoteY);
	g_songBefore = currentSong;
	g_loadSeen = false;
	currentSong->loadNextSong();
	startWait("UNDO the NEXT_SONG load");
	g_stage = Stage::NoteRun;
}

void stepNoteRun() {
	g_loadSeen = g_loadSeen || songLoader.loadInFlight();
	if (!settled(loadOver())) {
		return;
	}
	(void)matrixDriver.padAction(kNoteX, kNoteY, 0);
	const bool undoEmpty = actionLogger.firstAction[0] == nullptr && actionLogger.firstAction[1] == nullptr;
	printf("SU-UNDO loadSeen=%d noteTapped=%d undoEmpty=%d steps=%d\n", g_loadSeen ? 1 : 0, g_noteTapped ? 1 : 0,
	       undoEmpty ? 1 : 0, g_wait.ticks());
	if (!g_noteTapped) {
		g_report.fail("UNDO no note pad was held when NEXT_SONG arrived, so nothing was tested");
	}
	else if (!undoEmpty) {
		g_report.fail("UNDO an undo action recorded against the outgoing song survived the load");
	}
	// hold_load_to_launch: the load browser's LOAD, on the song now current.
	g_stage = Stage::HoldStart;
}

/// LOAD pressed in the browser starts the load, and held, keeps the swap waiting for its release: the load begins
/// here, and LOAD's release is delivered only once the load waits on it.
void stepHoldStart() {
	g_songBefore = currentSong;
	g_loadSeen = false;
	// The press the browser takes: `Buttons::buttonAction` records LOAD held before the browser's LOAD begins the load.
	const auto load = deluge::hid::button::toXY(deluge::hid::button::LOAD);
	Buttons::buttonStates[load.x][load.y] = true;
	songLoader.beginLoad(currentSong->getSongFullPath());
	startWait("HOLD the load held on LOAD, ending once LOAD is released");
	g_stage = Stage::HoldRelease;
}

void stepHoldRelease() {
	g_loadSeen = g_loadSeen || songLoader.loadInFlight();
	if (!g_unarmedSeen && songLoader.arm_state() == deluge::base::notify::ArmState::Unarmed) {
		g_unarmedSeen = true;
		(void)Buttons::buttonAction(deluge::hid::button::LOAD, false);
	}
	if (!settled(loadOver())) {
		if (g_wait.expired()) {
			printf("SU-HOLD loadSeen=%d unarmedSeen=%d mode=%u steps=%d\n", g_loadSeen ? 1 : 0, g_unarmedSeen ? 1 : 0,
			       currentUIMode, g_wait.ticks());
			if (Buttons::isButtonPressed(deluge::hid::button::LOAD)) {
				(void)Buttons::buttonAction(deluge::hid::button::LOAD, false);
			}
		}
		return;
	}
	printf("SU-HOLD loadSeen=%d unarmedSeen=%d steps=%d\n", g_loadSeen ? 1 : 0, g_unarmedSeen ? 1 : 0, g_wait.ticks());
	if (!g_loadSeen || !g_unarmedSeen) {
		g_report.fail("HOLD the load never waited on the held LOAD button, so nothing was tested");
	}
	// failed_load: whichever song NEXT_SONG moves on to cannot be read.
	writeSong(kSongA, kUnreadableSongText);
	writeSong(kSongB, kUnreadableSongText);
	if (!playbackHandler.isEitherClockActive()) {
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
	}
	g_songBefore = currentSong;
	g_loadSeen = false;
	currentSong->loadNextSong();
	g_loadSeen = songLoader.loadInFlight();
	printf("SU-FAILED-START inFlight=%d stackEmpty=%d playing=%d\n", g_loadSeen ? 1 : 0, stackEmpty() ? 1 : 0,
	       playbackHandler.isEitherClockActive() ? 1 : 0);
	startWait("FAILED the load of an unreadable song");
	g_stage = Stage::FailedRun;
}

/// The load fails once it has taken every UI down; the song that survives it must be put back in front of the user.
void stepFailedRun() {
	g_loadSeen = g_loadSeen || songLoader.loadInFlight();
	if (!settled(!songLoader.loadInFlight())) {
		return;
	}
	const bool survived = currentSong == g_songBefore;
	const bool restored = !stackEmpty() && getCurrentUI() == getRootUI();
	printf("SU-FAILED loadSeen=%d survived=%d restored=%d steps=%d\n", g_loadSeen ? 1 : 0, survived ? 1 : 0,
	       restored ? 1 : 0, g_wait.ticks());
	if (!g_loadSeen || !survived) {
		g_report.fail("FAILED the unreadable song did not fail to load with the old song kept, so nothing was tested");
	}
	else if (!restored) {
		g_report.fail("FAILED after a failed load the surviving song has no UI to take input");
	}
	g_stage = Stage::ArrangeSetup;
}

/// The session view's own gesture for recording into the arranger -- RECORD held, SESSION pressed, the clock
/// stopped -- with a new audio clip launched. The knobs are put on the clip, and a knob turn then writes the
/// arrangement-only clip the arranger records it into, which the knobs then resolve to.
void stepArrangeSetup() {
	using namespace deluge::hid;
	if (playbackHandler.isEitherClockActive()) {
		playbackHandler.endPlayback();
	}
	if (currentSong->live.clips.session_clips.empty()) {
		(void)currentSong->ensureAtLeastOneSessionClip();
		currentSong->blankPresetPending = false;
	}
	changeRootUI(&sessionView);
	// A row past the last clip: the new clip goes on the end.
	Clip* clip = scenario_session::new_audio_clip(1000);
	if (clip == nullptr || getCurrentUI() != &sessionView) {
		g_report.fail("ARRANGE no audio clip in front of the session view, so nothing was tested");
		g_stage = Stage::Report;
		return;
	}
	clip->activeIfNoSolo = true;
	// Each press reaches the session view's scene at its tick, which the device runs between them.
	(void)Buttons::buttonAction(button::RECORD, true);
	(void)sessionView.timerCallback();
	(void)Buttons::buttonAction(button::SESSION_VIEW, true);
	(void)sessionView.timerCallback();
	(void)Buttons::buttonAction(button::SESSION_VIEW, false);
	(void)sessionView.timerCallback();
	(void)Buttons::buttonAction(button::RECORD, false);
	(void)sessionView.timerCallback();
	if (playbackHandler.recording != RecordingMode::ARRANGEMENT || !playbackHandler.isEitherClockActive()) {
		g_report.fail("ARRANGE RECORD and SESSION did not start recording into the arranger, so nothing was tested");
		g_stage = Stage::Report;
		return;
	}
	deluge::gui::shell_host::focus_knobs_on(clip);
	encoders::modEncoderAt(0).applyEdges(1);
	(void)encoders::interpretEncoders();
	Clip* into = static_cast<Clip*>(KnobOwner{}.counter());
	if (into == nullptr || into == clip || into->beingRecordedFromClip != clip) {
		g_report.fail("ARRANGE the knob turn did not move the knobs on to the clip the arranger records into");
		g_stage = Stage::Report;
		return;
	}
	g_recordedFrom = clip;
	g_recordingInto = into;
	g_stackWritesAtLegStart = deluge::playback::renderStackWrites();
	startWait("ARRANGE the recording moving on to a new clip");
	g_stage = Stage::ArrangeRun;
}

/// At the clip's loop end the render clones the clip it records from into a new arrangement-only clip and records on
/// into that. Once the interaction tier has run, the knobs must be on the new clip, with its params.
void stepArrangeRun() {
	Clip* active = g_recordedFrom->output->getActiveClip();
	if (!settled(active != g_recordingInto && active != nullptr && active->beingRecordedFromClip == g_recordedFrom)) {
		return;
	}
	g_movedTo = active;
	const KnobOwner knobs{};
	const bool followed = knobs.counter() == g_movedTo;
	const bool params = knobs.params() == &g_movedTo->paramManager;
	const bool output = knobs.owner() == deluge::model::owner_of(*g_movedTo->output);
	printf("SU-ARRANGE moved=1 followed=%d params=%d output=%d renderWrites=%d steps=%d\n", followed ? 1 : 0,
	       params ? 1 : 0, output ? 1 : 0, deluge::playback::renderStackWrites() - g_stackWritesAtLegStart,
	       g_wait.ticks());
	if (!followed || !params || !output) {
		g_report.fail("ARRANGE the knobs did not follow the recording on to the new clip");
	}
	playbackHandler.endPlayback();
	g_stage = Stage::Report;
}

void report() {
	if (playbackHandler.isEitherClockActive()) {
		playbackHandler.endPlayback();
	}
	const int32_t renderWrites = deluge::playback::renderStackWrites();
	deluge::playback::watchRenderStackWrites(false);
	deluge::base::notify::set_notice_observer(nullptr);
	printf("SU-STACK renderWrites=%d\n", renderWrites);
	if (renderWrites != 0) {
		g_report.fail("STACK a render block changed the gold knobs' render-visible words, which only the interaction "
		              "tier writes");
	}
	using deluge::playback::InteractionOwned;
	using deluge::playback::renderInteractionWrites;
	const int32_t followWrites = renderInteractionWrites(InteractionOwned::MidiFollowStoredClips);
	const int32_t animationWrites = renderInteractionWrites(InteractionOwned::LoadingAnimation);
	const int32_t loadWrites = renderInteractionWrites(InteractionOwned::InstrumentLoadNotified);
	const int32_t armWrites = renderInteractionWrites(InteractionOwned::SongArm);
	const int32_t flagWrites = renderInteractionWrites(InteractionOwned::LoadSongFlag);
	const int32_t auditionWrites = renderInteractionWrites(InteractionOwned::Auditioning);
	const int32_t settingsWrites = renderInteractionWrites(InteractionOwned::SongSettingsRecord);
	const int32_t matchWrites = renderInteractionWrites(InteractionOwned::ClockMatch);
	deluge::playback::watchRenderInteractionWrites(false);
	printf("SU-SWAP renderWrites midiFollow=%d animation=%d instrumentLoad=%d songArm=%d loadFlag=%d audition=%d "
	       "songSettings=%d clockMatch=%d\n",
	       followWrites, animationWrites, loadWrites, armWrites, flagWrites, auditionWrites, settingsWrites,
	       matchWrites);
	if (followWrites + animationWrites + loadWrites + armWrites + flagWrites + auditionWrites + settingsWrites
	        + matchWrites
	    != 0) {
		g_report.fail("SWAP the render wrote state only the interaction tier writes");
	}
	if (!g_scriptPath.empty()) {
		std::remove(g_scriptPath.c_str());
	}
	g_report.printResult();
	g_stage = Stage::Done;
}

} // namespace

extern "C" {

void deluge_scenario_stale_ui_begin(void) {
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Loading;
	g_stepDone = false;
	g_report.reset();
	g_wait = Wait{g_report, "SETUP the blank song's preset load", kMaxLoadSteps};
	// Every render block of the run, both armed swaps and the arranger recording among them.
	deluge::playback::watchRenderStackWrites(true);
	deluge::playback::watchRenderInteractionWrites(true);
	g_loadingPopup = 0;
	g_workingRaised = false;
	deluge::base::notify::set_notice_observer(&watchLoadNotices);
}

bool deluge_scenario_stale_ui_complete(void) {
	return g_stage == Stage::Done;
}

void deluge_scenario_stale_ui_dispatch_step(void) {
	g_stepDone = false;
	switch (g_stage) {
	case Stage::Loading:
		stepLoading();
		break;
	case Stage::Listing:
		stepListing();
		break;
	case Stage::InertRun:
		stepInertRun();
		break;
	case Stage::EditorSetup:
		stepEditorSetup();
		break;
	case Stage::EditorRun:
		stepEditorRun();
		break;
	case Stage::AuditionSetup:
		stepAuditionSetup();
		break;
	case Stage::AuditionRun:
		stepAuditionRun();
		break;
	case Stage::NoteSetup:
		stepNoteSetup();
		break;
	case Stage::NoteRun:
		stepNoteRun();
		break;
	case Stage::HoldStart:
		stepHoldStart();
		break;
	case Stage::HoldRelease:
		stepHoldRelease();
		break;
	case Stage::FailedRun:
		stepFailedRun();
		break;
	case Stage::ArrangeSetup:
		stepArrangeSetup();
		break;
	case Stage::ArrangeRun:
		stepArrangeRun();
		break;
	case Stage::Report:
		report();
		break;
	case Stage::Done:
		break;
	}
	g_stepDone = true;
}

bool deluge_scenario_stale_ui_step_done(void) {
	return g_stepDone;
}

int32_t deluge_scenario_stale_ui_failures(void) {
	return g_report.failures();
}

} // extern "C"
