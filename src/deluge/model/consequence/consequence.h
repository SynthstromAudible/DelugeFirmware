/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"
#include <cstdint>

class InstrumentClip;
class Song;
class ModelStack;
class PatchingReservation;

class Consequence {
public:
	enum {
		CLIP_LENGTH = 1,
		CLIP_BEGIN_LINEAR_RECORD = 2,
		PARAM_CHANGE = 3,
		NOTE_ARRAY_CHANGE = 4,
		CLIP_VALUE_CHANGE = 5,
		RESET_PARAM_ENTRY = 6,
		PRESET_PARAM_CHANGE = 7,
	};

	Consequence();
	virtual ~Consequence();

	virtual void prepareForDestruction(int32_t whichQueueActionIn, Song* song) {}
	virtual Error revert(TimeType time, ModelStack* modelStack) = 0;
	// Once every consequence of its action has reverted in that direction, e.g. to update state derived from several
	// of them, as the tempo clock is from the tempo's value and curve.
	virtual void actionReverted(TimeType /*time*/, ModelStack* /*modelStack*/) {}
	// Called for every consequence of an action before any reverts: reserves the patching of each patch cable set
	// the revert will add a route to or delete one from, so no revert of the action fails midway for that memory.
	// TOO_MANY_PATCH_CABLES without a cable slot for a route it restores, and INSUFFICIENT_RAM without the memory.
	virtual Error reservePatching(TimeType /*time*/, ModelStack* /*modelStack*/, PatchingReservation& /*reservation*/) {
		return Error::NONE;
	}
	Consequence* next;
	uint8_t type;
};
