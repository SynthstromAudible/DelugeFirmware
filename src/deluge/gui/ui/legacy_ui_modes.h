#pragma once

#include "project/play_request.h"

/// @file
/// @brief The legacy UI modes the shell-host adapters publish for the legacy readers that still ask
///        (`isUIModeActive` in the roots, the action logger, the guest's gates). One writer per mode, here; step A
///        deletes this file with `currentUIMode`.

import std.compat;

namespace deluge::gui::ui {

/// @return Whether a record count-in or a stem export runs (from its start to its cancel or finish). Each held an
///         exclusive UI mode in `main`, so every gate that asks for no UI mode, or for a list naming neither, refuses
///         while this holds.
[[nodiscard]] bool engine_mode_active();
/// @brief @p mode (a `UI_MODE_*` value) on or off beside the others: `enterUIMode` / `exitUIMode`.
void publish_ui_mode(uint32_t mode, bool on);
/// @brief @p mode the only mode: `currentUIMode = mode` (`UI_MODE_NONE` clears every mode).
void set_ui_mode(uint32_t mode);
/// @return Whether @p mode is on: `isUIModeActive`.
[[nodiscard]] bool ui_mode_held(uint32_t mode);
/// @return Whether @p mode is the only mode on: `currentUIMode == mode`.
[[nodiscard]] bool ui_mode_is(uint32_t mode);
/// @return Whether the essential-samples gate is on and no song swap is under way (`isUIModeActive`): the loads that
///         close it refuse the view's buttons and pads, as `main` did. While a loaded song waits for its arm, or has
///         swapped, `main` held another mode, so the gate does not refuse.
[[nodiscard]] bool loading_gate_held();
/// @return Whether the essential-samples gate is the only mode on and no song swap is under way
///         (`currentUIMode == mode`).
[[nodiscard]] bool loading_gate_is();
/// @return Whether RECORD may arm or disarm recording now: the UI mode is none, horizontal zoom or scroll, or
///         auditioning, the root's own hold does not refuse, and no stem export runs (its UI mode closed this gate in
///         `main`). The RECORD button and a MIDI RECORD command ask it alike.
[[nodiscard]] bool record_toggle_allowed();
/// @return Whether TAP TEMPO by MIDI taps now: the current UI is the root, no UI mode is on, and neither a record
///         count-in nor a stem export runs (each held a UI mode in `main`).
[[nodiscard]] bool midi_tap_allowed();
/// @return Whether an undo or redo may run now: `ActionLogger::allowedToDoReversion`, whose gate refuses while a record
///         count-in or a stem export runs (`engine_mode_active`).
[[nodiscard]] bool reversion_allowed();
/// @return Whether LOOP or LAYER may act now: a reversion may, or a record count-in runs.
[[nodiscard]] bool loop_allowed();
/// @brief Run a LOOP or LAYER command: the overdub is made from the session clip the song view holds, when it is the
///        root and holds one, and that hold's release then enters nothing; otherwise from the current clip.
/// @param layering Continuous layering rather than a normal loop.
void run_loop_command(bool layering);

/// @brief What the UI's PLAY asks for now (`main`'s reads in `origin/main:src/deluge/playback/playback_handler.cpp`'s
///        `playButtonPressed` and `setupPlaybackUsingInternalClock`): the restart shortcut held (X, or CROSS SCREEN
///        with the accessibility shortcuts), the arranger's held instance's position, and a count-in only from an idle
///        root (no UI over it, no UI mode but the horizontal encoder's hold).
[[nodiscard]] deluge::project::PlayRequest play_request();

/// @brief Send playback the target the root shows (`main`'s root reads in `decideOnCurrentPlaybackMode`,
///        `setupPlayback` and `setupPlaybackUsingInternalClock`): the arranger plays the arrangement; a clip screen
///        the current clip's; any other root, or none, the session; the arranger, its automation view and the
///        performance view entered from it show the arrangement's timeline. Sent wherever the root changes.
void send_play_target();
/// @brief A held SAVE or LOAD used up: no mode left on, and the held button's LED off.
void end_save_load_hold();
/// @brief A held SAVE used up: no mode left on, and SAVE's LED off.
void end_save_hold();
/// @return Whether the current UI is a clip screen (`getCurrentUI()->toClipMinder()`): an audition names its note
///         only over one.
[[nodiscard]] bool clip_minder_current();
/// @return Whether the current UI is the instrument clip view itself, no screen over it: the drum creator opens only
///         then.
[[nodiscard]] bool clip_view_current();
/// @return Whether the current UI shows a kit's drum selection, so a change moves the knobs to it: the instrument
///         clip view, the automation view or the keyboard.
[[nodiscard]] bool clip_screen_current();
/// @brief A clip root has regained focus: a chromatic MIDI-transpose clip leaves scale mode, as `main` did when the
///        root was idle (no UI mode on, and the root a clip view or the keyboard) and neither a count-in nor a stem
///        export held its own mode.
void exit_midi_transpose_scale_mode_if_idle();
/// @return Whether the root view on screen is the song view.
[[nodiscard]] bool root_is_session_view();
/// @return Whether the root view on screen is the song view or the arranger: where a kit without affect-entire hands
///         the knobs the kit, not its selected row (`TimelineCounter::getActiveModOwner`).
[[nodiscard]] bool root_is_song_or_arranger();
/// @return Whether a connected controller's colours follow the current clip now: no mode is on (nor a count-in or a
///         stem export), or learn is, or a clip is pressed in the song view. A hook that recolours a Lumi Keys asks it
///         at the moment it fires.
[[nodiscard]] bool device_colours_follow_clip();
/// @return Whether a gold knob's indicator blinks (`indicator_leds::isKnobIndicatorBlinking`): the automation editor's
///         indicators are left alone while one does.
[[nodiscard]] bool knob_indicator_blinking();
/// @return Whether the automation view is the root UI.
[[nodiscard]] bool automation_root_current();
/// @return Whether the performance view is the root UI.
[[nodiscard]] bool performance_root_current();

} // namespace deluge::gui::ui
