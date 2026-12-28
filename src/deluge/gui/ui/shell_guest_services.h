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

#include "definitions_cxx.hpp"
#include "hid/button.h"

import std.compat;
import deluge.midi.device;

/// @file
/// @brief The three real `shell::Service`s the guest runs, and the one call that wires them.
///
/// @par Why this is its own translation unit and not three members of `ShellHostUI`
///
/// The guest owns the `Shell`, the `GuestSurfaceSet` and the three services, and three members
/// would be the obvious shape. It does not build: the host spec suite
/// compiles `gui/ui/shell_host_ui.cpp` **directly** and never builds the `deluge_ui_scenes` closure
/// (`tests/trees/host/CMakeLists.txt`, which fakes `deluge::ui::scenes::scene_registry()` for exactly
/// that reason), and `services::ModKnobs`, `services::GlobalControls` and `services::MidiLearn` are
/// concrete classes over `model/` that cannot be faked the way a free function can. Naming their
/// types in `shell_host_ui.cpp` would take the `shell_host_ui_*_spec` examples off the board.
///
/// So the guest keeps the `Shell` and this file keeps the services, joined by a single
/// no-arguments function the host suite stubs in `tests/unit/deluge/gui/support/fake_legacy_ui.cpp`. The
/// ownership is the same -- the services outlive nothing but the process, and they are installed
/// into `shellHostUI`'s own `Shell` -- and the seam is one symbol wide.
///
/// @par What this closes
///
/// Each of the three services is constructed from the `Shell`'s own `SceneStack&` (two also from its
/// `InputLowering&`), so a real service cannot exist before the shell it serves; `Shell::set_services`
/// installs it afterwards. This is the application making that call (see `ui/scenes/registry.h`'s
/// boot-wiring note).

namespace deluge::gui::ui {

/// @brief Construct the three services over `shellHostUI`'s `Shell` (once), re-seed everything they
///        borrow from legacy, and install them.
///
/// Idempotent and cheap: the services themselves are built on the first call and kept; every call
/// re-reads `currentSong`, `view`'s active mod controllable and mod region, and the two `ViewState`
/// blocks, then re-installs the slots. `Shell::set_services` is defined to be safe over a live set
/// (it rebuilds the deduplicated tick list from scratch), so re-calling costs three pointer stores
/// and a list rebuild.
///
/// Call it at boot -- so the slots are never empty -- and again from `ShellHostUI::opened()`, which
/// is the moment the borrowed model state can have moved since. Both callers exist; see the
/// function's own comments for what each field is read from and which of them are stated as
/// uncovered.
void wireShellGuestServices();

/// @brief Install the UI's receivers of received MIDI (`host::midi::control::UiReceivers`): learn offers go to the
/// current UI, and
///        global commands to the shell's `GlobalControls`, which meets them with the gates the panel's buttons meet.
///        Idempotent; `wireShellGuestServices()` calls it.
void installUiReceivers();

/// @brief Install the audio clip clone follower: a cloned clip's marker-editor view starts as the original's, as main's
///        clone copies its sample holder's. It holds no `Song` (the store forgets another song's views itself), so it
///        has no ordering constraint of its own; call it at boot.
void wireShellClipCloneViews();

/// @brief Whether the settings menu SHIFT + SELECT opened is over a root view on the shared shell, the input's top.
[[nodiscard]] bool settingsMenuOverRoot();

/// @brief Re-read the facts about the root UI that the open menu and the knobs hold: the menu's greyout arm and
///        whether the root is the keyboard screen or the automation view (`MenuScene::set_root_facts`), the two
///        `ViewState` blocks, and the song the learn, the global controls and the knobs read (a root view ticks the
///        shell with no guest open); with no song, the note-edit session lets go of what it holds. Called whenever the
///        root, or the automation view's editor, changes under the menu, and when a root view opens.
void refreshShellRootFacts();

/// @brief The learn, the global controls and the knobs let go of the song, and the note-edit session of what it holds:
///        the UIs are taken down for another (a LOAD or SAVE hold ending with them), and the outgoing song is about to
///        be freed. The next root view's open,
///        or the guest's, gives them the new one.
void forgetShellServicesSong();

/// @brief After a shell tick: `currentUIMode` takes the learn mode the shell's LEARN began or ended, as `main`'s
///        `View::startMIDILearn` and `endMIDILearn` set it, for legacy's readers of the mode. Only the learn service's
///        own changes move it, so a learn a legacy view began is left alone.
void mirrorShellLearnUiMode();

/// @brief `mirrorShellLearnUiMode` for a learn service @p active now, @p was_active at the last mirror (updated): a
///        learn begun puts `currentUIMode` in learn from none and clears the legacy views' held learn target, as
///        `View::startMIDILearn` does, which their learn pads and sidebar read; a learn ended leaves the mode.
void mirrorLearnUiMode(bool active, bool& was_active);

/// @brief Tell the shared gold knobs (`sharedModKnobs()`) the song and the root view now, before a root view's gesture
///        reads them: `currentSong` and `currentUIMode` move between events, with no menu open to re-read them.
void refreshKnobsForRoot();

/// @brief A tempo encoder turn, at once: the shell's current scene first (the clip view's quantize), then the global
///        controls, which decide the gesture from what is held. The screen it is on is read now, as a held arranger
///        row changes it between ticks.
/// @param offset The turn in detents.
/// @return Whether the shell took it.
[[nodiscard]] bool routeTempoTurn(int8_t offset);

/// @brief Whether the root is one of `main`'s timeline views: the instrument clip, automation, audio clip or arranger
///        view, each hosted by the shell.
[[nodiscard]] bool rootIsTimelineView();

/// @brief After a guest tick, re-render the root's audition column (or the keyboard) when the menu's selected
///        range or the source's number of ranges changed (`SoundEditor::possibleChangeToCurrentRangeDisplay`, which
///        legacy's picker calls after every pick, insert and delete), or when the range highlight turned on or off, as
///        a move through the menu re-renders the root.
void refreshShellRangeDisplay();

/// @brief After a guest tick, re-render the keyboard's sidebar when the DX column's white row changed: legacy's
///        `blinkSideColumn` re-renders it on every flip of the parameter page's flash, and a move off the page clears
///        it.
void refreshShellDxColumn();

/// @brief Re-read whether the guest's frontmost scene is the sample browser, one of the sample browser's long-press
///        menus or the slicer, for `samplePreviewUIOpen` (`util/sample_preview_open.h`). Called on every guest tick,
///        after the shell's, and as the guest closes.
void refreshShellSamplePreviewSounds();

/// @brief Forget the song and the rest of what the menu was open on, for a teardown of every UI under the
///        guest (`ShellHostUI::uisTakenDown`): the song may go next.
void forgetMenuContext();

/// @brief End the recorder's running take for a teardown of every UI under the guest (`ShellHostUI::uisTakenDown`),
///        posting no `ClearWorking` (`RecorderScene::taken_down`). A no-op with no take running.
void endShellRecorderTakeForTeardown();

/// @brief SAVE while the sound menu is frontmost, as `SoundEditor::buttonAction`'s SAVE arm takes it
///        (`origin/main:src/deluge/gui/ui/sound_editor.cpp`): on a press with no UI mode up and an instrument clip's
///        view at the root, Shift deletes the note-range picker's range (`MultiRange::deletePress`, when the picker is
///        focused) and a plain press opens the save-preset screen.
/// @param b  The button.
/// @param on Its press (true) or release.
/// @return `DEALT_WITH` for SAVE under the menu, whatever it did; nullopt for any other button or with no menu up.
std::optional<ActionResult> forwardMenuSaveButton(deluge::hid::Button b, bool on);

/// @brief AFFECT ENTIRE while the menu is frontmost, as `SoundEditor::buttonAction`'s AFFECT_ENTIRE arm takes it
///        over an instrument clip's view outside the note modes: in a kit row's menu on an item that uses it, the hold
///        mode (`UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR`, `MenuScene::set_affect_entire_hold`); anywhere else
///        the clip minder's own arm, which toggles a kit clip's affect-entire.
/// @return The clip minder's answer, or `DEALT_WITH` for the hold; nullopt for any other button, with no menu up, or
///         off an instrument clip's view.
std::optional<ActionResult> forwardMenuAffectEntire(deluge::hid::Button b, bool on);

/// @brief Whether a scene of kind @p kind frontmost on the guest stands for one of the three UIs under which
///        a drum selection (`shell_host::select_drum`) keeps the kit's selection: the sample browser, the sample marker
///        editor and the drum rename.
/// @param kind  The scene's `SceneKind`, as its underlying integer (this header names no port type).
/// @param which The browser's `BrowserId` or the rename's `TargetId`; ignored for every other kind.
bool drumSelectionFrozenBy(uint8_t kind, uint16_t which);

/// @brief Whether a scene of kind @p kind, drawing on the main pads over a root view, draws a keyboard there (a rename,
///        a browser) or a sample's waveform (a browser's preview, the slicer, the marker editor), which takes the
///        root's tick squares off the pads as it comes up, as `main`'s `QwertyUI::drawKeys` and waveform navigator do.
///        The menu's SHIFT shortcuts take none; the song, preset, pattern and save browsers and the recorder clear them
///        themselves as they open.
/// @param kind The scene's `SceneKind`, as its underlying integer (this header names no port type).
[[nodiscard]] bool clearsTickSquaresOver(uint8_t kind);

/// @brief Whether the guest's knobs were last told the automation view's editor is on screen, for a spec.
bool guestKnobsSeeAutomationEditor();

/// @brief Tell the menu how `SoundEditor::buttonAction`'s UI-mode gates answer `currentUIMode` now: LEARN's
///        press acts only with no mode on, SELECT and BACK only in exactly one of five. Called before each button
///        is fed. The events run at the tick, so a mode change between two buttons inside one tick is read by the
///        later button's own refresh; no input path can put two buttons around a mode change in one tick.
void refreshMenuModeGates();

/// @brief Whether the menu is in its learn mode (`MenuScene::learn_mode`).
bool menuLearnMode();

/// @brief The guest's close hook: the kit context it gave `soundEditor` and the menu's last move are cleared, and a
///        knob popup still showing outlives the menu, as main's own popup does. Over the shell's root it stays on the
///        stack with the notices; with the stack emptied it is handed to a notification banner.
///        `wireShellGuestServices()` installs it.
/// @param now_ms      The guest's clock at the close, which the popup's lifetime is read against.
/// @param popups_stay The root keeps the popup-slot scenes over it (`ShellHostUI::rootKeepsPopups`).
void handOffGuestOverlays(uint32_t now_ms, bool popups_stay);

} // namespace deluge::gui::ui
