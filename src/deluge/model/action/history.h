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

#include "modulation/action/action_type.h"

import std.compat;
import deluge.commands.history;

namespace deluge::model {

/// @return The app's undo history, over the action logger's steps (LoggerSteps). Interaction tier only.
[[nodiscard]] commands::History& history();

/// @brief The frontend's name for step @p step, given once it is committed: its kind, which commands does not hold.
void label_step(commands::StepId step, ActionType type) noexcept;

} // namespace deluge::model
