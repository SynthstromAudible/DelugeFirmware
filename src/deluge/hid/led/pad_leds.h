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

class UI;
class AudioClip;

namespace PadLEDs {
extern deluge::ui::gfx::Color image[kDisplayHeight][kDisplayWidth + kSideBarWidth];          // 255 = full brightness
extern uint8_t occupancyMask[kDisplayHeight][kDisplayWidth + kSideBarWidth];                 // 64 = full occupancy
extern deluge::ui::gfx::Color imageStore[kDisplayHeight * 2][kDisplayWidth + kSideBarWidth]; // 255 = full brightness
extern uint8_t occupancyMaskStore[kDisplayHeight * 2][kDisplayWidth + kSideBarWidth];        // 64 = full occupancy

extern bool transitionTakingPlaceOnRow[kDisplayHeight];

extern int32_t explodeAnimationYOriginBig;
extern int32_t explodeAnimationXStartBig;
extern int32_t explodeAnimationXWidthBig;

extern int8_t explodeAnimationDirection;
extern UI* explodeAnimationTargetUI;
extern bool renderingLock;
extern uint8_t flashCursor;

extern int16_t animatedRowGoingTo[];
extern int16_t animatedRowGoingFrom[];
extern uint8_t numAnimatedRows;

extern int32_t zoomPinSquare[kDisplayHeight];
extern bool zoomingIn;
extern int8_t zoomMagnitude;

void init();
void sortLedsForCol(int32_t x);
void set(Cartesian pad, deluge::ui::gfx::Color colour);
void renderInstrumentClipCollapseAnimation(int32_t xStart, int32_t xEnd, int32_t progress);
void renderClipExpandOrCollapse();
void renderNoteRowExpandOrCollapse();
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
void renderZoom();
void renderZoomWithProgress(int32_t inImageTimesBiggerThanNative, uint32_t inImageFadeAmount, uint8_t* innerImage,
                            uint8_t* outerImage, int32_t innerImageLeftEdge, int32_t outerImageLeftEdge,
                            int32_t innerImageRightEdge, int32_t outerImageRightEdge, int32_t innerImageTotalWidth,
                            int32_t outerImageTotalWidth);

namespace horizontal {
bool isSidebarScrolling();
void setupScroll(int8_t thisScrollDirection, uint8_t thisAreaToScroll, bool scrollIntoNothing = false,
                 int32_t numSquaresToScroll = kDisplayWidth);
void renderScroll();
} // namespace horizontal

namespace vertical {
void setupScroll(int8_t thisScrollDirection, bool scrollIntoNothing = false);
void renderScroll();

extern uint8_t squaresScrolled;
extern int8_t scrollDirection;
extern bool scrollingToNothing;
} // namespace vertical

deluge::ui::gfx::Color prepareColour(int32_t x, int32_t y, deluge::ui::gfx::Color colourSource);
/// Sync one row's sidebar occupancy to its colours. Sidebars can legitimately contain black pads, and transition
/// blending treats an occupied-but-black pad as real content, so mark those empty instead.
void refreshSidebarOccupancy(deluge::ui::gfx::Color rowImage[], uint8_t rowOccupancyMask[]);
/// Blank store rows 0 and kDisplayHeight + 1. Clip collapse and explode animations span kDisplayHeight + 2 rows, so
/// callers that can't fill the two offscreen rows with real content must clear them, or the animation drags in
/// whatever the previous transition left there.
void clearTransitionStoreOffScreenRows();
void clearTickSquares(bool shouldSend = true);
void setTickSquares(const uint8_t* squares, const uint8_t* colours);
void renderExplodeAnimation(int32_t explodedness, bool shouldSendOut = true);
void renderAudioClipExplodeAnimation(int32_t explodedness, bool shouldSendOut = true);
void clearSideBar();
void renderFade(int32_t progress);
void recordTransitionBegin(uint32_t newTransitionLength);
int32_t getTransitionProgress();
void renderAudioClipExpandOrCollapse();
void setupInstrumentClipCollapseAnimation(bool collapsingOutOfClipMinder);
/// Morph keyboard view's two sidebar columns to/from the Session sidebar colours of the row the clip collapses into
/// or expands out of. Keyboard view has no mute / section columns of its own, so without this they would pop.
/// Call after setupInstrumentClipCollapseAnimation(), which clears it.
void enableKeyboardSidebarMorph(deluge::ui::gfx::Color sessionSectionColour);
void setupAudioClipCollapseOrExplodeAnimation(AudioClip* clip);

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
void renderZoomedSquare(int32_t outputSquareStartOnOutImage, int32_t outputSquareEndOnOutImage,
                        uint32_t outImageTimesBigerThanNormal, uint32_t sourceImageFade, uint32_t* output,
                        uint8_t* inputImageRow, int32_t inputImageWidth, bool* drawingAnything);
bool shouldNotRenderDuringTimerRoutine();
void renderAudioClipCollapseAnimation(int32_t progress);

void timerRoutine();
void copyBetweenImageStores(uint8_t* dest, uint8_t* source, int32_t destWidth, int32_t sourceWidth, int32_t copyWidth);
void moveBetweenImageStores(uint8_t* dest, uint8_t* source, int32_t destWidth, int32_t sourceWidth, int32_t copyWidth);

} // namespace PadLEDs
