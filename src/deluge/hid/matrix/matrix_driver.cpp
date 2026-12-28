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

#include "hid/matrix/matrix_driver.h"
#include "board_layout.hpp"
#include "hid/hid_log.h" // IWYU pragma: keep — the ENABLE_MATRIX_DEBUG lines log on its channel
#include "hid/led/pad_leds.h"
import std.compat;

#if ENABLE_MATRIX_DEBUG
using namespace deluge::log::literals;
#endif

MatrixDriver matrixDriver{};

MatrixDriver::MatrixDriver() {
	PadLEDs::init();
}

void MatrixDriver::noteBoardPad(int32_t x, int32_t y, int32_t velocity) {
	if (x < 0 || x >= kDisplayWidth + kSideBarWidth || y < 0 || y >= kDisplayHeight) {
		return;
	}
	padStates[x][y] = velocity != 0;
}

void MatrixDriver::noteNoPresses() {
	for (auto& column : padStates) {
		std::ranges::fill(column, false);
	}
}

bool MatrixDriver::isPadPressed(int32_t x, int32_t y) {
	// Callers pass derived/sentinel coordinates (e.g. gridFirstPressedX == -1 when no pad is held), so an out-of-range
	// pad is simply "not pressed" rather than an out-of-bounds read.
	if (x < 0 || x >= kDisplayWidth + kSideBarWidth || y < 0 || y >= kDisplayHeight) {
		return false;
	}
	return padStates[x][y];
}
