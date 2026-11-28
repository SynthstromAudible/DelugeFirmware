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

#include "gui/colour/colour.h"
#include "model/positionable.h"
#include "project/topology/ids.h"

#include <cstdint>
#include <optional>

class InstrumentClip;
class Action;
class Output;
class Clip;

class ClipInstance : public Positionable {
public:
	/// A clip instance is part of the song's topology: its vector's edits report as topology edits.
	static constexpr bool kTopologyElement = true;

	ClipInstance();
	RGB getColour();
	void change(Action* action, Output* output, int32_t newPos, int32_t newLength, Clip* newClip);

	int32_t length{};
	Clip* clip{};
	/// Its durable id, once the model has minted one; not saved.
	std::optional<deluge::project::InstanceId> id;
};
