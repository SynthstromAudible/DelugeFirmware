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
#include "gui/ui/shell_root_view.h"
#include "hid/button.h"
#include "ports/knob_focus.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "base/notify/dirty_set.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "gui/views/clip_view_transitions.h"
#include "hid/led/pad_leds.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/audition_voices.h"
#include "ports/drum_creator.h"
#include "ports/host_ports.h"
#include "ports/song_clip_timeline.h"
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

// The root view's constraint is vacuous where the scene is only declared; the scene is complete here.
static_assert(deluge::gui::ui::RootSceneMembers<InstrumentClipScene>);

PLACE_SDRAM_BSS InstrumentClipRootView instrumentClipView{
    &instrument_clip_scene, deluge::ui::scenes::instrument_clip::kInstrumentClipSceneKind,
    deluge::gui::ui::RootViewTraits{.type = UIType::INSTRUMENT_CLIP, .triplets = true, .blank_while_leaving = true}};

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
			if (const Error error = deluge::ports::enter_drum_creator(*row, false);
			    error != Error::NONE && error != Error::NO_ERROR_BUT_GET_OUT) {
				deluge::base::notify::notice(error);
			}
		}
	}
	return clip;
}

void instrumentClipCancelAllAuditioning() {
	if (!isUIModeActive(UI_MODE_AUDITIONING)) {
		return;
	}
	deluge::gui::ui::note_edit::end_auditions();
	// Every row now let go, each still sounding is silenced
	deluge::ports::auditions().reassess_all(deluge::ports::current_audition_clip());
	exitUIMode(UI_MODE_AUDITIONING);
	redraw_scene();
}

void instrumentClipOnScaleChanged() {
	redraw_scene();
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_CHANGE_SCALE, kColoursUnasked);
}

bool instrumentClipFileBrowserShouldNotPreview() {
	return g_quiet_browser;
}

void instrumentClipSetFileBrowserShouldNotPreview(bool quiet) {
	g_quiet_browser = quiet;
}

void instrumentClipPatternPreview() {
	if (playbackHandler.playbackState == 0) {
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false}, 0, true, false);
	}
	else {
		playbackHandler.endPlayback();
	}
}

bool instrumentClipScrollRightToEnd(int32_t length) {
	TimelineState timeline = deluge::ports::song_clip_timeline();
	return timeline.scroll_right_to_end_of_length_if_necessary(length) && follow_navigation(timeline);
}

bool instrumentClipScrollLeftIfPastEnd(int32_t length) {
	TimelineState timeline = deluge::ports::song_clip_timeline();
	return timeline.scroll_left_if_too_far_right(length) && follow_navigation(timeline);
}

bool instrumentClipZoomToMax(bool in_only) {
	TimelineState timeline = deluge::ports::song_clip_timeline();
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
	static const deluge::ui::scenes::bind::Ports ports = deluge::ports::host_ports();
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
	static const deluge::ui::scenes::bind::Ports ports = deluge::ports::host_ports();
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
