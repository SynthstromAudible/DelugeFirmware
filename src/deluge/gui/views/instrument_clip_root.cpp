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
/// @brief See `instrument_clip_root.h`.

#include "gui/views/instrument_clip_root.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_root_view.h"
#include "hid/button.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "base/notify/dirty_set.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/drum_creator.h"
#include "gui/ui/shell_host/drum_selection.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/note_clipboard.h"
#include "gui/ui/shell_host/song_clip_timeline.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "gui/views/clip_transition_running.h"
#include "gui/views/clip_view_transitions.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/midi_transpose.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/drum/non_audio_drum.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/row_stack.h"
#include "model/session/output_swaps.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "storage/load/randomize_drums.h"
#include "storage/preset_acquisition.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/widgets/core/input.h"
#include "util/notify.h"

#include "processing/stem_export/stem_export.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "ui/scenes/bind/ports/ports.h"
import std.compat;

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace {

using deluge::ui::scenes::instrument_clip::instrument_clip_scene;
using deluge::ui::scenes::instrument_clip::InstrumentClipScene;

/// The drum creator's browser previews nothing: SHIFT was held as its pad was pressed.
bool g_quiet_browser = false;
/// The clip screen's minder.
PLACE_SDRAM_BSS InstrumentClipMinder g_minder;

/// @brief The root view hosting the clip, as its own type.
InstrumentClipRootView& root() {
	return instrumentClipView;
}

using deluge::ui::scenes::timeline::TimelineState;

/// @brief The song's clip navigation set to @p timeline's scroll and zoom, the clip root showing it told: it slides
///        there.
/// @return True.
bool follow_navigation(const TimelineState& timeline) {
	currentSong->persistentView.xScroll[NAVIGATION_CLIP] = timeline.x_scroll;
	currentSong->persistentView.xZoom[NAVIGATION_CLIP] = timeline.x_zoom;
	if (instrumentClipIs(getRootUI())) {
		root().navigationRestored();
	}
	else if (automation_is(getRootUI())) {
		automation_navigation_restored();
	}
	deluge::base::notify::raise(deluge::base::notify::Dirty::ClipNavigation);
	return true;
}

/// @brief The scene's rows and sidebar drawn again on its shell's next tick: their colours are read at the draw.
void redraw_scene() {
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
	deluge::gui::ui::ShellRuntime::armTickSoon();
}

} // namespace

/// @brief While the fade at an explode's end runs, the clip's pads and sidebar into the transition store's fade-to
///        rows, as the clip view draws them as it opens: what the fade ends on. The shell's fade needs none: it
///        fades toward the live pads.
static void pads_into_fade_store(const InstrumentClip& clip) {
	if (currentUIMode != UI_MODE_ANIMATION_FADE || deluge::gui::clip_transition_running()) {
		return;
	}
	static const deluge::ui::scenes::bind::Ports ports = deluge::gui::shell_host::host_ports();
	const InstrumentClipScene::TransitionImage drawn = instrument_clip_scene().transition_image_on(
	    ports, currentSong->project, {.clip_id = clip.id()}, true, false, true);
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		Color* const row = PadLEDs::imageStore[kDisplayHeight + y];
		uint8_t* const occupancy = PadLEDs::occupancyMaskStore[kDisplayHeight + y];
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			row[x] = drawn[y + 1][x];
		}
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			occupancy[x] = row[x] != Color{} ? 64 : 0;
		}
		PadLEDs::refreshSidebarOccupancy(row, occupancy);
	}
}

void InstrumentClipRootHooks::opening() {
	// Renders only while the host drives the render itself (boot, and a host with no audio tier): the view's open is
	// where the engine takes its turn, as `main`'s `openedInBackground` takes it.
	AudioEngine::runRoutine();
	InstrumentClip* const clip = getCurrentInstrumentClip();
	if (clip == nullptr) {
		return;
	}
	clip->onKeyboardScreen = false;
	clip->onAutomationClipView = false;
	pads_into_fade_store(*clip);
}

void InstrumentClipRootHooks::focus_regained() {
	deluge::storage::load::randomizeDrums.cancelWalk();
	deluge::gui::ui::note_edit::set_silent(false);
	// The scene draws its tick squares into its own frame: those another view sent to the pad driver go.
	PadLEDs::clearTickSquares(false);
	deluge::gui::shell_host::focus_knobs_on(getCurrentInstrumentClip());
	// A running stem export held the UI mode in `main`, which this exit waits out.
	if (!stemExport.running()) {
		MIDITranspose::exitScaleModeForMIDITransposeClips();
	}
	indicator_leds::setLedState(IndicatorLED::TRIPLETS, currentSong->persistentView.tripletsOn);
	indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
	// The clip's own LEDs, as `main`'s `focusRegained` ends: there are none to show while no clip is current.
	if (getCurrentInstrumentClip() != nullptr) {
		g_minder.InstrumentClipMinder::setLedStates();
	}
}

bool InstrumentClipRootHooks::pad_taken(int32_t /*x*/, int32_t /*y*/, int32_t /*velocity*/) {
	return deluge::gui::ui::loading_gate_held()
	       && (getCurrentUI() == &instrumentClipRootView() || deluge::storage::load::randomizeDrums.inFlight());
}

void InstrumentClipRootHooks::playback_changed() {
	deluge::gui::shell_host::auditions().reassess_all(deluge::gui::shell_host::current_audition_clip());
}

bool InstrumentClipRootHooks::affect_entire() {
	const InstrumentClip* const clip = getCurrentInstrumentClip();
	return clip != nullptr && clip->affectEntire;
}

void InstrumentClipRootHooks::graphics_routine() {
	deluge::storage::load::randomizeDrums.routine();
}

ActionResult InstrumentClipRootHooks::tempo_encoder(int8_t offset, bool encoder_pressed, bool shift_pressed) {
	(void)encoder_pressed;
	(void)shift_pressed;
	if (!instrument_clip_scene().takes_tempo_turn()) {
		return ActionResult::NOT_DEALT_WITH;
	}
	deluge::gui::ui::shellRuntime().feedDetents(deluge::ui::widgets::core::EncoderRole::Tempo, offset);
	deluge::gui::ui::ShellRuntime::armTickSoon();
	return ActionResult::DEALT_WITH;
}

bool InstrumentClipRootHooks::button_taken(deluge::hid::Button b, bool on) {
	if (on && b == deluge::hid::button::RECORD) {
		// RECORD over an auditioned kit row or a new one opens the drum recorder, and `Buttons::buttonAction`'s tail
		// never sees the press; with the recorder or a take already going, or a count-in, the press is the tail's.
		const bool over_row = isUIModeActive(UI_MODE_AUDITIONING) || isUIModeActive(UI_MODE_ADDING_DRUM_NOTEROW);
		const InstrumentClip* const clip = getCurrentInstrumentClip();
		return over_row && clip != nullptr && clip->output->type == OutputType::KIT
		       && AudioEngine::foregroundRecordingSource() == AudioInputChannel::NONE
		       && playbackHandler.recording == RecordingMode::OFF
		       && (!playbackHandler.isEitherClockActive() || !playbackHandler.ticksLeftInCountIn);
	}
	return on && b == deluge::hid::button::TEMPO_ENC && instrument_clip_scene().takes_tempo_press();
}

bool InstrumentClipRootHooks::mod_encoder_claimed(int32_t which, int32_t offset) {
	InstrumentClip* const clip = getCurrentInstrumentClip();
	if (clip == nullptr || clip->output->type != OutputType::KIT || !isUIModeActive(UI_MODE_AUDITIONING)) {
		return false;
	}
	auto& kit = static_cast<Kit&>(*clip->output);
	Drum* const selected = kit.selected_drum();
	Clip* const active = kit.getActiveClip();
	if (selected == nullptr || selected->type == DrumType::SOUND || active == nullptr) {
		return false;
	}
	if (deluge::bridge::turn_drum_knob(*currentSong, kit, *static_cast<NonAudioDrum*>(selected), which, offset)) {
		deluge::gui::shell_host::show_drum_name(selected);
	}
	return false;
}

void InstrumentClipRootHooks::mod_encoder_turned() {
	instrument_clip_scene().gold_knob_turned();
}

bool InstrumentClipRootHooks::mod_encoder_pushed(uint8_t which, bool on) {
	if (!on || !Buttons::isButtonPressed(deluge::hid::button::LEARN)) {
		return false;
	}
	if (Buttons::isShiftButtonPressed()) {
		(void)deluge::gui::shell_host::paste_knob_automation(which);
	}
	else {
		(void)deluge::gui::shell_host::copy_knob_automation(which);
	}
	return true;
}

// The root view's constraint is vacuous where the scene is only declared; the scene is complete here.
static_assert(deluge::gui::ui::RootSceneMembers<InstrumentClipScene>);

PLACE_SDRAM_BSS InstrumentClipRootView instrumentClipView{
    &instrument_clip_scene, deluge::ui::scenes::instrument_clip::kInstrumentClipSceneKind,
    deluge::gui::ui::RootViewTraits{.type = UIType::INSTRUMENT_CLIP,
	                                .knobs = UIModControllableContext::CLIP,
	                                .clip_minder = true,
	                                .triplets = true,
	                                .blank_while_leaving = true}};

RootUI& instrumentClipRootView() {
	return instrumentClipView;
}

bool instrumentClipIs(const UI* ui) {
	return ui != nullptr && ui == &instrumentClipRootView();
}

void instrumentClipOpenNow() {
	changeRootUI(&instrumentClipRootView());
}

void instrumentClipSwapInBackground() {
	swapOutRootUILowLevel(&instrumentClipView);
	root().openedInBackground();
}

void instrumentClipNavigationRestored() {
	root().navigationRestored();
}

bool instrumentClipFollowCurrentClip() {
	return root().followCurrentClip();
}

InstrumentClip* instrumentClipCompleteNewInstrument(InstrumentClip* asked, OutputType newOutputType, bool is_dx,
                                                    const deluge::storage::AcquireResult& acquired) {
	// A kit on either side swaps the clip for a copy in its place: the drum creator opens on the copy
	InstrumentClip* const clip = g_minder.createNewInstrument(asked, newOutputType, is_dx, acquired);
	if (clip == nullptr) {
		return nullptr;
	}
	redraw_scene();
	if (newOutputType == OutputType::KIT && clip->getNumNoteRows() > 0) {
		if (const std::optional<deluge::project::NoteRowAddress> row =
		        deluge::bridge::address_of(*clip, clip->noteRows[0])) {
			if (const Error error = deluge::gui::shell_host::enter_drum_creator(*row, false);
			    error != Error::NONE && error != Error::NO_ERROR_BUT_GET_OUT) {
				deluge::base::notify::notice(error);
			}
		}
	}
	return clip;
}

bool instrumentClipCompleteChangeOutputType(OutputType newOutputType, InstrumentClip* clip, bool doBlink,
                                            const deluge::storage::AcquireResult* acquired) {
	const bool success =
	    deluge::model::output_swaps::complete_change_output_type(newOutputType, *clip, doBlink, acquired);
	if (success) {
		g_minder.InstrumentClipMinder::setLedStates();
		redraw_scene();
	}
	return success;
}

void instrumentClipCancelAllAuditioning() {
	if (!isUIModeActive(UI_MODE_AUDITIONING)) {
		return;
	}
	deluge::gui::ui::note_edit::end_auditions();
	// Every row now let go, each still sounding is silenced
	deluge::gui::shell_host::auditions().reassess_all(deluge::gui::shell_host::current_audition_clip());
	exitUIMode(UI_MODE_AUDITIONING);
	redraw_scene();
}

void instrumentClipOnScaleChanged() {
	redraw_scene();
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_CHANGE_SCALE);
}

bool instrumentClipFileBrowserShouldNotPreview() {
	return g_quiet_browser;
}

void instrumentClipSetFileBrowserShouldNotPreview(bool quiet) {
	g_quiet_browser = quiet;
}

void instrumentClipPatternPreview() {
	if (playbackHandler.playbackState == 0) {
		playbackHandler.setupPlaybackUsingInternalClock(0, false, true, false);
	}
	else {
		playbackHandler.endPlayback();
	}
}

bool instrumentClipScrollRightToEnd(int32_t length) {
	TimelineState timeline = deluge::gui::shell_host::song_clip_timeline();
	return timeline.scroll_right_to_end_of_length_if_necessary(length) && follow_navigation(timeline);
}

bool instrumentClipScrollLeftIfPastEnd(int32_t length) {
	TimelineState timeline = deluge::gui::shell_host::song_clip_timeline();
	return timeline.scroll_left_if_too_far_right(length) && follow_navigation(timeline);
}

bool instrumentClipZoomToMax(bool in_only) {
	TimelineState timeline = deluge::gui::shell_host::song_clip_timeline();
	return timeline.zoom_to_max(getCurrentClip()->getMaxZoom(), in_only) && follow_navigation(timeline);
}

void instrumentClipDisplayZoomLevel() {
	deluge::ui::scenes::timeline::show_zoom_level(currentSong->persistentView.xZoom[NAVIGATION_CLIP],
	                                              currentSong->getInputTickMagnitude());
}

ActionResult instrumentClipNoteEditorButton(deluge::hid::Button b, bool on) {
	return root().routeButtonToScene(b, on) ? ActionResult::DEALT_WITH : ActionResult::NOT_DEALT_WITH;
}

ActionResult instrumentClipNoteRowEditorButton(deluge::hid::Button b, bool on) {
	return root().routeButtonToScene(b, on) ? ActionResult::DEALT_WITH : ActionResult::NOT_DEALT_WITH;
}

ActionResult instrumentClipNoteEditorHorizontal(int32_t offset) {
	(void)root().routeTurnToScene(deluge::ui::widgets::core::EncoderRole::Horizontal, offset);
	return ActionResult::DEALT_WITH;
}

ActionResult instrumentClipNoteRowEditorHorizontal(int32_t offset) {
	(void)root().routeTurnToScene(deluge::ui::widgets::core::EncoderRole::Horizontal, offset);
	return ActionResult::DEALT_WITH;
}

ActionResult instrumentClipNoteEditorVertical(int32_t offset) {
	(void)root().routeTurnToScene(deluge::ui::widgets::core::EncoderRole::Vertical, offset);
	return ActionResult::DEALT_WITH;
}

ActionResult instrumentClipNoteRowEditorVertical(int32_t offset) {
	(void)root().routeTurnToScene(deluge::ui::widgets::core::EncoderRole::Vertical, offset);
	return ActionResult::DEALT_WITH;
}

void instrumentClipNoteEditorPad(int32_t x, int32_t y, int32_t velocity) {
	(void)root().routePadToScene(x, y, velocity);
}

bool instrumentClipNoteRowEditorPad(int32_t x, int32_t y, int32_t velocity) {
	(void)root().routePadToScene(x, y, velocity);
	return true;
}

void instrumentClipAuditionPad(int32_t y, int32_t velocity) {
	(void)root().routePadToScene(kDisplayWidth + 1, y, velocity);
}

void instrumentClipVertical(int32_t offset) {
	(void)root().routeTurnToScene(deluge::ui::widgets::core::EncoderRole::Vertical, offset);
}

void instrumentClipExitNoteEditor() {
	instrument_clip_scene().note_editor_closed();
	redraw_scene();
}

void instrumentClipExitNoteRowEditor() {
	instrument_clip_scene().note_row_editor_closed();
	redraw_scene();
}

bool instrumentClipOpenNoteRowEditor(bool play_direction) {
	InstrumentClipScene& scene = instrument_clip_scene();
	const std::optional<deluge::project::ClipAddress> clip = scene.clip();
	const bool opened = clip && scene.open_note_row_editor(*clip, play_direction);
	redraw_scene();
	return opened;
}

bool instrumentClipRenderSidebar(uint32_t whichRows, Color image[][kDisplayWidth + kSideBarWidth],
                                 uint8_t occupancy[][kDisplayWidth + kSideBarWidth]) {
	// The current clip's, as `main`'s view draws it: the scene may be open on another, or on none under the keyboard
	const InstrumentClip* clip = getCurrentInstrumentClip();
	if (clip == nullptr || image == nullptr) {
		return false;
	}
	static const deluge::ui::scenes::bind::Ports ports = deluge::gui::shell_host::host_ports();
	const InstrumentClipScene::TransitionImage drawn =
	    instrument_clip_scene().transition_image_on(ports, currentSong->project, {.clip_id = clip->id()}, true, false);
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		if ((whichRows & (1u << y)) == 0) {
			continue;
		}
		for (int32_t x = kDisplayWidth; x < kDisplayWidth + kSideBarWidth; ++x) {
			image[y][x] = drawn[y + 1][x];
			if (occupancy != nullptr) {
				occupancy[y][x] = image[y][x] != Color{} ? 64 : 0;
			}
		}
	}
	return true;
}

void instrumentClipTransitionImage(const InstrumentClip& clip, TransitionParts parts) {
	static const deluge::ui::scenes::bind::Ports ports = deluge::gui::shell_host::host_ports();
	const InstrumentClipScene::TransitionImage drawn = instrument_clip_scene().transition_image_on(
	    ports, currentSong->project, {.clip_id = clip.id()}, parts.sidebar, parts.off_screen);
	// A lit pad is occupied, as the clip view's drawing marks it for the animations
	const auto put = [&](int32_t row, int32_t x) {
		PadLEDs::imageStore[row][x] = drawn[row][x];
		PadLEDs::occupancyMaskStore[row][x] = drawn[row][x] != Color{} ? 64 : 0;
	};
	for (int32_t row = 0; row < kDisplayHeight + 2; ++row) {
		const bool edge = row == 0 || row == kDisplayHeight + 1;
		if (edge ? !parts.off_screen : !parts.pads && !parts.sidebar) {
			continue;
		}
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			const bool sidebar = x >= kDisplayWidth;
			if (edge || (sidebar ? parts.sidebar : parts.pads)) {
				put(row, x);
			}
		}
	}
}

void instrumentClipMinderSetLedStates(ClipMinder& minder) {
	static_cast<InstrumentClipMinder&>(minder).setLedStates();
}

InstrumentClipMinder& instrumentClipMinder() {
	return g_minder;
}
