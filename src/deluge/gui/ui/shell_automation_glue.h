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

#pragma once

/// @file
/// @brief The automation view under the menu: what the view does when the menu moves, and the buttons it takes
///        from under the menu.
///
/// `MenuScene` files one record per tick of a change of its value node and its cause (`MenuScene::take_transition`,
/// `ui/scenes/menu/transition.h`); this drains it after the tick,
/// and runs what legacy's sound editor runs for the same change against `automationView`
/// (`SoundEditor::handlePotentialParamMenuChange` and `Automation::buttonAction`): select the menu's param in the view,
/// return the view to its overview, or leave its "menu view". CLIP, X_ENC and KEYBOARD reach the view the same way,
/// forwarded ahead of the menu. `src/ui/scenes` may not name the view; this file may.

#include "definitions_cxx.hpp" // ActionResult
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "synth/types/synth_mode.h"
#include "ui/shell/profile.h"

import std.compat;

namespace deluge::gui::ui {

/// @brief Collect the menu's transition from the last tick, if any, and act on it as legacy's sound editor does.
///
/// Over any root but the automation view it does nothing. Afterwards the guest re-reads its root facts
/// (`ShellHostUI::refreshRootFacts`): the greyout and the knobs follow the view between its overview and editor.
void dispatchMenuTransitions();

/// @brief CLIP and X_ENC under the menu, where the automation view takes them, as legacy's sound editor does: CLIP on a
///        param enters the view on it in "menu view" (or leaves it), and X_ENC on a param over the view is the view's.
/// @param b  The button.
/// @param on Its press (true) or release.
/// @return What legacy's handler answers when one of these takes the button; nullopt when none does, for the menu.
std::optional<ActionResult> forwardAutomationButton(deluge::ui::shell::ButtonId b, bool on);

/// @brief `SoundEditor::buttonAction`'s KEYBOARD, SESSION_VIEW and Fill arms under the menu, which none of
///        them gates on the menu's root.
///
/// KEYBOARD, on a press with no UI mode over an instrument clip: the clip view and the keyboard screen swap, the
/// keyboard screen goes back to the automation view when the clip was on it, and the automation view leaves "menu
/// view" for the keyboard; then the greyout and the KEYBOARD LED. SESSION_VIEW, on a press with no UI mode (or only
/// the note-row editor's audition): the guest closes at once and the root becomes the arranger when a clip instance
/// was entered, else the session view. SYNC_SCALING with `syncScalingAction` Fill: fill mode follows the button, press
/// and release.
/// @param b  The button.
/// @param on Its press (true) or release.
/// @return `DEALT_WITH` for KEYBOARD and SESSION_VIEW under the menu whatever they did, and for SYNC_SCALING under
///         Fill; nullopt for any other button, or when a scene over the menu takes input.
std::optional<ActionResult> forwardMenuViewButton(deluge::ui::shell::ButtonId b, bool on);

/// @brief Whether the gold knobs' turns and pushes go to the automation view rather than the menu's knobs: it is the
///        root and in its editor (`SoundEditor::modEncoderAction` hands them to the view whenever it is the root; on
///        its overview the knobs' service does what the view would).
bool automationEditorTakesKnobs();

/// @brief A gold knob's turn into the automation view's editor, then the menu re-reads its value.
void forwardAutomationGoldTurn(int32_t whichModEncoder, int32_t offset);

/// @brief A gold knob's push into the automation view's editor, then the menu re-reads its value.
void forwardAutomationGoldPush(uint8_t whichModEncoder, bool on);

/// @brief `SoundEditor::selectEncoderAction`'s forward: with a note held in the automation view's editor, on the menu's
///        own param and not a multi-pad press, a select turn fine-tunes that step, five times as far with SHIFT.
/// @return Whether the view took the turn; false leaves it to the menu.
bool forwardAutomationSelectTurn(int8_t offset);

/// @brief A horizontal turn under the menu that legacy's current item hands to the root UI
///        (`MenuScene::route_horizontal_turn`): to the automation view or the keyboard screen.
///        With only a keyboard note held over the keyboard screen, the turn is the keyboard's, whatever the menu shows.
/// @param offset The turn's detents.
/// @param now_ms The guest's clock, for a cable page's edge delay.
/// @return `DEALT_WITH` when the turn went to the root or nowhere; nullopt to feed it to the menu.
std::optional<ActionResult> forwardMenuHorizontal(int32_t offset, uint32_t now_ms);

/// @brief `SoundEditor::verticalEncoderAction`: a vertical turn under the menu goes to the root UI, unless SHIFT or
///        X_ENC is held, when it does nothing.
/// @return The root's answer, or `DEALT_WITH`; nullopt when the menu is not what takes input.
std::optional<ActionResult> forwardMenuVertical(int32_t offset);

/// @brief `SampleBrowser::verticalEncoderAction` for the ported sample browser: with it frontmost and SHIFT up, a
///        vertical turn goes to the instrument clip view beneath, or nowhere with X_ENC held.
/// @param offset The turn's detents.
/// @return The clip view's answer, or `DEALT_WITH`; nullopt to feed the turn to the browser.
std::optional<ActionResult> forwardBrowserVertical(int32_t offset);

/// @brief `SampleMarkerEditor::verticalEncoderAction` for the marker scene: with it frontmost, SHIFT, X_ENC
///        held or an audio clip keep the turn; otherwise the instrument clip view takes it, whatever the root, and the
///        sidebar is redrawn over the keyboard screen.
/// @param offset The turn's detents.
/// @return The clip view's answer, or `DEALT_WITH`; nullopt when the marker editor is not frontmost.
std::optional<ActionResult> forwardMarkerVertical(int32_t offset);

/// @brief `SampleBrowser::buttonAction`'s RECORD arm, which takes the press away from the global RECORD: the ported
///        sample browser frontmost, no recording running and no audio clip. The browser itself opens the recorder.
/// @return Whether the press is the browser's, so the guest answers `DEALT_WITH`.
bool browserTakesRecord();

/// @brief `LoadPatternUI::buttonAction`'s PLAY arm, which takes both edges away from the global PLAY: the pattern load
///        browser frontmost. The browser previews and sounds the pattern itself.
/// @return Whether the press or release is the browser's, so the guest answers `DEALT_WITH`.
bool patternBrowserTakesPlay();

/// @brief `AudioRecorder::buttonAction`'s RECORD arm, which ends the take on the press and answers `DEALT_WITH`, so
///        `Buttons`' RECORD tail stamps nothing and the release toggles no recording. The release is not taken.
/// @param on Whether this is the press.
/// @return Whether the press is the recorder scene's: it is the input top with a take armed.
bool recorderTakesRecord(bool on);

/// @brief `AudioRecorder::buttonAction`'s SYNC_SCALING arm: a release while fill mode is on goes to the root view,
///        which ends it.
/// @param b The button.
/// @param on Whether this is the press.
/// @return Whether the recorder scene is the input top and the release is one the root view is to see.
bool recorderPassesFillRelease(deluge::ui::shell::ButtonId b, bool on);

/// @brief A button the guest passes on, to the root scene alone, through its own claims.
/// @param b The button.
/// @param on Whether this is the press.
/// @return `DEALT_WITH`: the root scene has it, as a root under a UI takes what that UI hands it.
ActionResult rootViewButtonAction(deluge::ui::shell::ButtonId b, bool on);

/// @brief The selected lane's address and the knob position its indicators show.
struct SelectedIndicators {
	project::ParamAddress address;
	int32_t knob = 0;
};

/// @brief Select @p param as the automation view's editor's lane, the model's selection the scene shows: on the current
///        clip with @p clip_minder, else on the song. Resolves the param's runtime kind and plugin, its shortcut pad
///        (none for a cable) and its place in the select walk's list, and makes no lane.
/// @return What the indicators show for it, as a control shows the lane with no position selected; none for no
///         selection.
std::optional<SelectedIndicators> select_automation_param(const project::PluginParam& param, bool clip_minder);

/// @brief What a sound's automation offers in a shortcut's or a list entry's @p target place: the target while its
///        engine plays; in DX7 mode an oscillator A param's DX7 counterpart, as `main` reached a DX7 on oscillator 1
///        through oscillator A's entries; nothing for another parked param.
/// @param mode   The sound's synth mode; none for an owner that is no sound, whose targets all stand.
/// @param target The shortcut's or entry's param.
/// @return The param offered, or nullopt.
[[nodiscard]] std::optional<project::ParamTarget> automation_offered(std::optional<deluge::synth::SynthMode> mode,
                                                                     const project::ParamTarget& target);

} // namespace deluge::gui::ui
