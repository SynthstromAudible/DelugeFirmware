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

#include "hid/led/pad_leds.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "board_config.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/colour/pad_colour.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/clip_transition_running.h"
#include "processing/engines/audio_engine.h"
#include "storage/flash_storage.h"

import std.compat;

#include "libdeluge/control_surface.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.base.text.number_format;

using deluge::ui::gfx::Color;
namespace colors = deluge::ui::gfx::colors;

using namespace deluge;

namespace PadLEDs {
Color image[kDisplayHeight][kDisplayWidth + kSideBarWidth];                    // 255 = full brightness
uint8_t occupancyMask[kDisplayHeight][kDisplayWidth + kSideBarWidth];          // 64 = full occupancy
Color imageStore[kDisplayHeight * 2][kDisplayWidth + kSideBarWidth];           // 255 = full brightness
uint8_t occupancyMaskStore[kDisplayHeight * 2][kDisplayWidth + kSideBarWidth]; // 64 = full occupancy

int32_t greyProportion;
int8_t greyoutChangeDirection;
unsigned long greyoutChangeStartTime;

bool needToSendOutMainPadColours;
bool needToSendOutSidebarColours;

uint8_t flashCursor;

uint8_t slowFlashSquares[kDisplayHeight];
uint8_t slowFlashColours[kDisplayHeight];

bool renderingLock;

uint32_t greyoutCols;
uint32_t greyoutRows;

void init() {
	memset(slowFlashSquares, 255, sizeof(slowFlashSquares));
}

bool shouldNotRenderDuringTimerRoutine() {
	return (renderingLock || currentUIMode == UI_MODE_EXPLODE_ANIMATION || currentUIMode == UI_MODE_IMPLODE_ANIMATION
	        || currentUIMode == UI_MODE_ANIMATION_FADE || currentUIMode == UI_MODE_HORIZONTAL_ZOOM
	        || currentUIMode == UI_MODE_HORIZONTAL_SCROLL || currentUIMode == UI_MODE_INSTRUMENT_CLIP_EXPANDING
	        || currentUIMode == UI_MODE_INSTRUMENT_CLIP_COLLAPSING
	        || currentUIMode == UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING);
}

void clearTickSquares(bool shouldSend) {
	deluge::base::notify::raise(deluge::base::notify::Dirty::TickSquares);

	uint32_t colsToSend = 0;

	if (flashCursor == FLASH_CURSOR_SLOW && !shouldNotRenderDuringTimerRoutine()) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {

			if (slowFlashSquares[y] != 255) {
				colsToSend |= (1 << (slowFlashSquares[y] >> 1));
			}
		}
	}

	memset(slowFlashSquares, 255, sizeof(slowFlashSquares));

	if (shouldSend && flashCursor == FLASH_CURSOR_SLOW && !shouldNotRenderDuringTimerRoutine()) {
		if (colsToSend) {
			for (int32_t x = 0; x < 8; x++) {
				if (colsToSend & (1 << x)) {
					if (deluge_control_pad_output_space() <= kNumBytesInColUpdateMessage) {
						// Cursor state has already changed; retry any unsent columns later.
						sendOutMainPadColoursSoon();
						break;
					}

					sortLedsForCol(x << 1);
				}
			}
			deluge_control_flush();
		}
	}
}

void setTickSquares(const uint8_t* squares, const uint8_t* colours) {

	uint32_t colsToSend = 0;

	if (flashCursor == FLASH_CURSOR_SLOW) {
		if (!shouldNotRenderDuringTimerRoutine()) {
			for (int32_t y = 0; y < kDisplayHeight; y++) {
				if (squares[y] != slowFlashSquares[y] || colours[y] != slowFlashColours[y]) {

					// Remember to update the new column
					if (squares[y] != 255) {
						colsToSend |= (1 << (squares[y] >> 1));
					}

					// And the old column
					if (slowFlashSquares[y] != 255) {
						colsToSend |= (1 << (slowFlashSquares[y] >> 1));
					}
				}
			}
		}
	}
	else if (flashCursor == FLASH_CURSOR_FAST) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			if (squares[y] != slowFlashSquares[y] && squares[y] != 255) {

				int32_t colour = 0;
				if (colours[y] == 1) { // "Muted" colour
					Color mutedColour = deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_MUTED);
					auto transform = [](uint8_t& channel, size_t idx) {
						if (channel >= 64) {
							channel += (1 << idx);
						}
					};

					transform(mutedColour.r, 0);
					transform(mutedColour.g, 1);
					transform(mutedColour.b, 2);
				}
				else if (colours[y] == 2) { // Red
					colour = 0b00000001;
				}

				PadLEDs::flashMainPad(squares[y], y, colour);
			}
		}
	}

	memcpy(slowFlashSquares, squares, kDisplayHeight);
	memcpy(slowFlashColours, colours, kDisplayHeight);

	if (flashCursor == FLASH_CURSOR_SLOW && !shouldNotRenderDuringTimerRoutine()) {
		// Actually send everything, if there was a change
		if (colsToSend) {
			for (int32_t x = 0; x < 8; x++) {
				if (colsToSend & (1 << x)) {
					if (deluge_control_pad_output_space() <= kNumBytesInColUpdateMessage) {
						// Cursor state has already changed; retry any unsent columns later.
						sendOutMainPadColoursSoon();
						break;
					}
					sortLedsForCol(x << 1);
				}
			}
			deluge_control_flush();
		}
	}
}

void clearAllPadsWithoutSending() {
	memset(image, 0, sizeof(image));
}

void clearMainPadsWithoutSending() {
	for (auto& y : image) {
		std::fill(&y[0], &y[kDisplayWidth], colors::black);
	}
}

void clearColumnWithoutSending(int32_t x) {
	for (auto& y : image) {
		y[x] = colors::black;
	}
}

Color prepareColour(int32_t x, int32_t y, Color colourSource);

// You'll want to call uartFlushToPICIfNotSending() after this
void sortLedsForCol(int32_t x) {
	AudioEngine::logAction("MatrixDriver::sortLedsForCol");

	x &= 0b11111110;

	std::array<Color, kDisplayHeight * 2> doubleColumn{};
	size_t total = 0;
	for (size_t y = 0; y < kDisplayHeight; y++) {
		doubleColumn[total++] = prepareColour(x, y, image[y][x]);
	}
	for (size_t y = 0; y < kDisplayHeight; y++) {
		doubleColumn[total++] = prepareColour(x + 1, y, image[y][x + 1]);
	}
	deluge_control_set_pad_columns((x >> 1), reinterpret_cast<const DelugeColour*>(doubleColumn.data()),
	                               doubleColumn.size());
}

const Color flashColours[3] = {
    {130, 120, 130},
    colors::muted, // Not used anymore
    colors::red,
};

Color prepareColour(int32_t x, int32_t y, Color colourSource) {
	if (flashCursor == FLASH_CURSOR_SLOW && slowFlashSquares[y] == x && currentUIMode != UI_MODE_HORIZONTAL_SCROLL) {
		if (slowFlashColours[y] == 1) { // If it's to be the "muted" colour, get that
			colourSource = deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_MUTED);
		}
		else { // Otherwise, pull from a referenced table line
			colourSource = flashColours[slowFlashColours[y]];
		}
	}

	if ((greyoutRows || greyoutCols)
	    && ((greyoutRows & (1 << y)) || (greyoutCols & (1 << (kDisplayWidth + kSideBarWidth - 1 - x))))) {
		return colourSource.grey_out(greyProportion);
	}
	return colourSource;
}

void set(Cartesian pad, Color colour) {
	image[pad.y][pad.x] = colour;
}

void writeToSideBar(uint8_t sideBarX, uint8_t yDisplay, uint8_t red, uint8_t green, uint8_t blue) {
	image[yDisplay][sideBarX + kDisplayWidth] = Color(red, green, blue);
}

void refreshSidebarOccupancy(Color rowImage[], uint8_t rowOccupancyMask[]) {
	for (int32_t x = kDisplayWidth; x < kDisplayWidth + kSideBarWidth; x++) {
		rowOccupancyMask[x] = (rowImage[x] == colors::black) ? 0 : 64;
	}
}

void reassessGreyout(bool doInstantly) {
	auto [newCols, newRows] = getUIGreyoutColsAndRows();

	// If same as before, get out
	if (newCols == greyoutCols && newRows == greyoutRows) {
		return;
	}

	bool anythingBefore = (greyoutCols || greyoutRows);
	bool anythingNow = (newCols || newRows);

	bool anythingBoth = (anythingBefore && anythingNow);

	if (anythingNow) {
		greyoutCols = newCols;
		greyoutRows = newRows;
	}

	if (doInstantly || anythingBoth) {
		setGreyoutAmount(1);
		sendOutMainPadColoursSoon();
		sendOutSidebarColoursSoon();
	}
	else {
		greyoutChangeStartTime = AudioEngine::audioSampleTimer;
		greyoutChangeDirection = anythingNow ? 1 : -1;
		uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, UI_MS_PER_REFRESH);
	}
}

void skipGreyoutFade() {

	if (greyoutChangeDirection > 0) {
		setGreyoutAmount(1);
	}
	else if (greyoutChangeDirection < 0) {
		setGreyoutAmount(0);
		greyoutCols = 0;
		greyoutRows = 0;
	}

	greyoutChangeDirection = 0;
}

void doGreyoutInstantly() {
	greyoutChangeDirection = 0;
	greyoutCols = 0xFFFFFFFF;
	greyoutRows = 0xFFFFFFFF;

	setGreyoutAmount(1);
}

void setGreyoutAmount(float newAmount) {
	greyProportion = newAmount * 6500000;
}

int32_t refreshTime = 23;
int32_t dimmerInterval = 0;

void setBrightnessLevel(uint8_t offset) {
	return setDimmerInterval(kMaxLedBrightness - offset);
}

void setRefreshTime(int32_t newTime) {
	deluge_control_set_refresh_time(newTime);
	refreshTime = newTime;
}

void changeRefreshTime(int32_t offset) {
	int32_t newTime = refreshTime + offset;
	if (newTime > 255 || newTime < 1) {
		return;
	}
	setRefreshTime(newTime);
	char buffer[12];
	deluge::base::text::format_int(buffer, refreshTime);
	(void)deluge::base::notify::notice_popup(buffer, 0, false);
}

void changeDimmerInterval(int32_t offset) {
	int32_t newInterval = dimmerInterval - offset;
	if (newInterval > 25 || newInterval < 0) {}
	else {
		setDimmerInterval(newInterval);
	}

	char text[20];
	strcpy(text, "Brightness: ");
	char* pos = strchr(text, 0);
	deluge::base::text::format_int(std::span<char>{text}.subspan(static_cast<size_t>(pos - text)), (25 - dimmerInterval)
	                                                                                                   << 2);
	pos = strchr(text, 0);
	*(pos++) = '%';
	*pos = 0;
	(void)deluge::base::notify::notice_popup(text, 0, false);
}

void setDimmerInterval(int32_t newInterval) {
	// Uart::print("dimmerInterval: ");
	// Uart::println(newInterval);
	dimmerInterval = newInterval;

	int32_t newRefreshTime = 23 - newInterval;
	while (newRefreshTime < 8) {
		newRefreshTime++;
		newInterval *= 1.2; // (From Roha, Nov 2023) Hmm, not sure why this was necessary...
	}

	// Uart::print("newInterval: ");
	// Uart::println(newInterval);

	setRefreshTime(newRefreshTime);
	deluge_control_set_dimmer_interval(newInterval);
}

void timerRoutine() {
	// If output buffer is too full, come back in a little while instead
	if (deluge_control_pad_output_space() <= kNumBytesInMainPadRedraw + kNumBytesInSidebarRedraw) {
		setTimerForSoon();
		return;
	}

	// The greyout waits while the shell plays a clip transition, which draws the pads on its own tick.
	if (!deluge::gui::clip_transition_running()) {
		if (greyoutChangeDirection != 0) {
			float amountDone = (float)(AudioEngine::audioSampleTimer - greyoutChangeStartTime) / kGreyoutSpeed;
			if (greyoutChangeDirection > 0) {
				if (amountDone > 1) {
					greyoutChangeDirection = 0;
					setGreyoutAmount(1);
				}
				else {
					setGreyoutAmount(amountDone);
					uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, UI_MS_PER_REFRESH);
				}
			}
			else {
				// If we've finished exiting greyout mode
				if (amountDone > 1) {
					greyoutChangeDirection = 0;
					greyoutCols = 0;
					greyoutRows = 0;
				}
				else {
					setGreyoutAmount(1 - amountDone);
					uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, UI_MS_PER_REFRESH);
				}
			}
			needToSendOutMainPadColours = needToSendOutSidebarColours = true;
		}
	}

	if (needToSendOutMainPadColours) {
		sendOutMainPadColours();
	}
	if (needToSendOutSidebarColours) {
		sendOutSidebarColours();
	}
}

void sendOutMainPadColours() {
	AudioEngine::logAction("sendOutMainPadColours 1");
	if (deluge_control_pad_output_space() <= kNumBytesInMainPadRedraw) {
		sendOutMainPadColoursSoon();
		return;
	}

	for (int32_t col = 0; col < kDisplayWidth; col++) {
		if (col & 1) {
			sortLedsForCol(col - 1);
		}
	}

	deluge_control_flush();

	needToSendOutMainPadColours = false;

	AudioEngine::logAction("sendOutMainPadColours 2");
}

// Sends just the pair of columns holding column x, when nothing else on the grid has changed: an eighth of the bytes of
// sendOutMainPadColours() (main #5385). Anything already waiting to go out still goes with the next full send.
void sendOutMainPadColoursForColumn(int32_t x) {
	if (x < 0 || x >= kDisplayWidth || deluge_control_pad_output_space() <= kNumBytesInColUpdateMessage) {
		sendOutMainPadColoursSoon();
		return;
	}
	sortLedsForCol(x);
	deluge_control_flush();
}

void sendOutMainPadColoursSoon() {
	needToSendOutMainPadColours = true;
	setTimerForSoon();
}

void sendOutSidebarColours() {

	if (deluge_control_pad_output_space() <= kNumBytesInSidebarRedraw) {
		sendOutSidebarColoursSoon();
		return;
	}

	sortLedsForCol(kDisplayWidth);

	deluge_control_flush();

	needToSendOutSidebarColours = false;
}

void sendOutSidebarColoursSoon() {
	needToSendOutSidebarColours = true;
	setTimerForSoon();
}

void setTimerForSoon() {
	if (!uiTimerManager.isTimerSet(TimerName::MATRIX_DRIVER)) {
		uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, 20);
	}
}

} // namespace PadLEDs
