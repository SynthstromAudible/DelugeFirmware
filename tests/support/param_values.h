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

#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/players/playing_value.h"

#include <cstdint>

/// Test setup: a lane's value written as the model's base, which every reader of a set no player plays takes, and as
/// its manager's cursor, which the engine still writes until P5-4a2c2b.
inline void setValueForTest(ParamSet& set, int32_t p, int32_t value) {
	set.params[p].setPlayed(value);
	set.docForParam(p)->current_value = value;
}

/// @copydoc setValueForTest(ParamSet&, int32_t, int32_t)
inline void setValueForTest(PatchCableSet& set, int32_t c, int32_t value) {
	set.patchCables[c].param.setPlayed(value);
	set.docForParam(c)->current_value = value;
}

/// What cable @p cable of @p set plays: its player's value where one plays the set, else its model's.
inline int32_t cableValueForTest(const PatchCableSet& set, const PatchCable& cable) {
	return deluge::players::shownValue(set, PatchCableSet::getParamId(cable.destination, cable.from));
}
