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
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/views/arranger_root.h"
#include "model/edits/clip_address_for.h"
#include "modulation/params/param.h"
#include "playback/mode/playback_mode.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/bind/param_facts.h"

#include "base/notify/dirty_set.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_automation_glue.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/arrangement_rows.h"
#include "gui/ui/shell_host/note_clipboard.h"
#include "gui/ui/shell_root_view.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "io/midi/midi_transpose.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/edits/cable_model.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/params/param_targets.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "storage/load/randomize_drums.h"
#include "synth/modulation/cable.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/widgets/core/input.h"
#include "util/menu_entry.h"
#include "util/sound_menu_open.h"

#include "ui/controls/knob_focus.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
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

/// The arrangement row whose audition press the arranger took, which takes its release.
PLACE_SDRAM_BSS std::optional<int32_t> g_arranger_audition_row;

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
///        current UI, the root view's button already took it there. Off the param editor, LEARN's press copies the
///        knob's automation (with SHIFT, pastes it), as the clip view's push does.
bool automation_knob_pushed(uint8_t which, bool on) {
	if (on && !automation_in_automation_editor() && Buttons::isButtonPressed(deluge::hid::button::LEARN)) {
		if (Buttons::isShiftButtonPressed()) {
			(void)deluge::gui::shell_host::paste_knob_automation(which);
		}
		else {
			(void)deluge::gui::shell_host::copy_knob_automation(which);
		}
		return true;
	}
	if (getCurrentUI() != &automationView) {
		(void)deluge::gui::ui::routeGoldPushToRoot(which, on);
	}
	return on && scene().mode() == Mode::Param;
}

/// @brief The view's own graphics routine outside the scene: a drum randomize's walk under an instrument clip, then
///        the frame's tick squares, which the scene draws. The arrangement's frame is the scene's own.
void automation_graphics_routine() {
	if (currentSong == nullptr) {
		return;
	}
	Clip* const clip = automation_on_arranger_view() ? nullptr : getCurrentClip();
	if (clip != nullptr && clip->type == ClipType::INSTRUMENT) {
		deluge::storage::load::randomizeDrums.routine();
	}
	scene().frame_ticks();
}

/// @brief @p clip's param selection cleared, as `initParameterSelection` clears it: no param, no shortcut remembered.
void clear_selection(::Clip& clip) {
	clip.selectedParam.reset();
	clip.lastSelectedParamShortcutX = kNoSelection;
	clip.lastSelectedParamShortcutY = kNoSelection;
	clip.lastSelectedPatchSource = PatchSource::None;
	clip.lastSelectedParamArrayPosition = 0;
}

/// @brief Whether @p clip's current sound holds the cable @p index (a packed cable word) in the model's list, which
///        shows an edit before the player follows it.
bool cable_held(::Clip& clip, int32_t index) {
	ParamManagerForTimeline* const params = clip.getCurrentParamManager();
	PatchCableSet* const set = params != nullptr ? params->getPatchCableSetAllowJibberish() : nullptr;
	if (set == nullptr) {
		return false;
	}
	PatchSource source{};
	deluge::synth::CableTarget destination{};
	PatchCableSet::dissectParamId(index, &destination, &source);
	return deluge::edits::cables::index_in(set->cableList(), source, destination).has_value();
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

/// @brief What the view writes to the model as it opens on a clip (`main`'s `initializeView` and
///        `openedInBackground`): the clip remembers the automation view as its own (and not the keyboard), a selection
///        the clip's type change since it was made left invalid is cleared, and a kit's affect-entire follows the
///        param selected (a kit-wide param's lane is the kit's, a drum's the row's).
void automation_opening() {
	// A press the arranger took on an empty row before the view was left ended under another root; its release is
	// not this view's to take.
	g_arranger_audition_row.reset();
	if (scene().next_from() == From::ARRANGEMENT) {
		return;
	}
	::Clip* const current = getCurrentClip();
	if (current == nullptr) {
		return;
	}
	// The song, arranger and keyboard views come back here for this clip.
	current->onAutomationClipView = true;
	InstrumentClip* const clip = getCurrentInstrumentClip();
	if (clip == nullptr || current != clip) {
		return;
	}
	clip->onKeyboardScreen = false;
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
///        the overview (`main`'s `focusRegained`).
void clear_vanished_cable(::Clip& clip) {
	if (!clip.selectedParam || !deluge::ui::scenes::bind::is_cable(*clip.selectedParam)) {
		return;
	}
	const deluge::bridge::RuntimeParam selected = deluge::bridge::runtimePairOf(clip.selectedParam);
	if (!cable_held(clip, selected.index) && !shortcut_cable(selected.index)) {
		clear_selection(clip);
	}
}

/// @brief While the fade at an explode's end runs, the scene's pads and sidebar into the transition store's fade-to
///        rows: the sidebar fades in, as `main`'s view draws it there as it opens.
void pads_into_fade_store() {
	if (currentUIMode != UI_MODE_ANIMATION_FADE) {
		return;
	}
	deluge::gui::ui::padsIntoTransitionStore(scene().transition_pads({}), kDisplayHeight);
}

/// @brief `main`'s `focusRegained` statements on the shared legacy state: the shared `View` takes its focus
///        with the knobs on the song (the arrangement, affect-entire on) or the clip, the LEDs the view does not own go
///        out, an instrument clip's minder LEDs are set and a MIDI-transpose clip leaves scale mode.
void automation_focus_regained() {
	if (automation_on_arranger_view()) {
		indicator_leds::setLedState(IndicatorLED::BACK, false);
		indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
		currentSong->persistentView.affectEntire = true;
		deluge::gui::shell_host::focus_knobs_on(currentSong);
		pads_into_fade_store();
		return;
	}
	Clip* const clip = getCurrentClip();
	if (clip == nullptr) {
		return;
	}
	if (clip->type == ClipType::AUDIO) {
		indicator_leds::setLedState(IndicatorLED::BACK, false);
		indicator_leds::setLedState(IndicatorLED::AFFECT_ENTIRE, true);
		deluge::gui::shell_host::focus_knobs_on(clip);
		pads_into_fade_store();
		return;
	}
	clear_vanished_cable(*clip);
	deluge::gui::shell_host::focus_knobs_on(clip);
	MIDITranspose::exitScaleModeForMIDITransposeClips();
	// The instrument clip's LEDs as its clip view lights them: the keyboard's off
	indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
	instrumentClipMinderSetLedStates(instrumentClipMinder());
	pads_into_fade_store();
}

} // namespace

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
UIType AutomationRootHooks::context_type() {
	return automation_context_type();
}
bool AutomationRootHooks::mod_encoder_pushed(uint8_t which, bool on) {
	return automation_knob_pushed(which, on);
}
void AutomationRootHooks::graphics_routine() {
	automation_graphics_routine();
}

bool AutomationRootHooks::affect_entire() {
	if (automation_on_arranger_view()) {
		return true;
	}
	if (getCurrentOutputType() == OutputType::KIT && deluge::gui::ui::soundMenuOpen()) {
		return deluge::gui::ui::menuKitGlobalFx();
	}
	const InstrumentClip* const clip = getCurrentInstrumentClip();
	return clip != nullptr && clip->affectEntire;
}

bool AutomationRootHooks::pad_taken(int32_t x, int32_t y, int32_t velocity) {
	if (x != kDisplayWidth + 1) {
		return false;
	}
	if (velocity == 0) {
		if (g_arranger_audition_row != y) {
			return false;
		}
		g_arranger_audition_row.reset();
		(void)arrangerAuditionPadUnder(y, velocity, &automationView);
		return true;
	}
	if (getRootUI() != &automationView || !automation_on_arranger_view() || scene().mode() != Mode::Overview
	    || scene().arming() || deluge::gui::shell_host::knob_focus().vu_meter || y < 0 || y >= kDisplayHeight) {
		return false;
	}
	const auto rows = deluge::gui::shell_host::arrangement_rows().rows_on_screen();
	if (static_cast<size_t>(y) < rows.size() && rows[y].has_value()) {
		return false;
	}
	g_arranger_audition_row = y;
	(void)arrangerAuditionPadUnder(y, velocity, &automationView);
	return true;
}

void AutomationRootHooks::focus_regained() {
	automation_focus_regained();
}

ActionResult AutomationRootHooks::tempo_encoder(int8_t offset, bool encoder_pressed, bool shift_pressed) {
	// The note editor's scene quantizes over the auditions held there, the turn reaching it through the shell (the
	// encoder held is its own held button); the param editor leaves the encoder to the tempo.
	(void)encoder_pressed;
	(void)shift_pressed;
	if (!scene().takes_tempo_turn()) {
		return ActionResult::NOT_DEALT_WITH;
	}
	deluge::gui::ui::shellRuntime().feedDetents(deluge::ui::widgets::core::EncoderRole::Tempo, offset);
	deluge::gui::ui::ShellRuntime::armTickSoon();
	return ActionResult::DEALT_WITH;
}

// The root view's constraint is vacuous where the scene is only declared; the scene is complete here.
static_assert(deluge::gui::ui::RootSceneMembers<deluge::ui::scenes::automation::AutomationScene>);

PLACE_SDRAM_BSS AutomationRootView automationView{
    &automation_scene, deluge::ui::scenes::automation::kAutomationSceneKind,
    deluge::gui::ui::RootViewTraits{.type = UIType::AUTOMATION,
	                                .knobs = UIModControllableContext::CLIP,
	                                .clip_minder = true,
	                                .triplets = true,
	                                .blank_while_leaving = true}};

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
		deluge::gui::shell_host::rewrite_view_leds();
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

void automation_transition_pads(Color (*image)[kDisplayWidth + kSideBarWidth],
                                uint8_t (*occupancy)[kDisplayWidth + kSideBarWidth]) {
	// Not the root yet: the pads as the scene would draw them opened on the clip the transition goes into.
	::Clip* const current = getCurrentClip();
	const deluge::ui::gfx::grid::PadGrid pads =
	    scene().transition_pads({.opening = getRootUI() != &automationView,
		                         .clip = current != nullptr ? deluge::edits::clipAddressFor(*current) : std::nullopt,
		                         .draw_undefined = false});
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			image[y][x] = pads.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
			occupancy[y][x] = image[y][x] != Color{} ? 64 : 0;
		}
	}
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
