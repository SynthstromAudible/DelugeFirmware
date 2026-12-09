/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include <cstdint>
#include <type_traits>

class Clip;

// What an Action keeps of each clip's view. The action logger constructs an action's states in memory it allocates
// and frees without destroying them, so this has nothing to construct or destroy, and nothing virtual.
class ActionClipState {
public:
	void grabFromClip(Clip* thisClip);

	int32_t yScrollSessionView[2];
	// uint8_t modKnobMode;
	bool affectEntire;
	bool wrapEditing;
	uint32_t wrapEditLevel;
	int32_t selectedDrumIndex; // -1 means none
};

static_assert(std::is_aggregate_v<ActionClipState>);
static_assert(std::is_trivially_default_constructible_v<ActionClipState>);
static_assert(std::is_trivially_destructible_v<ActionClipState>);
