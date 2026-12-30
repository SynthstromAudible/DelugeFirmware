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

#include "model/action/history.h"

#include "model/action/action_logger.h"
#include "model/action/logger_steps.h"
#include "modulation/action/action_type.h"

import std.compat;
import deluge.commands.history;

namespace deluge::model {

commands::History& history() {
	// Constant-initialised: no guard on each call, and alive past every static a dynamic initialiser made (a held
	// track's moves end their run on it at exit)
	static constinit LoggerSteps steps;
	static constinit commands::History held{steps};
	return held;
}

void label_step(commands::StepId step, ActionType type) noexcept {
	actionLogger.label_step(step, type);
}

} // namespace deluge::model
