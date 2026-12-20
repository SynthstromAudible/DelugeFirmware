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
/// @brief The instrument clip view, `InstrumentClipScene` hosted on the shared shell as a root view, and what the code
///        outside the view asks of it.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_root_view.h"
#include "hid/button.h"

import std.compat;

import deluge.ui.gfx.color;

namespace deluge::ui::scenes::instrument_clip {
class InstrumentClipScene;
}
namespace deluge::storage {
struct AcquireResult;
}
class InstrumentClip;
class InstrumentClipMinder;
class ClipMinder;
class RootUI;
class UI;

/// @brief The instrument clip view's hooks (`deluge::gui::ui::RootHooks`' set).
struct InstrumentClipRootHooks : deluge::gui::ui::RootHooks {
	using hooks = deluge::gui::ui::RootHookList<
	    deluge::gui::ui::root_hook::Opening, deluge::gui::ui::root_hook::FocusRegained,
	    deluge::gui::ui::root_hook::GraphicsRoutine, deluge::gui::ui::root_hook::TempoEncoder,
	    deluge::gui::ui::root_hook::ButtonTaken, deluge::gui::ui::root_hook::ModEncoderClaimed,
	    deluge::gui::ui::root_hook::ModEncoderTurned, deluge::gui::ui::root_hook::ModEncoderPushed,
	    deluge::gui::ui::root_hook::AffectEntire, deluge::gui::ui::root_hook::PadTaken,
	    deluge::gui::ui::root_hook::PlaybackChanged>;
	/// @brief `main`'s `openedInBackground` model writes: the clip comes back to this view, off the keyboard and the
	///        automation view.
	static void opening();
	/// @brief `main`'s `focusRegained` statements on the shared legacy state: a randomize left from another visit
	///        ends, auditions sound again, the shared `View` takes its focus with the knobs on the clip, and a MIDI
	///        transpose clip leaves scale mode.
	static void focus_regained();
	/// @brief The view's own graphics routine outside the scene: a drum randomize walks on it.
	static void graphics_routine();
	/// @brief A tempo turn over an audition quantizes (the scene's), as `main`'s view takes it from the tempo.
	static ActionResult tempo_encoder(int8_t offset, bool encoder_pressed, bool shift_pressed);
	/// @brief In `UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES` every pad the view would take is refused, as `main`'s view
	///        acts in none of its pad arms in that mode: no edit, mute, audition or second randomize. That is a pad
	///        while the view is current, or one handed down during a drum randomize's walk; an import's browser over
	///        the view keeps its own.
	static bool pad_taken(int32_t x, int32_t y, int32_t velocity);
	/// @brief Playback began or ended: every audition reassessed, as `main`'s view does in both, so a note held
	///        through the change is edit-auditioned again.
	static void playback_changed();
	/// @brief The tempo press over an audition is the scene's quantize-all hint: the tempo's own popup does not show.
	static bool button_taken(deluge::hid::Button b, bool on);
	/// @brief A gold knob's turn while a kit's MIDI or gate drum auditions: the drum's own channel or note turns, and
	///        its name shows. Never takes the turn: the knobs' own half follows, as `main`'s view calls both.
	static bool mod_encoder_claimed(int32_t which, int32_t offset);
	/// @brief A gold knob's turn, after the knobs': the held notes stay held past their release.
	static void mod_encoder_turned();
	/// @brief LEARN with a gold knob's push copies the knob's automation over the screen (with SHIFT, pastes it);
	///        every other push, and every release, is the knobs'.
	static bool mod_encoder_pushed(uint8_t which, bool on);
	/// @brief The clip's own affect-entire: what the shared `View` lights the AFFECT_ENTIRE LED from while the knobs
	///        are on the song's context.
	static bool affect_entire();
};

/// @brief The instrument clip scene as a legacy root view.
using InstrumentClipRootView =
    deluge::gui::ui::ShellRootView<deluge::ui::scenes::instrument_clip::InstrumentClipScene,
	                               deluge::gui::ui::NoLegacyMembers, InstrumentClipRootHooks>;

/// @name The view itself
/// @{
/// @brief The instrument clip view.
extern InstrumentClipRootView instrumentClipView;
/// @brief The instrument clip view as the root UI it opens as.
[[nodiscard]] RootUI& instrumentClipRootView();
/// @brief Whether @p ui is the instrument clip view.
[[nodiscard]] bool instrumentClipIs(const UI* ui);
/// @brief Open the instrument clip view on the current clip, now (`changeRootUI`), its rows' colours read afresh.
void instrumentClipOpenNow();
/// @brief Seat the view as the root under the UI over it, opened in the background (a menu's KEYBOARD back to it).
void instrumentClipSwapInBackground();
/// @brief The clip's scroll and zoom changed under the view (an undo): the scene slides to them.
void instrumentClipNavigationRestored();
/// @brief The clip view opens on the current clip when it is open on another (InstrumentClipRootView's
///        followCurrentClip).
/// @return Whether it opened again.
bool instrumentClipFollowCurrentClip();
/// @}

/// @name What the code outside the view asks of it (`main`'s view members of the same names)
/// @{
/// @brief A new instrument made for @p clip (`completeNewInstrument`): a kit's first row opens the drum creator.
/// @return The clip now in @p clip's place, on the new instrument (a copy, when a kit swapped it); null when no
///         instrument was made.
InstrumentClip* instrumentClipCompleteNewInstrument(InstrumentClip* clip, OutputType newOutputType, bool is_dx,
                                                    const deluge::storage::AcquireResult& acquired);
/// @brief @p clip's output changed to @p newOutputType (`completeChangeOutputType`), the clip LEDs and rows after it.
/// @return Whether the change was made.
bool instrumentClipCompleteChangeOutputType(OutputType newOutputType, InstrumentClip* clip, bool doBlink,
                                            const deluge::storage::AcquireResult* acquired);
/// @brief Every held audition ends, its notes stopped (`cancelAllAuditioning`).
void instrumentClipCancelAllAuditioning();
/// @brief The song's scale or root changed under the view (`onScaleChanged`): its rows drawn again.
void instrumentClipOnScaleChanged();
/// @brief Whether the drum creator's browser previews nothing (SHIFT held as its pad was pressed).
[[nodiscard]] bool instrumentClipFileBrowserShouldNotPreview();
/// @brief The drum creator's browser previews nothing while @p quiet.
void instrumentClipSetFileBrowserShouldNotPreview(bool quiet);
/// @brief The pattern browser's preview: the transport started from the start, or stopped (`patternPreview`).
void instrumentClipPatternPreview();
/// @brief The clip screen scrolled right, sliding as the encoder's own scrolls, to show the end of @p length ticks,
///        unless it already shows it or lies past it (`scrollRightToEndOfLengthIfNecessary`).
/// @return Whether it scrolls.
bool instrumentClipScrollRightToEnd(int32_t length);
/// @brief The clip screen scrolled a screen left, sliding, when it starts at or past @p length ticks
///        (`scrollLeftIfTooFarRight`). @return Whether it scrolls.
bool instrumentClipScrollLeftIfPastEnd(int32_t length);
/// @brief The clip screen zoomed out to show the whole clip, or only in (@p in_only) when it shows more (`zoomToMax`).
/// @return Whether it zoomed.
bool instrumentClipZoomToMax(bool in_only = false);
/// @brief The clip screen's zoom level on the display (`displayZoomLevel`).
void instrumentClipDisplayZoomLevel();
/// @name The menu's note and note-row editors over the clip screen
/// The menu hands the screen these while it shows either editor; the scene takes them.
/// @{
/// @return The handler's answer: `NOT_DEALT_WITH` leaves the button to the menu.
ActionResult instrumentClipNoteEditorButton(deluge::hid::Button b, bool on);
ActionResult instrumentClipNoteRowEditorButton(deluge::hid::Button b, bool on);
ActionResult instrumentClipNoteEditorHorizontal(int32_t offset);
ActionResult instrumentClipNoteRowEditorHorizontal(int32_t offset);
ActionResult instrumentClipNoteEditorVertical(int32_t offset);
ActionResult instrumentClipNoteRowEditorVertical(int32_t offset);
/// @brief A main pad under the note editor.
void instrumentClipNoteEditorPad(int32_t x, int32_t y, int32_t velocity);
/// @brief Any pad under the note-row editor. @return False to close the menu.
bool instrumentClipNoteRowEditorPad(int32_t x, int32_t y, int32_t velocity);
/// @brief Audition pad row @p y pressed (@p velocity) or let go, on the clip view by name whichever view is the root:
///        `main`'s preset browser drives `instrumentClipView.padAction` over the keyboard too.
void instrumentClipAuditionPad(int32_t y, int32_t velocity);
/// @brief A vertical turn on the clip view by name whichever view is the root: `main`'s preset browser and marker
///        editor drive `instrumentClipView.verticalEncoderAction` over the keyboard too.
void instrumentClipVertical(int32_t offset);
/// @brief The note editor closed: its remembered notes forgotten, its presses ended, the grid drawn again.
void instrumentClipExitNoteEditor();
/// @brief The note-row editor closed: its silent audition let go, the row's blink stopped.
void instrumentClipExitNoteRowEditor();
/// @brief The note-row editor opened on the one auditioned row (focused on the play direction with
///        @p play_direction), or its refusal popup. @return Whether it opened.
bool instrumentClipOpenNoteRowEditor(bool play_direction);
/// @}
/// @brief Which parts of a clip's transition image to draw into the transition stores.
struct TransitionParts {
	bool pads = false;       ///< the main pads, store rows 1 to 8
	bool sidebar = false;    ///< the mute and audition columns of those rows
	bool off_screen = false; ///< store rows 0 and 9: the clip's rows just off the screen, sidebar included
};

/// @brief @p clip drawn as the clip screen draws it at its own scroll and zoom (the instrument clip scene's
///        `transition_image`), into `PadLEDs`' transition stores: the parts @p parts names, each pad occupied (64)
///        where it is lit; the rest of the stores left as they are.
void instrumentClipTransitionImage(const InstrumentClip& clip, TransitionParts parts);

/// @brief The current clip's mute and audition columns into rows @p whichRows of @p image (with their occupancy
///        @p occupancy), for a transition or a UI that draws them under itself (`renderSidebar`), whichever view is
///        the root.
/// @return Whether they were drawn.
bool instrumentClipRenderSidebar(uint32_t whichRows, deluge::ui::gfx::Color image[][kDisplayWidth + kSideBarWidth],
                                 uint8_t occupancy[][kDisplayWidth + kSideBarWidth]);
/// @brief The clip screen's minder, whose `InstrumentClipMinder::` members the shared code calls on the view.
[[nodiscard]] InstrumentClipMinder& instrumentClipMinder();
/// @brief The LEDs of @p minder, the current UI's clip screen on an instrument clip, as its minder lights them.
void instrumentClipMinderSetLedStates(ClipMinder& minder);
/// @}
