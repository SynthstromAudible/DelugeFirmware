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

#include "model/edits/midi_cc_model.h"
#include "project/param_address.h"

namespace deluge::edits {

/// @brief Record @p edit, a CC change of the MIDI clip at @p owner, into the open Action (opening a parameter
/// change's where none is open), so a write and the CC it made undo as one step.
void recordCcEdit(const project::ParamAddress& owner, CcEdit edit);

} // namespace deluge::edits
