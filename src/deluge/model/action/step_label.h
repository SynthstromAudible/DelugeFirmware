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

namespace deluge::model {

/// @brief The frontend's record of a step's kind, keyed by its StepId: what the UI calls a step, given by the caller
///        that commits it. The history's API (commands) holds no kind; the caller's gate is asked with this label
///        before the write (ActionLogger::may_open_step), and once committed the label is recorded against the
///        step's id (label_step) — today as the step's Action::type, until the step views keep it (step 4a).
struct StepLabel {
	/// What the step is, for the gates that key on it (the RECORD bypass, joins by unconverted code, navigation).
	ActionType type;
	/// Whether a menu opened it: a step may open from a menu only when the gate allows it there.
	bool from_menu = false;
};

} // namespace deluge::model
