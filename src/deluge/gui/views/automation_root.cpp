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
/// @brief See `automation_root.h`.

#include "gui/views/automation_root.h"
#include "definitions_cxx.hpp"
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/views/arranger_root.h"
#include "model/edits/clip_address_for.h"
#include "modulation/params/param.h"
#include "playback/mode/playback_mode.h"
#include "ports/knob_focus.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/automation/context.h"

#include "base/notify/dirty_set.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_automation_glue.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_root_view.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/cable_model.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "util/menu_entry.h"

#include "processing/stem_export/stem_export.h"
#include "ui/scenes/services/note_edit_session.h"
import std.compat;

import deluge.ui.gfx.grid.pad_grid;

using deluge::ui::gfx::Color;

namespace {

namespace bind = deluge::ui::scenes::bind;
using deluge::ui::scenes::automation::automation_scene;
using deluge::ui::scenes::automation::AutomationScene;
using deluge::ui::scenes::automation::ContextKind;
using deluge::ui::scenes::automation::Mode;
using From = bind::AutomationEntry::From;

/// The root the menu view replaced, which it goes back to.
RootUI* g_menu_view_previous = nullptr;

[[nodiscard]] AutomationScene& scene() {
	return automation_scene();
}

/// @brief The scene, redrawn on its shell's next tick.
void redraw_scene() {
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
	deluge::gui::ui::ShellRuntime::armTickSoon();
}

} // namespace

// The root view's constraint is vacuous where the scene is only declared; the scene is complete here.
static_assert(deluge::gui::ui::RootSceneMembers<deluge::ui::scenes::automation::AutomationScene>);

PLACE_SDRAM_BSS AutomationRootView automationView{
    &automation_scene, deluge::ui::scenes::automation::kAutomationSceneKind,
    deluge::gui::ui::RootViewTraits{.type = UIType::AUTOMATION, .triplets = true, .blank_while_leaving = true}};

AutomationRootView& automation_scene_root() {
	return automationView;
}

RootUI& automation_root_view() {
	return automationView;
}

bool automation_is(const UI* ui) {
	return ui != nullptr && ui == &automationView;
}

bool automation_in_note_editor() {
	return scene().mode() == Mode::Note;
}

bool automation_in_automation_editor() {
	// The owner's selection in the model, which a select or a clear writes before the scene follows it: the knobs and
	// mod LEDs those writes set read the editor they lead to.
	if (currentSong == nullptr) {
		return false;
	}
	const bool arrangement = automation_on_arranger_view();
	const ::Clip* const clip = getCurrentClip();
	if (!arrangement && clip == nullptr) {
		return false;
	}
	const std::optional<deluge::project::PluginParam>& selected =
	    arrangement ? currentSong->selectedParam : clip->selectedParam;
	return deluge::bridge::runtimePairOf(selected).index != deluge::modulation::params::kNoParamID;
}

bool automation_on_automation_overview() {
	return !automation_in_automation_editor() && !automation_in_note_editor();
}

bool automation_on_arranger_view() {
	if (getRootUI() == &automationView) {
		return scene().automation_context().kind == ContextKind::Arrangement;
	}
	return scene().next_from() == From::ARRANGEMENT;
}

void automation_context_from(From from) {
	scene().resume_from(from);
}

void automation_set_entry(const bind::AutomationEntry& entry) {
	automation_context_from(entry.from);
	if (entry.mode == bind::AutomationEntry::Mode::NOTE_VELOCITY
	    && (entry.from == From::ARRANGEMENT || getCurrentClip() == nullptr)) {
		return;
	}
	// The scene opens on the entry itself, as the root the switch opens.
	scene().open_on(entry, [] { changeRootUI(&automationView); });
	if (entry.mode == bind::AutomationEntry::Mode::NOTE_VELOCITY) {
		// The AFFECT ENTIRE LED shows the note editor's fold, as `main` sets the LEDs on the entry.
		deluge::ports::rewrite_view_leds();
	}
}

void automation_reset_shortcut_blinking() {
	scene().reset_shortcut_blinking();
	deluge::gui::ui::note_edit::stop_blink();
}

bool automation_possibly_refresh_editor_grid(::Clip* clip, const deluge::project::ParamAddress& address) {
	if (currentSong == nullptr) {
		return false;
	}
	const std::optional<deluge::bridge::ParamLane> lane = deluge::bridge::paramLaneFollowingTake(*currentSong, address);
	if (!lane) {
		return false;
	}
	// The lane the editor shows is the owner's selection in the model: the song's in the arrangement, else the clip's.
	const bool arrangement = automation_on_arranger_view();
	if (!arrangement && clip == nullptr) {
		return false;
	}
	const std::optional<deluge::project::PluginParam>& selected =
	    arrangement ? currentSong->selectedParam : clip->selectedParam;
	const deluge::bridge::RuntimeParam pair = deluge::bridge::runtimePairOf(selected);
	if (pair.index != lane->id || pair.kind != lane->kind) {
		return false;
	}
	redraw_scene();
	return true;
}

void automation_select_param(const deluge::project::PluginParam& param, bool clip_minder) {
	const std::optional<deluge::gui::ui::SelectedIndicators> indicator =
	    deluge::gui::ui::select_automation_param(param, clip_minder);
	if (indicator.has_value()) {
		scene().show_indicators(indicator->address, indicator->knob, indicator->knob, false);
	}
	scene().follow_selection();
	// The knobs leave the indicators to the editor the selection brought up.
	deluge::gui::ui::refreshKnobsForRoot();
	redraw_scene();
}

void automation_navigation_restored() {
	automationView.navigationRestored();
}

bool automation_follow_current_clip() {
	return automationView.followCurrentClip();
}

void automation_follow_selection() {
	scene().follow_selection();
}

void automation_show_overview() {
	scene().show_overview();
	redraw_scene();
}

bool automation_on_menu_view() {
	return scene().menu_view();
}

void automation_enter_menu_view(const deluge::project::PluginParam& param, bool clip_minder) {
	g_menu_view_previous = getRootUI();
	automation_select_param(param, clip_minder);
	scene().set_menu_view(true);
	swapOutRootUILowLevel(&automationView);
	automationView.openedInBackground();
}

void automation_leave_menu_view() {
	scene().set_menu_view(false);
	RootUI* const previous = g_menu_view_previous;
	g_menu_view_previous = nullptr;
	// The swap gives the automation surface up; the clip's root, when it is the root it went back to, seats its scene
	// again and takes its own.
	if (instrumentClipIs(previous)) {
		instrumentClipSwapInBackground();
		deluge::gui::ui::note_edit::take(deluge::gui::ui::note_edit::Surface::CLIP_GRID);
	}
	else {
		swapOutRootUILowLevel(previous);
	}
	uiNeedsRendering(previous);
	deluge::gui::ui::root_knobs::refresh_indicators();
}

void automation_menu_view_to_keyboard(::Clip& clip) {
	if (automation_on_menu_view()) {
		clip.onAutomationClipView = false;
		scene().set_menu_view(false);
		g_menu_view_previous = nullptr;
		indicator_leds::setLedState(IndicatorLED::CLIP_VIEW, true);
	}
	scene().stop_toggle_blinks();
	deluge::gui::ui::note_edit::stop_blink();
	swapOutRootUILowLevel(&keyboardScreen);
	keyboardOpenedInBackground();
	PadLEDs::reassessGreyout();
	indicator_leds::setLedState(IndicatorLED::KEYBOARD, getRootUI() == &keyboardScreen);
}

bool automation_range_selected() {
	const auto* editor = std::get_if<deluge::ui::scenes::automation::ParamEditor>(&scene().editor());
	return editor != nullptr && std::holds_alternative<deluge::ui::scenes::automation::Range>(editor->selection);
}

bool automation_editor_pad_held() {
	return scene().mode() == Mode::Param && deluge::gui::ui::shared_note_edit_session().count() != 0;
}

void automation_opened_in_background() {
	swapOutRootUILowLevel(&automationView);
	automationView.openedInBackground();
}

void automation_redraw_screen(bool pad_selected) {
	// The automation timer and the knob refreshes come through here, as they reach `main`'s `displayAutomation`.
	scene().show_lane_knobs(pad_selected);
	if (getCurrentUI() == &automationView) {
		redraw_scene();
		return;
	}
	// A screen over the view (the sound menu) keeps its own: `main`'s `renderDisplay` draws only when the view is the
	// current UI.
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	deluge::gui::ui::ShellRuntime::armTickSoon();
}

void automation_audio_clip_length_to_sample() {
	scene().set_audio_length_to_sample();
	redraw_scene();
}

bool automation_current() {
	const std::optional<deluge::gui::ui::note_edit::Surface> owner = deluge::gui::ui::note_edit::owner();
	return getCurrentUI() == getRootUI()
	       && (owner == deluge::gui::ui::note_edit::Surface::AUTOMATION_NOTES
	           || owner == deluge::gui::ui::note_edit::Surface::AUTOMATION_PARAMS);
}

bool automation_notes_root() {
	return deluge::gui::ui::note_edit::root_surface() == deluge::gui::ui::note_edit::Surface::AUTOMATION_NOTES;
}
