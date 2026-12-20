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
#include "libdeluge/control_surface.h"
import std.compat;

import deluge.ui.gfx.color;

#define FLASH_CURSOR_FAST 0
#define FLASH_CURSOR_OFF 1
#define FLASH_CURSOR_SLOW 2

namespace PadLEDs {
extern deluge::ui::gfx::Color image[kDisplayHeight][kDisplayWidth + kSideBarWidth];          // 255 = full brightness
extern uint8_t occupancyMask[kDisplayHeight][kDisplayWidth + kSideBarWidth];                 // 64 = full occupancy
extern deluge::ui::gfx::Color imageStore[kDisplayHeight * 2][kDisplayWidth + kSideBarWidth]; // 255 = full brightness
extern uint8_t occupancyMaskStore[kDisplayHeight * 2][kDisplayWidth + kSideBarWidth];        // 64 = full occupancy

extern bool renderingLock;
extern uint8_t flashCursor;

void init();
void sortLedsForCol(int32_t x);
void set(Cartesian pad, deluge::ui::gfx::Color colour);
void clearAllPadsWithoutSending();
void clearMainPadsWithoutSending();
void clearColumnWithoutSending(int32_t x);

void sendOutMainPadColours();
void sendOutMainPadColoursSoon();
void sendOutMainPadColoursForColumn(int32_t x);
void sendOutSidebarColours();
void sendOutSidebarColoursSoon();

void skipGreyoutFade();
void reassessGreyout(bool doInstantly = false);
void doGreyoutInstantly();

void setRefreshTime(int32_t newTime);
void changeRefreshTime(int32_t offset);
void changeDimmerInterval(int32_t offset);
void setDimmerInterval(int32_t newInterval);
void setBrightnessLevel(uint8_t level);

deluge::ui::gfx::Color prepareColour(int32_t x, int32_t y, deluge::ui::gfx::Color colourSource);
/// Sync one row's sidebar occupancy to its colours. Sidebars can legitimately contain black pads, and transition
/// blending treats an occupied-but-black pad as real content, so mark those empty instead.
void refreshSidebarOccupancy(deluge::ui::gfx::Color rowImage[], uint8_t rowOccupancyMask[]);
void clearTickSquares(bool shouldSend = true);
void setTickSquares(const uint8_t* squares, const uint8_t* colours);
void clearSideBar();

void setGreyoutAmount(float newAmount);

static inline void flashMainPad(int32_t x, int32_t y, int32_t colour = 0) {
	auto idx = y + (x * kDisplayHeight);
	if (colour > 0) {
		deluge_control_flash_pad_colour(idx, colour);
		return;
	}
	deluge_control_flash_pad(idx);
}

void setTimerForSoon();
bool shouldNotRenderDuringTimerRoutine();

void timerRoutine();

} // namespace PadLEDs
