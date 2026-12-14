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
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "base/notify/dirty_set.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/row_colours.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/randomize_drums.h"
#include "gui/views/view.h"
#include "hid/led/pad_leds.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/midi_transpose.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "storage/preset_acquisition.h"

#include <optional>

namespace {

using deluge::ui::scenes::instrument_clip::instrument_clip_scene;
using deluge::ui::scenes::instrument_clip::InstrumentClipScene;

/// The scene's root view hosting the instrument clip; null while legacy's `InstrumentClipView` does.
InstrumentClipRootView* g_host = nullptr;
/// The drum creator's browser previews nothing: SHIFT was held as its pad was pressed.
bool g_quiet_browser = false;
/// The clip screen's minder while the scene hosts the view (legacy's view is its own).
PLACE_SDRAM_BSS InstrumentClipMinder g_minder;

[[nodiscard]] bool hosted() {
	return g_host != nullptr;
}

/// @brief The scene's rows and sidebar drawn again on its shell's next tick: their colours are read at the draw.
void redraw_scene() {
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
	deluge::gui::ui::ShellRuntime::armTickSoon();
}

} // namespace

void InstrumentClipRootHooks::opening() {
	InstrumentClip* const clip = getCurrentInstrumentClip();
	if (clip == nullptr) {
		return;
	}
	clip->onKeyboardScreen = false;
	clip->onAutomationClipView = false;
}

void InstrumentClipRootHooks::focus_regained() {
	deluge::gui::randomizeDrums.cancelWalk();
	deluge::gui::ui::note_edit::set_silent(false);
	view.focusRegained();
	view.setActiveModControllableTimelineCounter(getCurrentInstrumentClip());
	MIDITranspose::exitScaleModeForMIDITransposeClips();
}

void InstrumentClipRootHooks::graphics_routine() {
	deluge::gui::randomizeDrums.routine();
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
	return on && b == deluge::hid::button::TEMPO_ENC && instrument_clip_scene().takes_tempo_press();
}

void InstrumentClipRootHooks::mod_encoder_turned() {
	instrument_clip_scene().gold_knob_turned();
}

// The root view's constraint is vacuous where the scene is only declared; the scene is complete here.
static_assert(deluge::gui::ui::RootSceneMembers<InstrumentClipScene>);

InstrumentClipRootView& instrumentClipRootForTest() {
	static InstrumentClipRootView root{&instrument_clip_scene,
	                                   deluge::ui::scenes::instrument_clip::kInstrumentClipSceneKind,
	                                   deluge::gui::ui::RootViewTraits{.type = UIType::INSTRUMENT_CLIP,
	                                                                   .knobs = UIModControllableContext::CLIP,
	                                                                   .clip_minder = true,
	                                                                   .triplets = true,
	                                                                   .blank_while_leaving = true}};
	return root;
}

void instrumentClipHostOn(InstrumentClipRootView* view) {
	g_host = view;
}

RootUI& instrumentClipRootView() {
	return hosted() ? static_cast<RootUI&>(*g_host) : static_cast<RootUI&>(instrumentClipView);
}

bool instrumentClipIs(const UI* ui) {
	return ui != nullptr && ui == &instrumentClipRootView();
}

void instrumentClipOpenNow() {
	if (!hosted()) {
		deluge::gui::ui::refresh_legacy_row_colours();
	}
	changeRootUI(&instrumentClipRootView());
}

void instrumentClipSwapInBackground() {
	swapOutRootUILowLevel(&instrumentClipRootView());
	if (hosted()) {
		g_host->openedInBackground();
	}
	else {
		instrumentClipView.openedInBackground();
	}
}

void instrumentClipNavigationRestored() {
	if (hosted()) {
		g_host->navigationRestored();
	}
}

bool instrumentClipCompleteNewInstrument(InstrumentClip* clip, OutputType newOutputType, bool is_dx,
                                         const deluge::storage::AcquireResult& acquired) {
	if (!hosted()) {
		return instrumentClipView.completeNewInstrument(clip, newOutputType, is_dx, acquired);
	}
	if (!g_minder.createNewInstrument(clip, newOutputType, is_dx, acquired)) {
		return false;
	}
	redraw_scene();
	if (newOutputType == OutputType::KIT && clip->getNumNoteRows() > 0) {
		if (const std::optional<deluge::project::NoteRowAddress> row =
		        deluge::bridge::address_of(*clip, clip->noteRows[0])) {
			(void)deluge::gui::shell_host::enter_drum_creator(*row, false);
		}
	}
	return true;
}

bool instrumentClipCompleteChangeOutputType(OutputType newOutputType, InstrumentClip* clip, bool doBlink,
                                            const deluge::storage::AcquireResult* acquired) {
	if (!hosted()) {
		return instrumentClipView.completeChangeOutputType(newOutputType, clip, doBlink, acquired);
	}
	const bool success = view.completeChangeOutputType(newOutputType, clip, doBlink, acquired);
	if (success) {
		g_minder.InstrumentClipMinder::setLedStates();
		redraw_scene();
	}
	return success;
}

void instrumentClipCancelAllAuditioning() {
	if (!hosted()) {
		instrumentClipView.cancelAllAuditioning();
		return;
	}
	if (!isUIModeActive(UI_MODE_AUDITIONING)) {
		return;
	}
	deluge::gui::ui::note_edit::end_auditions();
	exitUIMode(UI_MODE_AUDITIONING);
	redraw_scene();
}

void instrumentClipOnScaleChanged() {
	if (!hosted()) {
		instrumentClipView.onScaleChanged();
		return;
	}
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
	return instrumentClipView.scrollRightToEndOfLengthIfNecessary(length);
}

bool instrumentClipScrollLeftIfPastEnd(int32_t length) {
	return instrumentClipView.scrollLeftIfTooFarRight(length);
}

bool instrumentClipZoomToMax(bool in_only) {
	return instrumentClipView.zoomToMax(in_only);
}

void instrumentClipDisplayZoomLevel() {
	instrumentClipView.displayZoomLevel();
}

ActionResult instrumentClipNoteEditorButton(deluge::hid::Button b, bool on) {
	if (!hosted()) {
		return instrumentClipView.handleNoteEditorButtonAction(b, on);
	}
	return g_host->routeButtonToScene(b, on) ? ActionResult::DEALT_WITH : ActionResult::NOT_DEALT_WITH;
}

ActionResult instrumentClipNoteRowEditorButton(deluge::hid::Button b, bool on) {
	if (!hosted()) {
		return instrumentClipView.handleNoteRowEditorButtonAction(b, on);
	}
	return g_host->routeButtonToScene(b, on) ? ActionResult::DEALT_WITH : ActionResult::NOT_DEALT_WITH;
}

ActionResult instrumentClipNoteEditorHorizontal(int32_t offset) {
	if (!hosted()) {
		return instrumentClipView.handleNoteEditorHorizontalEncoderAction(offset);
	}
	(void)g_host->routeTurnToScene(deluge::ui::widgets::core::EncoderRole::Horizontal, offset);
	return ActionResult::DEALT_WITH;
}

ActionResult instrumentClipNoteRowEditorHorizontal(int32_t offset) {
	if (!hosted()) {
		return instrumentClipView.handleNoteRowEditorHorizontalEncoderAction(offset);
	}
	(void)g_host->routeTurnToScene(deluge::ui::widgets::core::EncoderRole::Horizontal, offset);
	return ActionResult::DEALT_WITH;
}

ActionResult instrumentClipNoteEditorVertical(int32_t offset) {
	if (!hosted()) {
		return instrumentClipView.handleNoteEditorVerticalEncoderAction(offset);
	}
	(void)g_host->routeTurnToScene(deluge::ui::widgets::core::EncoderRole::Vertical, offset);
	return ActionResult::DEALT_WITH;
}

ActionResult instrumentClipNoteRowEditorVertical(int32_t offset) {
	if (!hosted()) {
		return instrumentClipView.handleNoteRowEditorVerticalEncoderAction(offset);
	}
	(void)g_host->routeTurnToScene(deluge::ui::widgets::core::EncoderRole::Vertical, offset);
	return ActionResult::DEALT_WITH;
}

void instrumentClipNoteEditorPad(int32_t x, int32_t y, int32_t velocity) {
	if (!hosted()) {
		instrumentClipView.handleNoteEditorEditPadAction(x, y, velocity);
		return;
	}
	(void)g_host->routePadToScene(x, y, velocity);
}

bool instrumentClipNoteRowEditorPad(int32_t x, int32_t y, int32_t velocity) {
	if (!hosted()) {
		return instrumentClipView.handleNoteRowEditorPadAction(x, y, velocity);
	}
	(void)g_host->routePadToScene(x, y, velocity);
	return true;
}

void instrumentClipExitNoteEditor() {
	if (!hosted()) {
		instrumentClipView.exitNoteEditor();
		return;
	}
	instrument_clip_scene().note_editor_closed();
	redraw_scene();
}

void instrumentClipExitNoteRowEditor() {
	if (!hosted()) {
		instrumentClipView.exitNoteRowEditor();
		return;
	}
	instrument_clip_scene().note_row_editor_closed();
	redraw_scene();
}

bool instrumentClipOpenNoteRowEditor(bool play_direction) {
	if (!hosted()) {
		return instrumentClipView.enterNoteRowEditor(play_direction);
	}
	InstrumentClipScene& scene = instrument_clip_scene();
	const std::optional<deluge::project::ClipAddress> clip = scene.clip();
	const bool opened = clip && scene.open_note_row_editor(*clip, play_direction);
	redraw_scene();
	return opened;
}

bool instrumentClipRenderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                 uint8_t occupancy[][kDisplayWidth + kSideBarWidth]) {
	if (!hosted()) {
		return instrumentClipView.renderSidebar(whichRows, image, occupancy);
	}
	InstrumentClipScene& scene = instrument_clip_scene();
	const std::optional<deluge::project::ClipAddress> clip = scene.clip();
	if (!clip || image == nullptr) {
		return false;
	}
	const InstrumentClipScene::TransitionImage drawn = scene.transition_image(*clip, true, false);
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		if ((whichRows & (1u << y)) == 0) {
			continue;
		}
		for (int32_t x = kDisplayWidth; x < kDisplayWidth + kSideBarWidth; ++x) {
			image[y][x] = drawn[y + 1][x];
			if (occupancy != nullptr) {
				occupancy[y][x] = image[y][x] != RGB{} ? 64 : 0;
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
		PadLEDs::occupancyMaskStore[row][x] = drawn[row][x] != RGB{} ? 64 : 0;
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
	return hosted() ? g_minder : static_cast<InstrumentClipMinder&>(instrumentClipView);
}
