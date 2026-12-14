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
/// @brief See `shell_automation_glue.h`.

#include "gui/ui/shell_automation_glue.h"

#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_note_mode.h"
#include "gui/ui/shell_pad_forward.h" // menuShowsAutomationViewParam
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h" // getRootUI, rootUIIsClipMinderScreen, swapOutRootUILowLevel, uiNeedsRendering, currentUIMode
#include "gui/views/arranger_root.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/session_root.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "instruments/classic/engine_params.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_targets.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "synth/modulation/cable.h"
#include "util/menu_entry.h"
#include "util/sound_menu_open.h"

#include "ui/scenes/browser/browser_scene.h"
#include "ui/scenes/marker/marker_scene.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/transition.h"
#include "ui/scenes/pattern_load/pattern_load_scene.h"
#include "ui/scenes/recorder/recorder_scene.h"
#include "ui/scenes/registry.h"

namespace deluge::gui::ui {
namespace {

namespace params = deluge::modulation::params;
using deluge::ui::scenes::menu::AutomationParam;
using deluge::ui::scenes::menu::MenuTransition;
using deluge::ui::scenes::menu::Node;
using deluge::ui::scenes::menu::TransitionCause;

/// The automation view's identity of the param @p node edits, if it edits one.
std::optional<AutomationParam> paramOf(const Node* node) {
	if (node == nullptr) {
		return std::nullopt;
	}
	const auto& scene = deluge::ui::scenes::menu_scene();
	return deluge::ui::scenes::menu::automation_param(*node, scene.menu_context(), scene.state());
}

/// Whether the menu is what takes the guest's input (not a scene it opened over itself).
bool menuTakesInput() {
	return &deluge::gui::ui::shellRuntime().shell().stack().input_top() == &deluge::ui::scenes::menu_scene();
}

/// Whether `Automation::buttonAction` acts at all: over a clip minder, or the arranger. @p clipMinder is set to which.
bool automationButtonsAct(bool& clipMinder) {
	clipMinder = rootUIIsClipMinderScreen();
	return clipMinder || currentSong->persistentView.lastClipInstanceEnteredStartPos != -1;
}

/// `Automation::buttonAction`'s SELECT/BACK arm on the menu's param: leave "menu view", or select @p param in the view.
void selectInView(const AutomationParam& param, bool clipMinder) {
	if (automation_on_menu_view()) {
		automation_leave_menu_view();
	}
	else {
		automation_select_param({.plugin = param.plugin, .target = param.target}, clipMinder);
		uiNeedsRendering(&automation_root_view());
	}
	view.setModLedStates();
	PadLEDs::reassessGreyout();
}

/// `SoundEditor::handlePotentialParamMenuChange` and the shortcut pads' SELECT, for @p t.
void runTransition(const MenuTransition& t) {
	if (!automation_is(getRootUI())) {
		return;
	}
	bool clipMinder = false;
	if (!automationButtonsAct(clipMinder)) {
		return;
	}
	const std::optional<AutomationParam> to = paramOf(t.to);
	switch (t.cause) {
	case TransitionCause::Select:
	case TransitionCause::Back:
	case TransitionCause::ColumnButton:
		// No change of item does nothing. A menu that closes files no record, so BACK out of the menu leaves the view
		// on its param, and in "menu view".
		if (t.from == t.to) {
			return;
		}
		if (to) {
			selectInView(*to, clipMinder);
		}
		else if (paramOf(t.from)) {
			// Off a param onto something else: out of "menu view", or back to the overview.
			if (automation_on_menu_view()) {
				automation_leave_menu_view();
			}
			else {
				automation_show_overview();
				uiNeedsRendering(&automation_root_view());
				PadLEDs::reassessGreyout();
			}
		}
		break;
	case TransitionCause::Shortcut:
		// A shortcut sends SELECT to the item it lands on whatever it left, the same item included.
		if (to) {
			selectInView(*to, clipMinder);
		}
		break;
	}
}

/// `Automation::buttonAction`'s CLIP arm, on the press: from another root into the automation view on @p param in
/// "menu view", or out of it again.
void clipOnParam(const AutomationParam& param, bool clipMinder) {
	if (!automation_is(getRootUI())) {
		automation_enter_menu_view({.plugin = param.plugin, .target = param.target}, clipMinder);
	}
	else if (automation_on_menu_view()) {
		automation_leave_menu_view();
	}
	view.setModLedStates();
	PadLEDs::reassessGreyout();
}

} // namespace

void dispatchMenuTransitions() {
	const std::optional<MenuTransition> t = deluge::ui::scenes::menu_scene().take_transition();
	if (!t) {
		return;
	}
	runTransition(*t);
	// Not for a guest an action of this tick has already put behind a legacy UI.
	if (getCurrentUI() == &shellHostUI) {
		shellHostUI.refreshRootFacts();
	}
}

std::optional<ActionResult> forwardAutomationButton(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;
	if (b != CLIP_VIEW && b != X_ENC) {
		return std::nullopt;
	}
	// CLIP and X_ENC are the param item's own (`Automation::buttonAction`); on a horizontal page, its focused column's.
	bool clipMinder = false;
	const std::optional<AutomationParam> param = deluge::ui::scenes::menu_scene().focused_automation_param();
	if (!param || !automationButtonsAct(clipMinder)) {
		return std::nullopt;
	}
	if (b == CLIP_VIEW) {
		if (on) {
			clipOnParam(*param, clipMinder);
			shellHostUI.refreshRootFacts();
		}
		return ActionResult::DEALT_WITH;
	}
	// X_ENC: the view's own, held for zoom and for LEARN's copy and paste.
	if (!automation_is(getRootUI())) {
		return std::nullopt;
	}
	(void)automation_root_view().buttonAction(b, on);
	return ActionResult::DEALT_WITH;
}

std::optional<ActionResult> forwardMenuViewButton(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;
	if (b != KEYBOARD && b != SESSION_VIEW && b != SYNC_SCALING) {
		return std::nullopt;
	}
	if (!menuTakesInput()) {
		return std::nullopt;
	}
	if (b == KEYBOARD) {
		Clip* clip = rootUIIsClipMinderScreen() ? getCurrentClip() : nullptr;
		if (on && currentUIMode == UI_MODE_NONE && clip != nullptr && clip->type == ClipType::INSTRUMENT) {
			RootUI* root = getRootUI();
			if (automation_is(root)) {
				automation_menu_view_to_keyboard(*clip); // its own greyout and LED
			}
			else {
				if (root == &keyboardScreen) {
					if (clip->onAutomationClipView) {
						automation_opened_in_background();
					}
					else {
						instrumentClipSwapInBackground();
					}
				}
				else if (instrumentClipIs(root)) {
					swapOutRootUILowLevel(&keyboardScreen);
					keyboardOpenedInBackground();
				}
				PadLEDs::reassessGreyout();
				indicator_leds::setLedState(IndicatorLED::KEYBOARD, getRootUI() == &keyboardScreen);
			}
			shellHostUI.refreshRootFacts();
		}
		return ActionResult::DEALT_WITH;
	}
	if (b == SESSION_VIEW) {
		// The note-row editor holds its row auditioning while open; closing the editor ends that audition.
		const bool rowEditorAuditioning =
		    activeNoteMode() == NoteModeKind::NoteRowEditor && isUIModeActiveExclusively(UI_MODE_AUDITIONING);
		if (on && (currentUIMode == UI_MODE_NONE || rowEditorAuditioning)) {
			// Closed before the root changes: `changeRootUI` drops every UI above the root without its close.
			shellHostUI.closeNow();
			if (currentSong->persistentView.lastClipInstanceEnteredStartPos != -1) {
				changeRootUI(&arrangerView);
			}
			else {
				changeRootUI(&sessionView);
			}
		}
		return ActionResult::DEALT_WITH;
	}
	if (runtimeFeatureSettings.get(RuntimeFeatureSettingType::SyncScalingAction)
	    != RuntimeFeatureStateSyncScalingAction::Fill) {
		return std::nullopt;
	}
	currentSong->changeFillMode(on);
	return ActionResult::DEALT_WITH;
}

ActionResult audition_release_on(note_edit::Surface surface, uint8_t y) {
	if (surface == note_edit::Surface::AUTOMATION_NOTES || surface == note_edit::Surface::AUTOMATION_PARAMS) {
		// Taken now, whether or not a UI is over the view: the caller reads the audition ended.
		ShellRuntime& rt = shellRuntime();
		(void)rt.shell().route_to_root(deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Pad,
		                                                          .x = static_cast<uint8_t>(kDisplayWidth + 1),
		                                                          .y = y,
		                                                          .velocity = 0,
		                                                          .on = false},
		                               rt.nowMs());
		return ActionResult::DEALT_WITH;
	}
	exitUIMode(UI_MODE_DRAGGING_KIT_NOTEROW);
	(void)deluge::gui::shell_host::auditions().press(
	    {.clip = deluge::gui::shell_host::current_audition_clip(), .y = y, .on = false, .silent = true});
	return ActionResult::DEALT_WITH;
}

bool automationEditorTakesKnobs() {
	return automation_is(getRootUI()) && automation_in_automation_editor();
}

void forwardAutomationGoldTurn(int32_t whichModEncoder, int32_t offset) {
	automation_root_view().modEncoderAction(whichModEncoder, offset);
	deluge::ui::scenes::menu_scene().read_value_again();
}

void forwardAutomationGoldPush(uint8_t whichModEncoder, bool on) {
	automation_root_view().modEncoderButtonAction(whichModEncoder, on);
	deluge::ui::scenes::menu_scene().read_value_again();
}

bool forwardAutomationSelectTurn(int8_t offset) {
	if (!automation_is(getRootUI()) || !automation_editor_pad_held() || !menuShowsAutomationViewParam()
	    || automation_range_selected()) {
		return false;
	}
	const int32_t scaled = Buttons::isButtonPressed(deluge::hid::button::SHIFT) ? offset * 5 : offset;
	automation_root_view().modEncoderAction(0, scaled);
	deluge::ui::scenes::menu_scene().read_value_again();
	return true;
}

std::optional<ActionResult> forwardMenuHorizontal(int32_t offset, uint32_t now_ms) {
	if (!menuTakesInput()) {
		return std::nullopt;
	}
	// `SoundEditor::horizontalEncoderAction`'s keyboard arm, ahead of the item: with only a keyboard note held, every
	// turn is the keyboard's, whatever the menu shows.
	if (currentUIMode == UI_MODE_AUDITIONING && getRootUI() == &keyboardScreen) {
		return keyboardScreen.horizontalEncoderAction(offset);
	}
	using HorizontalTurn = deluge::ui::scenes::menu::MenuScene::HorizontalTurn;
	const HorizontalTurn route = deluge::ui::scenes::menu_scene().route_horizontal_turn(
	    offset, Buttons::isButtonPressed(deluge::hid::button::X_ENC), now_ms);
	if (route == HorizontalTurn::Menu) {
		return std::nullopt;
	}
	if (route == HorizontalTurn::Root) {
		RootUI* root = getRootUI();
		if (automation_is(root)) {
			(void)automation_root_view().horizontalEncoderAction(offset);
		}
		else if (root == &keyboardScreen) {
			(void)keyboardScreen.horizontalEncoderAction(offset);
		}
	}
	return ActionResult::DEALT_WITH;
}

std::optional<ActionResult> forwardMenuVertical(int32_t offset) {
	if (!menuTakesInput()) {
		return std::nullopt;
	}
	if (Buttons::isShiftButtonPressed() || Buttons::isButtonPressed(deluge::hid::button::X_ENC)) {
		return ActionResult::DEALT_WITH;
	}
	return getRootUI()->verticalEncoderAction(offset);
}

bool browserTakesRecord() {
	const deluge::ui::scenes::browser::BrowserScene& browser = deluge::ui::scenes::browser::browser_scene();
	return &deluge::gui::ui::shellRuntime().shell().stack().input_top() == &browser
	       && browser.browser_id() == deluge::ui::scenes::browser::BrowserId::Sample
	       && AudioEngine::foregroundRecordingSource() == AudioInputChannel::NONE && getCurrentClip() != nullptr
	       && getCurrentClip()->type != ClipType::AUDIO;
}

bool patternBrowserTakesPlay() {
	return &deluge::gui::ui::shellRuntime().shell().stack().input_top()
	       == &deluge::ui::scenes::pattern_load::pattern_load_scene();
}

bool recorderTakesRecord(bool on) {
	const deluge::ui::scenes::recorder::RecorderScene& recorder = deluge::ui::scenes::recorder::recorder_scene();
	return on && &deluge::gui::ui::shellRuntime().shell().stack().input_top() == &recorder && recorder.recording();
}

bool recorderPassesFillRelease(deluge::hid::Button b, bool on) {
	return !on && b == deluge::hid::button::SYNC_SCALING && currentSong != nullptr && currentSong->isFillModeActive()
	       && &deluge::gui::ui::shellRuntime().shell().stack().input_top()
	              == &deluge::ui::scenes::recorder::recorder_scene();
}

ActionResult rootViewButtonAction(deluge::hid::Button b, bool on) {
	return getRootUI()->buttonAction(b, on);
}

std::optional<ActionResult> forwardBrowserVertical(int32_t offset) {
	const deluge::ui::scenes::browser::BrowserScene& browser = deluge::ui::scenes::browser::browser_scene();
	if (&deluge::gui::ui::shellRuntime().shell().stack().input_top() != &browser
	    || browser.browser_id() != deluge::ui::scenes::browser::BrowserId::Sample || Buttons::isShiftButtonPressed()
	    || !instrumentClipIs(getRootUI())) {
		return std::nullopt;
	}
	if (Buttons::isButtonPressed(deluge::hid::button::X_ENC)) {
		return ActionResult::DEALT_WITH;
	}
	return instrumentClipRootView().verticalEncoderAction(offset);
}

std::optional<ActionResult> forwardMarkerVertical(int32_t offset) {
	if (&deluge::gui::ui::shellRuntime().shell().stack().input_top() != &deluge::ui::scenes::marker::marker_scene()) {
		return std::nullopt;
	}
	const Clip* clip = getCurrentClip();
	if (Buttons::isShiftButtonPressed() || Buttons::isButtonPressed(deluge::hid::button::X_ENC) || clip == nullptr
	    || clip->type == ClipType::AUDIO) {
		return ActionResult::DEALT_WITH;
	}
	const ActionResult result = instrumentClipRootView().verticalEncoderAction(offset);
	if (getRootUI() == &keyboardScreen) {
		uiNeedsRendering(&shellHostUI, 0, 0xFFFFFFFF);
	}
	return result;
}

namespace {

/// @brief The sound whose params @p clip's automation shows: a synth's, or a kit's selected sound drum's while its
///        affect-entire is off; none otherwise.
const ::Sound* automation_sound_of(const ::Clip& clip, bool affect_entire) {
	::Output* const output = clip.output;
	if (output == nullptr) {
		return nullptr;
	}
	if (output->type == OutputType::SYNTH) {
		return &deluge::model::sound_of(deluge::model::owner_of(*output));
	}
	if (output->type == OutputType::KIT && !affect_entire) {
		::Drum* const drum = static_cast<::Kit*>(output)->selected_drum();
		return drum != nullptr && drum->type == DrumType::SOUND
		           ? &deluge::model::sound_of(deluge::model::owner_of(*drum))
		           : nullptr;
	}
	return nullptr;
}

/// @brief Whether a kit clip's lanes are the kit's own: its affect-entire, or the kit's own effects menu over it.
bool automation_affect_entire(const ::Clip& clip) {
	if (soundMenuOpen()) {
		return menuKitGlobalFx();
	}
	return clip.type != ClipType::INSTRUMENT || static_cast<const ::InstrumentClip&>(clip).affectEntire;
}

/// @brief @p param's place in the select walk's list its owner reads: the global list for the song, an audio clip and
///        a kit's own params, the sound list (as the sound's synth mode offers it) for a synth or a kit's sound drum;
///        0 where neither holds it.
int32_t automation_array_position(const ::Clip* clip, const project::PluginParam& param) {
	const bool global = clip == nullptr || clip->output == nullptr || clip->output->type == OutputType::AUDIO
	                    || (clip->output->type == OutputType::KIT && automation_affect_entire(*clip));
	if (global) {
		for (size_t i = 0; i < params::kGlobalParamsForAutomation.size(); ++i) {
			if (params::kGlobalParamsForAutomation[i] == param.target) {
				return static_cast<int32_t>(i);
			}
		}
		return 0;
	}
	const ::Sound* const sound = automation_sound_of(*clip, automation_affect_entire(*clip));
	if (sound == nullptr) {
		return 0;
	}
	for (size_t i = 0; i < params::kSoundParamsForAutomation.size(); ++i) {
		const project::ParamTarget& entry = params::kSoundParamsForAutomation[i];
		if (automation_offered(sound->getSynthMode(), entry) == param.target) {
			return static_cast<int32_t>(i);
		}
	}
	return 0;
}

} // namespace

std::optional<project::ParamTarget> automation_offered(std::optional<deluge::synth::SynthMode> mode,
                                                       const project::ParamTarget& target) {
	if (!mode || target.space != project::ParamSpace::ENGINE) {
		return target;
	}
	const std::optional<deluge::plugin::ParamId> playing =
	    deluge::instruments::classic::playing_target(*mode, target.id);
	return playing ? std::optional{project::ParamTarget{.space = target.space, .id = *playing}} : std::nullopt;
}

void select_automation_param(const project::PluginParam& param, bool clip_minder) {
	if (currentSong == nullptr) {
		return;
	}
	const std::optional<deluge::bridge::RuntimeParam> runtime =
	    deluge::bridge::runtimeParamOf(param.plugin, param.target);
	if (!runtime) {
		return;
	}
	// The selection names its param as the runtime pair reads back, whatever plugin asked for it.
	const std::optional<project::PluginParam> selected = deluge::bridge::pluginParamOf(runtime->kind, runtime->index);
	if (!selected) {
		return;
	}
	const bool cable = runtime->kind == params::Kind::PatchCable;
	::Clip* const clip = clip_minder ? getCurrentClip() : nullptr;
	if (clip_minder && clip == nullptr) {
		return;
	}
	const deluge::ui::scenes::bind::AutomationFacts& facts = deluge::gui::shell_host::automation_facts();
	const deluge::ui::scenes::bind::LaneOwner owner = facts.owner_of(
	    clip != nullptr ? std::optional{project::ClipAddress{.clip_id = clip->id()}} : std::nullopt, !clip_minder);
	// A cable has no shortcut of its own here, even the cables the grid holds.
	const std::optional<deluge::ui::scenes::bind::ShortcutPad> pad =
	    cable ? std::nullopt : facts.shortcut_of(owner, selected->target);
	const int32_t position = cable ? 0 : automation_array_position(clip, *selected);
	if (clip != nullptr) {
		clip->selectedParam = selected;
		clip->lastSelectedOutputType = clip->output->type;
		// A cable's source, which the view names it by, is the one furthest from the param (`PatchCableStrength`'s
		// `getS`).
		clip->lastSelectedPatchSource =
		    cable ? deluge::synth::CableTarget{static_cast<uint32_t>(runtime->index)}.bottom_source()
		          : PatchSource::None;
		clip->lastSelectedParamShortcutX = pad ? pad->x : kNoSelection;
		clip->lastSelectedParamShortcutY = pad ? pad->y : kNoSelection;
		clip->lastSelectedParamArrayPosition = position;
	}
	else {
		currentSong->selectedParam = selected;
		currentSong->lastSelectedParamShortcutX = pad ? pad->x : kNoSelection;
		currentSong->lastSelectedParamShortcutY = pad ? pad->y : kNoSelection;
		currentSong->lastSelectedParamArrayPosition = position;
	}
	// The rings show the selected lane's value as a control shows it with no position selected (#5425's
	// displayAutomation): the value playing while its clip plays its automation, else the clip value a turn edits.
	const project::ParamAddress address = project::ParamAddress::of(owner.owner, selected->target, owner.clip_id);
	if (const std::optional<int32_t> knob = facts.followed_knob(address)) {
		deluge::gui::shell_host::automation_selection().show_knobs(address, *knob, *knob, false);
	}
}

} // namespace deluge::gui::ui
