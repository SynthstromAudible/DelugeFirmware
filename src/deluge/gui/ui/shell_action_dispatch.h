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
/// @brief The guest's settings applications -- what a settings write main reads live needs of the guest -- and the
///        menu's close from outside it.
///
/// In `gui/ui/` because each names what `src/ui/scenes` may not (`scenes-includes-outside`, `scripts/layers.toml`):
/// the guest, main's canvas and screensaver, the flash storage.

import std;

namespace deluge::gui::ui {

/// @brief Take the menu off the guest's stack and let `ShellHostUI::timerCallback` close the guest itself, as the
///        menu's own root-Back does (`SoundEditor::exitCompletely`).
void closePortedMenu();

/// @brief `SoundEditor::exitCompletely`'s settings arm (`origin/main:src/deluge/gui/ui/sound_editor.cpp`): when the
///        menu's root is the settings menu, save the settings, the MIDI devices, the community features and the
///        MIDI-follow defaults, behind main's "Saving settings" animation. The guest's close path calls it.
void saveSettingsBeforeClose();

/// @return Whether a stem export is rendering offline: the sample clock the UI timers run on then moves only as fast as
///         the export renders, and hardly at all while it waits on the card.
[[nodiscard]] bool stemExportRendersOffline();

/// @brief What the host inhibits the screensaver for, beyond the shell's own working animation: a permanent-looking
///        popup is up, or a stem export is running (`Screensaver::timerEvent`'s inhibitors). The guest hands it to the
///        shell before every tick.
bool hostInhibitsScreensaver();

/// @brief Restyle the guest's panels from `FlashStorage::accessibilityMenuHighlighting`, which legacy's renderers read
///        live (`HorizontalMenu::renderMenuItems` in `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`): at
///        boot once the settings are read, and after every write of it.
void pushShellHighlighting();

/// @brief Apply the RoundedCorners community feature to main's canvas (`Canvas::roundedCornersEnabled`, which its
///        rounded primitives read) and to the guest's panels: once the card's settings are read, and after every write
///        of it.
void pushShellRoundedCorners();

/// @brief After a flash, community-features or full reset, give the open guest every reset setting main reads live: the
///        menu highlighting, the screensaver's timing (which also re-arms legacy's screensaver, as
///        `Screensaver::settingsChanged` does), sticky shift and horizontal menus. Rounded corners and pad
///        brightness are left as they are, stale until the next boot, as main leaves its own copies.
void reapplyLiveSettingsAfterReset();

} // namespace deluge::gui::ui
