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
/// @brief The keyboard view: `KeyboardScene` as a legacy root view, hosted on the shared shell, and what the code
///        outside the view asks of it.

#include "gui/ui/shell_root_view.h"

#include <cstdint>

namespace deluge::ui::scenes::keyboard {
class KeyboardScene;
}
class Instrument;

/// @brief The keyboard scene as a root view. Until the flip legacy's `keyboardScreen` is the view the firmware roots;
///        this instance is the one the specs drive.
extern deluge::gui::ui::ShellRootView<deluge::ui::scenes::keyboard::KeyboardScene> keyboardSceneView;

/// @name What the code outside the view asks of it while it is the root (legacy's `KeyboardScreen` members). Each does
///       nothing under any other root.
/// @{
/// @brief Let go of every held pad, ending its notes (`exitAuditionMode`).
void keyboardExitAuditionMode();
/// @brief The song's scale or root changed under the view (`onScaleChanged`).
void keyboardScaleChanged();
/// @brief The clip's kind may have changed: a layout it can show (`completeLayoutRefresh`).
void keyboardLayoutRefresh();
/// @brief The clip's instrument changed: the DX column follows a DX7 synth (`checkNewInstrument`).
void keyboardInstrumentChanged(Instrument* instrument);
/// @brief Column @p x's held top pad does nothing more until released (`killColumnSwitchKey`).
void keyboardKillColumnSwitchKey(int32_t x);
/// @brief The view opened behind something else (`openedInBackground`).
void keyboardOpenedInBackground();
/// @}
