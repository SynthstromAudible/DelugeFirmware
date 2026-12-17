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

/// @file
/// @brief An audio clip's sidebar. See `audio_clip_sidebar.h`.

#include "gui/views/audio_clip_sidebar.h"

#include "board_layout.hpp"
#include "gui/ui/shell_host/session_macros.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "ui/gfx/grid/palette.h"
#include "ui/gfx/grid/rgb.h"

#include <algorithm>
#include <cstdint>

bool renderAudioClipSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                            uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	(void)whichRows;
	if (!image) {
		return true;
	}

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return true;
	}

	int32_t macroColumn = kDisplayWidth;
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		RGB* const start = &image[y][kDisplayWidth];
		std::fill(start, start + kSideBarWidth, deluge::gui::colours::black);

		if (isUIModeActive(UI_MODE_HOLDING_SONG_BUTTON)) {
			// main's `View::renderMacros` with no slot selected: the macro's colour, and the pad marked occupied.
			image[y][macroColumn] = deluge::gui::shell_host::session_macro_pad(
			    static_cast<uint8_t>(y), matrixDriver.isPadPressed(macroColumn, y));
			if (occupancyMask) {
				occupancyMask[y][macroColumn] = true;
			}
		}

		if (occupancyMask) {
			PadLEDs::refreshSidebarOccupancy(image[y], occupancyMask[y]);
		}
	}
	return true;
}
