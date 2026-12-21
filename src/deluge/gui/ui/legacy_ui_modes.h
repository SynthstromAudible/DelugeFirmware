#pragma once

/// @file
/// @brief The legacy UI modes the shell-host adapters publish for the legacy readers that still ask
///        (`isUIModeActive` in the roots, the action logger, the guest's gates). One writer per mode, here; step A
///        deletes this file with `currentUIMode`.

import std.compat;

namespace deluge::gui::ui {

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
/// @return Whether a gold knob's indicator blinks (`indicator_leds::isKnobIndicatorBlinking`): the automation editor's
///         indicators are left alone while one does.
[[nodiscard]] bool knob_indicator_blinking();
/// @return Whether the automation view is the root UI.
[[nodiscard]] bool automation_root_current();
/// @return Whether the performance view is the root UI.
[[nodiscard]] bool performance_root_current();

} // namespace deluge::gui::ui
