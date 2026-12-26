/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
import std.compat;

class AudioClip;

class MatrixDriver {
public:
	MatrixDriver();

	bool isPadPressed(int32_t x, int32_t y);

	ActionResult padAction(int32_t x, int32_t y, int32_t velocity);

	void noPressesHappening();

	/// @brief Keep what is held as a board pad event says, for legacy's readers of it (`isPadPressed`), without
	///        handing it to a UI: the board's input goes to the shell.
	/// @param x, y The pad. @param velocity 0 for a release.
	void noteBoardPad(int32_t x, int32_t y, int32_t velocity);
	/// @brief The board reports nothing held: neither is any pad here.
	void noteNoPresses();

	bool padStates[kDisplayWidth + kSideBarWidth][kDisplayHeight]{};
};

extern char* matrixDriverDisplayWritePos;

extern MatrixDriver matrixDriver;
