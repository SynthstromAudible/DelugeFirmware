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
/// @brief The guest's settings applications: what a settings write main reads live needs of the guest.
///
/// In `ports/` because each names what `src/ui/scenes` may not (`scenes-includes-outside`, `scripts/layers.toml`):
/// the guest, main's canvas and screensaver, the flash storage.

import std;

namespace deluge::gui::ui {

/// @return Whether the menu closing is the settings menu, which `SoundEditor::exitCompletely`'s settings arm
///         (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) saves on: the guest's close path asks it.
[[nodiscard]] bool settingsMenuClosing();

/// @brief Save the settings, the MIDI devices, the community features and the MIDI-follow defaults. The guest's close
///        path calls it when `settingsMenuClosing`, behind main's "Saving settings" animation.
void saveSettings();

/// @return Whether a stem export is rendering offline: the sample clock the UI timers run on then moves only as fast as
///         the export renders, and hardly at all while it waits on the card.
[[nodiscard]] bool stemExportRendersOffline();

/// @brief What the host inhibits the screensaver for, beyond the shell's own working animation: a stem export is
///        running (`Screensaver::timerEvent`'s inhibitor, `origin/main:src/deluge/hid/display/screensaver.cpp`). The
///        guest hands it to the shell before every tick.
bool hostInhibitsScreensaver();

/// @brief Restyle the guest's panels from `FlashStorage::accessibilityMenuHighlighting`, which legacy's renderers read
///        live (`HorizontalMenu::renderMenuItems` in `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`): at
///        boot once the settings are read, and after every write of it.
void pushShellHighlighting();

/// @brief Apply the RoundedCorners community feature to the shell's panels: once the card's settings are read, and
///        after every write of it.
void pushShellRoundedCorners();

/// @brief Give the shell's screensaver the card's mode and timeout, as one idle time (none for OFF): at boot once the
///        settings are read, after a write of either, and after a settings reset.
void pushShellScreensaver();

/// @brief After a flash, community-features or full reset, give the open guest every reset setting main reads live: the
///        menu highlighting, the screensaver's timing, sticky shift and horizontal menus. Rounded corners and pad
///        brightness are left as they are, stale until the next boot, as main leaves its own copies.
void reapplyLiveSettingsAfterReset();

} // namespace deluge::gui::ui
