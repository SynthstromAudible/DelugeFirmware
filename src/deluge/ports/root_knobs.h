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
/// @brief The root views' gold knobs and mod buttons, over the knobs the menu shell shares.
///
/// The decisions are `ModKnobs`' (the shell's service, `sharedModKnobs()`); what they show goes to the shell (its
/// notices, popups and knob indicators) and the root view. This header names no port type, so the views include it.

#include "project/param_address.h"

import std.compat;

import deluge.ui.gfx.color;

namespace deluge::ui::scenes::services {
class KnobPresentation;
} // namespace deluge::ui::scenes::services

/// @brief The root views' gold knobs and mod buttons: `UI`'s base hooks forward here.
namespace deluge::gui::ui::root_knobs {

/// @brief What the knobs show through over a root view: the shell's notices, popups and knob indicators, and the root
///        view.
[[nodiscard]] deluge::ui::scenes::services::KnobPresentation& presentation();

/// @brief A gold-knob turn over a root view (accelerated by `interpretEncoders`).
/// @param knob   0 for the lower knob, 1 for the upper.
/// @param offset The accelerated detents.
void turn(int32_t knob, int32_t offset);
/// @brief A gold-knob push over a root view.
/// @param knob 0 for the lower knob, 1 for the upper.
/// @param on   Press or release.
void push(uint8_t knob, bool on);
/// @brief A mod button over a root view.
/// @param button 0..7.
/// @param on     Press or release.
void mod_button(uint8_t button, bool on);
/// @brief Both knob indicators from the knobs' focus (main's `View::setKnobIndicatorLevels`); in the automation editor,
///        its screen redrawn instead, and nothing with no root view.
void refresh_indicators();
/// @brief The address knob @p knob turns, if any: a param its owner holds, or a cable (clip view's automation copy
///        and paste).
/// @param knob 0 for the lower knob, 1 for the upper.
/// @return The address; none with no focus, for a knob on a setting or on nothing, or for a MIDI lane not made yet.
[[nodiscard]] std::optional<deluge::project::ParamAddress> knob_address(int32_t knob);

/// @return Whether either knob's indicator is inside its centre flash (`ModKnobs::indicator_blinking`).
[[nodiscard]] bool indicator_blinking();

} // namespace deluge::gui::ui::root_knobs
