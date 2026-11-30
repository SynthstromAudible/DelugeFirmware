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

#include <optional>

#include <cstdint>

class Clip;

class ActionClipState {
public:
	ActionClipState();
	virtual ~ActionClipState();
	void grabFromClip(Clip* thisClip);

	int32_t yScrollSessionView[2]{};
	// uint8_t modKnobMode;
	bool affectEntire{};
	bool wrapEditing{};
	uint32_t wrapEditLevel{};
	/// The kit's selected row, by its drum's id: it names the same row after the kit's rows move. None for no row.
	std::optional<uint32_t> selected_drum;
};
