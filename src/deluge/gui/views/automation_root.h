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
/// @brief The automation view: `AutomationScene` hosted as a root view on the shared shell, and what the code outside
///        the view asks of it. Each question is a free function (the root view is a `ShellRootView`, a template that
///        takes no members of its own).

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_root_view.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "ui/scenes/bind/ports/root_views.h"

import std.compat;

import deluge.ui.gfx.color;

namespace deluge::ui::scenes::automation {
class AutomationScene;
}
class Clip;
class RootUI;
class UI;

/// @brief The automation root view's hooks (`deluge::gui::ui::RootHooks`' set): its answers that depend on what it
///        shows, its gold-knob claim and push, its model writes as it opens and its own graphics routine.
struct AutomationRootHooks : deluge::gui::ui::RootHooks {
	using hooks = deluge::gui::ui::RootHookList<
	    deluge::gui::ui::root_hook::KnobsNow, deluge::gui::ui::root_hook::ClipMinderNow,
	    deluge::gui::ui::root_hook::ContextType, deluge::gui::ui::root_hook::Opening,
	    deluge::gui::ui::root_hook::ModEncoderClaimed, deluge::gui::ui::root_hook::ModEncoderPushed,
	    deluge::gui::ui::root_hook::GraphicsRoutine, deluge::gui::ui::root_hook::AffectEntire,
	    deluge::gui::ui::root_hook::PadTaken, deluge::gui::ui::root_hook::FocusRegained,
	    deluge::gui::ui::root_hook::TempoEncoder>;
	/// @brief The song's knobs in the arrangement, the clip's otherwise.
	static UIModControllableContext knobs_now();
	/// @brief A clip screen except in the arrangement.
	static bool clip_minder_now();
	/// @brief The context the view shows: the arrangement, or the current clip's kind.
	static UIType context_type();
	/// @brief Gold knob @p which's turn by @p offset is the param editor's own, which writes its lane.
	static bool mod_encoder_claimed(int32_t which, int32_t offset);
	/// @brief `main`'s `initializeView` model writes: a selection a type change left invalid is cleared, and a
	///        kit's affect-entire follows the param selected.
	static void opening();
	/// @brief A gold knob's push: the param editor's press is the scene's.
	static bool mod_encoder_pushed(uint8_t which, bool on);
	/// @brief The view's own graphics routine outside the scene.
	static void graphics_routine();
	/// @brief The arrangement affects its entire song; in a kit's sound menu, the kit's effects menu reads as
	///        affect-entire and a row's as not; otherwise an instrument clip's own, never an audio clip's.
	static bool affect_entire();
	/// @brief The arrangement overview's audition pad on a row with no track is the arranger's, as `main`'s view hands
	///        it on: a track is made there and held while the pad is down. Its release follows it.
	static bool pad_taken(int32_t x, int32_t y, int32_t velocity);
	/// @brief `main`'s `focusRegained` statements on the shared legacy state.
	static void focus_regained();
	/// @brief The tempo encoder in the note editor: its quantize over held auditions (the feature on), else the tempo.
	static ActionResult tempo_encoder(int8_t offset, bool encoder_pressed, bool shift_pressed);
};

/// @brief The automation scene as a legacy root view.
using AutomationRootView = deluge::gui::ui::ShellRootView<deluge::ui::scenes::automation::AutomationScene,
                                                          deluge::gui::ui::NoLegacyMembers, AutomationRootHooks>;

/// @brief The automation view, which legacy code roots (`changeRootUI(&automationView)`) and compares against.
extern AutomationRootView automationView;

/// @name The view itself
/// @{
/// @brief The automation view (`automationView`) as its scene's root view.
[[nodiscard]] AutomationRootView& automation_scene_root();
/// @brief The automation view as the root UI it opens as.
[[nodiscard]] RootUI& automation_root_view();
/// @brief Whether @p ui is the automation view.
[[nodiscard]] bool automation_is(const UI* ui);
/// @brief The scene's main pads for a transition, written into its store rows @p image (with their occupancy
///        @p occupancy): as the scene draws them now, or as it would draw them opened on the current clip when the
///        view is not the root yet. It draws no undefined-area grey: past the clip's end the param editor shows the
///        lane's value now, as `main`'s transitions draw it.
void automation_transition_pads(deluge::ui::gfx::Color (*image)[kDisplayWidth + kSideBarWidth],
                                uint8_t (*occupancy)[kDisplayWidth + kSideBarWidth]);
/// @}

/// @name What the code outside the view asks of it (`main`'s view members of the same names)
/// @{
/// @brief Whether the view takes the note edits (its note editor or its params) and is the current UI: nothing at all
///        lies over it, not even a menu that is no note editor.
[[nodiscard]] bool automation_current();
/// @brief Whether the view's note editor is the root, whatever lies over it.
[[nodiscard]] bool automation_notes_root();
/// @brief Whether the view shows the note editor (`inNoteEditor`).
[[nodiscard]] bool automation_in_note_editor();
/// @brief Whether the view shows a param's editor (`inAutomationEditor`): the owner has a param selected.
[[nodiscard]] bool automation_in_automation_editor();
/// @brief Whether the view shows its overview (`onAutomationOverview`).
[[nodiscard]] bool automation_on_automation_overview();
/// @brief Whether the view shows the arrangement (`onArrangerView`): while it is the root, the context it shows;
///        otherwise the one it opens in next.
[[nodiscard]] bool automation_on_arranger_view();
/// @brief The context the view opens in next without an entry of its own (an undo back into the view, a
///        transition's end): the arrangement's after the arranger's CLIP, the clip's once the arranger opens or a
///        clip's transition draws the view.
void automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From from);
/// @brief The host's `RootViews::to_automation` (`setAutomationEntry`): the writes @p entry makes, then the view
///        opened on it as the root.
void automation_set_entry(const deluge::ui::scenes::bind::AutomationEntry& entry);
/// @brief The shortcut blinks stopped, as undo's way out of the view stops them (`resetShortcutBlinking`).
void automation_reset_shortcut_blinking();
/// @brief A write elsewhere (a learned CC, MIDI follow) to @p address of @p clip (null for the song's): whether the
///        view's editor shows that lane, which it then draws again (`possiblyRefreshAutomationEditorGrid`).
[[nodiscard]] bool automation_possibly_refresh_editor_grid(::Clip* clip, const deluge::project::ParamAddress& address);
/// @brief Select @p param as a menu on it does (`selectParam`): on the current clip with @p clip_minder, else on the
///        song. The view's editor shows the selection the model holds.
void automation_select_param(const deluge::project::PluginParam& param, bool clip_minder);
/// @brief The view's editor brought to the selection the model holds now, before its next frame: a selection the host
///        wrote, which what reads the editor's mode next (the mod LEDs) sees.
void automation_follow_selection();
/// @brief The song's clip scroll or zoom changed under the view (an undo): the scene reads its lanes over them.
void automation_navigation_restored();
/// @brief Back to the overview, the selection cleared (`initParameterSelection`): the menu leaving its param.
void automation_show_overview();
/// @brief Whether the param editor holds a range of two columns (`multiPadPressSelected`).
[[nodiscard]] bool automation_range_selected();
/// @brief Whether a pad is held in the param editor (legacy: `UI_MODE_NOTES_PRESSED`), which a select turn on the
///        menu's param writes as a gold knob does.
[[nodiscard]] bool automation_editor_pad_held();
/// @brief The view made the root under the UI over it (`openedInBackground`): the keyboard under the menu going back
///        to the automation view.
void automation_opened_in_background();
/// @brief The view's screen drawn again for a change made outside it (the knobs' mod LEDs, a held track's hold
///        ended): the editor's value, @p pad_selected naming the held or selected column's, else the overview's or
///        the note editor's screen (`displayAutomation` / `renderDisplay`).
void automation_redraw_screen(bool pad_selected = false);
/// @brief The view's audio clip made exactly as long as its sample, as the menu's action over the view asks
///        (`setAudioClipLengthToSampleLength`).
void automation_audio_clip_length_to_sample();
/// @}

/// @name The menu view: the view's editor seated under the menu on the menu's param (legacy's `onMenuView`)
/// @{
/// @brief Whether the view sits under the menu.
[[nodiscard]] bool automation_on_menu_view();
/// @brief CLIP on the menu's @p param from another root: the view seated under the menu on it, the root it replaced
///        kept to go back to.
void automation_enter_menu_view(const deluge::project::PluginParam& param, bool clip_minder);
/// @brief Out from under the menu: the root the view replaced comes back.
void automation_leave_menu_view();
/// @brief KEYBOARD under the menu over the view: out of the menu view, onto the keyboard.
void automation_menu_view_to_keyboard(::Clip& clip);
/// @}
