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
/// @brief A held SAVE or LOAD used up: no mode left on, and the held button's LED off.
void end_save_load_hold();
/// @brief A held SAVE used up: no mode left on, and SAVE's LED off.
void end_save_hold();
/// @return Whether the current UI is a clip screen (`getCurrentUI()->toClipMinder()`): an audition names its note
///         only over one.
[[nodiscard]] bool clip_minder_current();

} // namespace deluge::gui::ui
