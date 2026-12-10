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
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/param_facts.h"

#include "base/notify/dirty_set.h"
#include "gui/ui/shell_automation_glue.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_root_view.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_helpers.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "io/midi/midi_transpose.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/cable_model.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_targets.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "synth/modulation/cable.h"

#include <algorithm>

namespace {

namespace bind = deluge::ui::scenes::bind;
using deluge::ui::scenes::automation::automation_scene;
using deluge::ui::scenes::automation::AutomationScene;
using deluge::ui::scenes::automation::ContextKind;
using deluge::ui::scenes::automation::Mode;
using From = bind::AutomationEntry::From;

/// The scene's root view hosting the automation view; null while legacy's `AutomationView` does.
RootUI* g_host = nullptr;
/// The root the menu view replaced on the scene's root view, which it goes back to.
RootUI* g_menu_view_previous = nullptr;

[[nodiscard]] bool hosted() {
	return g_host != nullptr;
}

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

/// @brief The context the view shows: the arrangement, or the current clip's kind.
UIType automation_context_type() {
	if (automation_on_arranger_view()) {
		return UIType::ARRANGER;
	}
	const Clip* clip = getCurrentClip();
	return clip != nullptr && clip->type == ClipType::AUDIO ? UIType::AUDIO_CLIP : UIType::INSTRUMENT_CLIP;
}

UIModControllableContext automation_knobs() {
	return automation_context_type() == UIType::ARRANGER ? UIModControllableContext::SONG
	                                                     : UIModControllableContext::CLIP;
}

bool automation_clip_minder() {
	return automation_context_type() != UIType::ARRANGER;
}

/// @brief A gold knob's turn: the param editor's own, which writes its lane; elsewhere the knobs'.
bool automation_knob_claimed(int32_t which, int32_t offset) {
	if (scene().mode() != Mode::Param) {
		return false;
	}
	return deluge::gui::ui::routeGoldTurnToRoot(which, offset);
}

/// @brief A gold knob's push: the param editor's press (copy, paste, delete) is the scene's, its release and every
///        push elsewhere the knobs'. Handed on from a menu over the view, the push reaches the scene here; as the
///        current UI, the root view's button already took it there.
bool automation_knob_pushed(uint8_t which, bool on) {
	if (getCurrentUI() != g_host) {
		(void)deluge::gui::ui::routeGoldPushToRoot(which, on);
	}
	return on && scene().mode() == Mode::Param;
}

/// @brief The view's own graphics routine outside the scene: an instrument clip's tick squares as its clip view sends
///        them, an audio clip's play cursor as legacy's view sends it. The arrangement's frame is the scene's own.
void automation_graphics_routine() {
	if (automation_on_arranger_view()) {
		return;
	}
	Clip* const clip = getCurrentClip();
	if (clip == nullptr) {
		return;
	}
	if (clip->type == ClipType::INSTRUMENT) {
		deluge::gui::views::clip_graphics_routine();
		return;
	}
	// The audio clip's play cursor, as legacy's view keeps it.
	automationView.audioClipGraphicsRoutine();
}

/// @brief @p clip's param selection cleared, as `initParameterSelection` clears it: no param, no shortcut remembered.
void clear_selection(::Clip& clip) {
	clip.selectedParam.reset();
	clip.lastSelectedParamShortcutX = kNoSelection;
	clip.lastSelectedParamShortcutY = kNoSelection;
	clip.lastSelectedPatchSource = PatchSource::None;
	clip.lastSelectedParamArrayPosition = 0;
}

/// @brief Whether the cable @p index (a packed cable word) is one a sound's shortcut pad names: its lane stays
///        selected without its cable, which an edit makes.
bool shortcut_cable(int32_t index) {
	for (const auto& column : deluge::modulation::params::kSoundParamShortcuts) {
		for (const std::optional<deluge::project::ParamTarget>& cell : column) {
			if (!cell
			    || !deluge::ui::scenes::bind::is_cable(
			        {.plugin = deluge::project::OwnerPlugin::INSTRUMENT, .target = *cell})) {
				continue;
			}
			const std::optional<deluge::bridge::RuntimeParam> runtime =
			    deluge::bridge::runtimeParamOf(deluge::project::OwnerPlugin::INSTRUMENT, *cell);
			if (runtime && runtime->index == index) {
				return true;
			}
		}
	}
	return false;
}

/// @brief What the view writes to the model as it opens on a clip (`AutomationView::initializeView`): a selection
///        the clip's type change since it was made left invalid is cleared, and a kit's affect-entire follows the
///        param selected (a kit-wide param's lane is the kit's, a drum's the row's).
void automation_opening() {
	if (scene().next_from() == From::ARRANGEMENT) {
		return;
	}
	InstrumentClip* const clip = getCurrentInstrumentClip();
	if (clip == nullptr || getCurrentClip() != clip) {
		return;
	}
	const OutputType type = clip->output->type;
	if (type != clip->lastSelectedOutputType) {
		if (deluge::bridge::runtimePairOf(clip->selectedParam).index != deluge::modulation::params::kNoParamID) {
			clear_selection(*clip);
		}
		clip->lastSelectedOutputType = type;
	}
	// An arp param is the kit's own arp's and a drum's alike, so it leaves the setting as it is.
	if (type == OutputType::KIT && clip->selectedParam
	    && clip->selectedParam->target.space != deluge::project::ParamSpace::ARP
	    && clip->selectedParam->target.space != deluge::project::ParamSpace::MIDI_CC) {
		clip->affectEntire = clip->selectedParam->plugin == deluge::project::OwnerPlugin::GLOBAL_EFFECTABLE;
	}
}

/// @brief A selected cable the clip's sound no longer holds, and no shortcut names, cleared: the view goes back to
///        the overview (`AutomationView::focusRegained`).
void clear_vanished_cable(::Clip& clip) {
	if (!clip.selectedParam || !deluge::ui::scenes::bind::is_cable(*clip.selectedParam)) {
		return;
	}
	const deluge::bridge::RuntimeParam selected = deluge::bridge::runtimePairOf(clip.selectedParam);
	bool exists = false;
	if (ParamManagerForTimeline* const params = clip.getCurrentParamManager()) {
		if (const PatchCableSet* const set = params->getPatchCableSetAllowJibberish()) {
			// The model's list: a cable the menu removed is gone here before the player follows the edit
			exists = deluge::edits::cables::index_of_depth(set->cableList(), clip.selectedParam->target.id).has_value();
		}
	}
	if (!exists && !shortcut_cable(selected.index)) {
		clear_selection(clip);
	}
}

/// @brief `AutomationView::focusRegained`'s statements on the shared legacy state: the shared `View` takes its focus
///        with the knobs on the song (the arrangement, affect-entire on) or the clip, the LEDs the view does not own go
///        out, an instrument clip's minder LEDs are set and a MIDI-transpose clip leaves scale mode.
void automation_focus_regained() {
	if (automation_on_arranger_view()) {
		indicator_leds::setLedState(IndicatorLED::BACK, false);
		indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
		currentSong->persistentView.affectEntire = true;
		view.focusRegained();
		view.setActiveModControllableTimelineCounter(currentSong);
		return;
	}
	Clip* const clip = getCurrentClip();
	if (clip == nullptr) {
		return;
	}
	if (clip->type == ClipType::AUDIO) {
		indicator_leds::setLedState(IndicatorLED::BACK, false);
		indicator_leds::setLedState(IndicatorLED::AFFECT_ENTIRE, true);
		view.focusRegained();
		view.setActiveModControllableTimelineCounter(clip);
		return;
	}
	clear_vanished_cable(*clip);
	view.focusRegained();
	view.setActiveModControllableTimelineCounter(clip);
	MIDITranspose::exitScaleModeForMIDITransposeClips();
	deluge::gui::views::clip_set_led_states();
}

/// The table an @p address's ENGINE id is in, for the current clip's owner: a song's, an audio clip's, a kit's
/// affect-entire or an audio track's params are the host chain's; a sound's (a synth, a kit row) the instrument's.
deluge::project::OwnerPlugin owner_plugin_of(const deluge::project::ParamAddress& address) {
	using Kind = deluge::project::OwnerId::Kind;
	switch (address.owner.kind) {
	case Kind::SONG:
	case Kind::CLIP:
		return deluge::project::OwnerPlugin::GLOBAL_EFFECTABLE;
	case Kind::INSTRUMENT:
		if (const ::Clip* clip = getCurrentClip();
		    clip != nullptr && clip->output != nullptr
		    && (clip->output->type == OutputType::KIT || clip->output->type == OutputType::AUDIO)) {
			return deluge::project::OwnerPlugin::GLOBAL_EFFECTABLE;
		}
		return deluge::project::OwnerPlugin::INSTRUMENT;
	case Kind::DRUM:
	case Kind::NOTE_ROW:
		break;
	}
	return deluge::project::OwnerPlugin::INSTRUMENT;
}

} // namespace

static_assert(deluge::gui::ui::HasKnobsNow<AutomationRootHooks>
              && deluge::gui::ui::HasClipMinderNow<AutomationRootHooks>
              && deluge::gui::ui::HasModEncoderClaimed<AutomationRootHooks>
              && deluge::gui::ui::HasOpening<AutomationRootHooks>);

UIModControllableContext AutomationRootHooks::knobs_now() {
	return automation_knobs();
}
bool AutomationRootHooks::clip_minder_now() {
	return automation_clip_minder();
}
bool AutomationRootHooks::mod_encoder_claimed(int32_t which, int32_t offset) {
	return automation_knob_claimed(which, offset);
}
void AutomationRootHooks::opening() {
	automation_opening();
}

AutomationRootView& automation_scene_root() {
	static AutomationRootView root{&automation_scene, deluge::ui::scenes::automation::kAutomationSceneKind,
	                               deluge::gui::ui::RootViewTraits{.type = UIType::AUTOMATION,
	                                                               .knobs = UIModControllableContext::CLIP,
	                                                               .clip_minder = true,
	                                                               .triplets = true,
	                                                               .context_type = &automation_context_type,
	                                                               .mod_encoder_pushed = &automation_knob_pushed,
	                                                               .graphics_routine = &automation_graphics_routine},
	                               &automation_focus_regained};
	return root;
}

RootUI& automation_root_view() {
	return hosted() ? *g_host : static_cast<RootUI&>(automationView);
}

void automation_host_on(RootUI* view) {
	g_host = view;
	g_menu_view_previous = nullptr;
}

bool automation_is(const UI* ui) {
	return ui != nullptr && ui == &automation_root_view();
}

bool automation_in_note_editor() {
	return hosted() ? scene().mode() == Mode::Note : automationView.inNoteEditor();
}

bool automation_in_automation_editor() {
	return hosted() ? scene().mode() == Mode::Param : automationView.inAutomationEditor();
}

bool automation_on_automation_overview() {
	return hosted() ? scene().mode() == Mode::Overview : automationView.onAutomationOverview();
}

bool automation_on_arranger_view() {
	if (!hosted()) {
		return automationView.onArrangerView;
	}
	if (getRootUI() == g_host) {
		return scene().automation_context().kind == ContextKind::Arrangement;
	}
	return scene().next_from() == From::ARRANGEMENT;
}

void automation_context_from(From from) {
	// Legacy's view reads its own flag while it hosts the automation view; the scene reads its resume context.
	automationView.onArrangerView = from == From::ARRANGEMENT;
	scene().resume_from(from);
}

void automation_set_entry(const bind::AutomationEntry& entry) {
	const bool on_arrangement = entry.from == From::ARRANGEMENT;
	automation_context_from(entry.from);
	if (!hosted()) {
		switch (entry.mode) {
		case bind::AutomationEntry::Mode::RESUME:
			break;
		case bind::AutomationEntry::Mode::OVERVIEW:
			automationView.initParameterSelection(false);
			break;
		case bind::AutomationEntry::Mode::PARAM:
			if (entry.param) {
				automation_select_param({.plugin = owner_plugin_of(*entry.param), .target = entry.param->target()},
				                        !on_arrangement);
			}
			break;
		case bind::AutomationEntry::Mode::NOTE_VELOCITY: {
			::Clip* clip = getCurrentClip();
			if (on_arrangement || clip == nullptr) {
				return;
			}
			if (automationView.inAutomationEditor()) {
				automationView.initParameterSelection(false);
			}
			automationView.automationParamType = AutomationParamType::NOTE_VELOCITY;
			if (entry.velocity_shortcut) {
				clip->lastSelectedParamShortcutX = entry.velocity_shortcut->x;
				clip->lastSelectedParamShortcutY = entry.velocity_shortcut->y;
			}
			break;
		}
		}
	}
	else if (entry.mode == bind::AutomationEntry::Mode::NOTE_VELOCITY
	         && (on_arrangement || getCurrentClip() == nullptr)) {
		return;
	}
	// The scene opens on the entry itself, as the root the switch opens; legacy's view on the writes above.
	scene().request(entry);
	changeRootUI(&automation_root_view());
	if (entry.mode == bind::AutomationEntry::Mode::NOTE_VELOCITY) {
		// The AFFECT ENTIRE LED shows the note editor's fold, as `main` lights it on the entry.
		view.setModLedStates();
	}
}

void automation_reset_shortcut_blinking() {
	if (!hosted()) {
		automationView.resetShortcutBlinking();
		return;
	}
	scene().reset_shortcut_blinking();
	deluge::gui::views::clip_reset_selected_row_blinking();
}

bool automation_possibly_refresh_editor_grid(::Clip* clip, const deluge::project::ParamAddress& address) {
	if (currentSong == nullptr) {
		return false;
	}
	const std::optional<deluge::bridge::ParamLane> lane = deluge::bridge::paramLaneFollowingTake(*currentSong, address);
	if (!lane) {
		return false;
	}
	if (!hosted()) {
		return automationView.possiblyRefreshAutomationEditorGrid(clip, lane->kind, lane->id);
	}
	// The lane the editor shows is the owner's selection in the model: the song's in the arrangement, else the clip's.
	const bool arrangement = automation_on_arranger_view();
	const std::optional<deluge::project::PluginParam>& selected =
	    arrangement ? currentSong->selectedParam
	                : (clip != nullptr ? clip->selectedParam : std::optional<deluge::project::PluginParam>{});
	if (!arrangement && clip == nullptr) {
		return false;
	}
	const deluge::bridge::RuntimeParam pair = deluge::bridge::runtimePairOf(selected);
	if (pair.index != lane->id || pair.kind != lane->kind) {
		return false;
	}
	redraw_scene();
	return true;
}

void automation_select_param(const deluge::project::PluginParam& param, bool clip_minder) {
	deluge::gui::ui::select_automation_param(param, clip_minder);
	if (hosted()) {
		redraw_scene();
	}
}

void automation_show_overview() {
	if (!hosted()) {
		automationView.initParameterSelection();
		return;
	}
	scene().show_overview();
	redraw_scene();
}

bool automation_on_menu_view() {
	return hosted() ? scene().menu_view() : automationView.onMenuView;
}

void automation_enter_menu_view(const deluge::project::PluginParam& param, bool clip_minder) {
	RootUI* const root = getRootUI();
	if (!hosted()) {
		automationView.onMenuView = true;
		automationView.previousUI = root;
		automation_select_param(param, clip_minder);
		swapOutRootUILowLevel(&automationView);
		automationView.initializeView();
		automationView.openedInBackground();
		return;
	}
	g_menu_view_previous = root;
	automation_select_param(param, clip_minder);
	scene().set_menu_view(true);
	swapOutRootUILowLevel(g_host);
	automation_scene_root().openedInBackground();
}

void automation_leave_menu_view() {
	RootUI* previous = nullptr;
	if (!hosted()) {
		automationView.onMenuView = false;
		automationView.resetInterpolationShortcutBlinking();
		automationView.resetPadSelectionShortcutBlinking();
		previous = static_cast<RootUI*>(automationView.previousUI);
	}
	else {
		scene().set_menu_view(false);
		previous = g_menu_view_previous;
		g_menu_view_previous = nullptr;
	}
	swapOutRootUILowLevel(previous);
	// The swap gives the automation surface up; the clip view takes its own when it is the root it went back to.
	instrumentClipView.take_note_edits();
	uiNeedsRendering(previous);
	view.setKnobIndicatorLevels();
}

void automation_menu_view_to_keyboard(::Clip& clip) {
	if (automation_on_menu_view()) {
		clip.onAutomationClipView = false;
		if (hosted()) {
			scene().set_menu_view(false);
			g_menu_view_previous = nullptr;
		}
		else {
			automationView.onMenuView = false;
		}
		indicator_leds::setLedState(IndicatorLED::CLIP_VIEW, true);
	}
	if (!hosted()) {
		automationView.resetInterpolationShortcutBlinking();
		automationView.resetPadSelectionShortcutBlinking();
	}
	else {
		scene().stop_toggle_blinks();
	}
	instrumentClipView.resetSelectedNoteRowBlinking();
	swapOutRootUILowLevel(&keyboardScreen);
	keyboardOpenedInBackground();
	PadLEDs::reassessGreyout();
	indicator_leds::setLedState(IndicatorLED::KEYBOARD, getRootUI() == &keyboardScreen);
}

bool automation_range_selected() {
	if (!hosted()) {
		return automationView.multiPadPressSelected;
	}
	const auto* editor = std::get_if<deluge::ui::scenes::automation::ParamEditor>(&scene().editor());
	return editor != nullptr && std::holds_alternative<deluge::ui::scenes::automation::Range>(editor->selection);
}

bool automation_editor_pad_held() {
	if (!hosted()) {
		return isUIModeActive(UI_MODE_NOTES_PRESSED);
	}
	return scene().mode() == Mode::Param && deluge::gui::ui::shared_note_edit_session().count() != 0;
}

void automation_opened_in_background() {
	if (!hosted()) {
		swapOutRootUILowLevel(&automationView);
		automationView.openedInBackground();
		return;
	}
	swapOutRootUILowLevel(g_host);
	automation_scene_root().openedInBackground();
}

ActionResult automation_audition_released(uint8_t y) {
	if (hosted()) {
		return g_host->padAction(kDisplayWidth + 1, y, 0);
	}
	InstrumentClip* clip = getCurrentInstrumentClip();
	Output* output = clip->output;
	return automationView.auditionPadAction(clip, output, output->type, y, 0, true);
}

void automation_redraw_screen(bool pad_selected) {
	if (hosted()) {
		// The automation timer and the knob refreshes come through here, as they reach legacy's displayAutomation.
		scene().show_lane_knobs(pad_selected);
		redraw_scene();
		return;
	}
	if (automationView.inAutomationEditor()) {
		automationView.displayAutomation(pad_selected, true);
	}
	else {
		automationView.renderDisplay();
	}
}

void automation_audio_clip_length_to_sample(AudioClip& clip) {
	if (!hosted()) {
		automationView.setAudioClipLengthToSampleLength(clip);
		return;
	}
	scene().set_audio_length_to_sample();
	redraw_scene();
}
