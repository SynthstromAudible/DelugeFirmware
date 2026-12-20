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
#include "base/panic.h"
#include "board_config.h"
#include "board_layout.hpp"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "dsp/fixed/curves/exp_curve.h"
#include "dsp/fixed/interpolation/table_interpolation.h"
#include "dsp/fixed/osc/sine_table.h"
#include "gui/colour/pad_colour.h"
#include "gui/ui/shell_guest_follow.h"
#include "gui/ui/shell_host/clip_frames.h"
#include "gui/ui/shell_host/song_clip_timeline.h"
#include "gui/ui/shell_host/status_pad.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/session_root.h"
#include "gui/waveform/waveform_renderer.h"
#include "hid/led/draw_square.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/sample/sample.h"
#include "model/sample/sample_recorder.h"
#include "model/sample/waveform_scan.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "storage/flash_storage.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/views/waveform/peaks.h"
#include "ui/widgets/grid/sidebar.h"
#include "util/c_string.h"
#include "util/const_functions.h"
#include "util/functions.h"
#include "util/misc.h"

import std.compat;

using deluge::dsp::fixed::kLinearTableInterpolator;
using deluge::dsp::fixed::kSineTable;

#include "libdeluge/control_surface.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;

using deluge::ui::gfx::Color;
namespace colors = deluge::ui::gfx::colors;

using namespace deluge;

namespace PadLEDs {
Color image[kDisplayHeight][kDisplayWidth + kSideBarWidth];                    // 255 = full brightness
uint8_t occupancyMask[kDisplayHeight][kDisplayWidth + kSideBarWidth];          // 64 = full occupancy
Color imageStore[kDisplayHeight * 2][kDisplayWidth + kSideBarWidth];           // 255 = full brightness
uint8_t occupancyMaskStore[kDisplayHeight * 2][kDisplayWidth + kSideBarWidth]; // 64 = full occupancy

bool zoomingIn;
int8_t zoomMagnitude;
int32_t zoomPinSquare[kDisplayHeight];
bool transitionTakingPlaceOnRow[kDisplayHeight];
int8_t explodeAnimationDirection;
UI* explodeAnimationTargetUI = nullptr;

namespace horizontal {
uint8_t areaToScroll;
uint8_t squaresScrolled;
int8_t scrollDirection;
bool scrollingIntoNothing; // Means we're scrolling into a black screen
} // namespace horizontal

namespace vertical {
uint8_t squaresScrolled;
int8_t scrollDirection;
bool scrollingToNothing;
} // namespace vertical

int16_t animatedRowGoingTo[kMaxNumAnimatedRows];
int16_t animatedRowGoingFrom[kMaxNumAnimatedRows];
uint8_t numAnimatedRows;

int32_t greyProportion;
int8_t greyoutChangeDirection;
unsigned long greyoutChangeStartTime;

bool needToSendOutMainPadColours;
bool needToSendOutSidebarColours;

uint8_t flashCursor;

uint8_t slowFlashSquares[kDisplayHeight];
uint8_t slowFlashColours[kDisplayHeight];

int32_t explodeAnimationYOriginBig;
int32_t explodeAnimationXStartBig;
int32_t explodeAnimationXWidthBig;

// We stash these here for during UI-transition animation, because if that's happening as part of an undo, the Sample
// might not be there anymore
int32_t sampleValueCentrePoint;
int32_t sampleValueSpan;
int32_t sampleMaxPeakFromZero;
// UI-transition state only, never read by the audio tier: SDRAM's zeroed bss holds it (an empty PeakRead is all zero
// bits, every column PENDING).
PLACE_SDRAM_BSS deluge::ui::views::waveform::PeakRead waveformColumns;
Color audioClipColour;
bool sampleReversed;

// Same for InstrumentClips
int32_t clipLength;
Color clipMuteSquareColour;
// Keyboard view has no mute / section columns of its own, so its two sidebar columns morph between the keyboard
// colours and the Session colours of the row they collapse into (or expand out of). Both destination colours are
// needed; the mute one is clipMuteSquareColour above.
Color clipSectionSquareColour;
bool morphKeyboardSidebar;

bool renderingLock;

uint32_t transitionLength;
uint32_t transitionStartTime;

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

void clearSideBar() {
	for (auto& y : image) {
		y[kDisplayWidth] = colors::black;
		y[kDisplayWidth + 1] = colors::black;
	}

	sendOutSidebarColours();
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

void clearTransitionStoreOffScreenRows() {
	for (int32_t storeRow : {int32_t{0}, int32_t{kDisplayHeight + 1}}) {
		std::fill_n(imageStore[storeRow], kDisplayWidth + kSideBarWidth, colors::black);
		memset(occupancyMaskStore[storeRow], 0, kDisplayWidth + kSideBarWidth);
	}
}

void setupInstrumentClipCollapseAnimation(bool collapsingOutOfClipMinder) {
	clipLength = getCurrentClip()->loopLength();
	morphKeyboardSidebar = false;

	if (collapsingOutOfClipMinder) {
		// This shouldn't have to be done every time
		clipMuteSquareColour = deluge::ui::widgets::grid::status_colour(
		    deluge::gui::shell_host::status_pad_of(*getCurrentClip(), true), deluge::gui::shell_host::status_colours());
	}
}

void enableKeyboardSidebarMorph(Color sessionSectionColour) {
	morphKeyboardSidebar = true;
	clipSectionSquareColour = sessionSectionColour;
}

// Smoothstep, in 16.16. Avoids harsh colour changes on the sidebar while rows are moving quickly.
uint16_t smoothProgress(uint16_t progress) {
	uint32_t p = progress;
	uint32_t pSquared = (p * p) >> 16;
	uint32_t pCubed = (pSquared * p) >> 16;
	return static_cast<uint16_t>(std::min<uint32_t>((3 * pSquared) - (2 * pCubed), 65535));
}

void renderInstrumentClipCollapseAnimation(int32_t xStart, int32_t xEndOverall, int32_t progress) {
	AudioEngine::logAction("MatrixDriver::renderCollapseAnimation");

	memset(image, 0, sizeof(image));
	memset(occupancyMask, 0, sizeof(occupancyMask));

	if (!(isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_INSTRUMENT_CLIP_EXPANDING))) {
		for (int32_t row = 0; row < kDisplayHeight; row++) {
			image[row][kDisplayWidth] = colors::enabled;
			occupancyMask[row][kDisplayWidth] = 64;
		}
	}

	// Do some pre figuring out, which applies to all columns
	uint16_t* intensity1Array = (uint16_t*)miscStringBuffer;
	uint16_t* intensity2Array = (uint16_t*)&miscStringBuffer[kMaxNumAnimatedRows * sizeof(uint16_t)];
	// Full precision row positions are needed for keyboard sidebar colour blends, which depend on proximity to
	// the destination session row.
	int32_t newRowPositionArray[kMaxNumAnimatedRows];
	int8_t newRowPosition1Array[kMaxNumAnimatedRows];

	for (int32_t i = 0; i < numAnimatedRows; i++) {
		int32_t newRowPosition = (int32_t)animatedRowGoingFrom[i] * 65536
		                         + ((int32_t)animatedRowGoingTo[i] - animatedRowGoingFrom[i]) * (65536 - progress);
		newRowPositionArray[i] = newRowPosition;
		newRowPosition1Array[i] = newRowPosition >> 16;
		intensity2Array[i] = newRowPosition; // & 65535;
		intensity1Array[i] = 65535 - intensity2Array[i];
	}

	// Blend amounts for the two sidebar columns. They don't vary per column, so work them out once.
	bool expanding = isUIModeActive(UI_MODE_INSTRUMENT_CLIP_EXPANDING);
	bool transitioning = expanding || isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING);
	bool keyboardSidebarMorphing = morphKeyboardSidebar && transitioning;
	uint16_t clippedProgress = std::min<int32_t>(progress, 65535);
	uint16_t muteBlendProgress = expanding ? smoothProgress(clippedProgress) : clippedProgress;
	// How much of the Session sidebar colour to show. `progress` already runs backwards for a collapse, so this
	// single expression covers both directions: it starts at the Session colours and ends at the keyboard ones when
	// expanding, and does the reverse when collapsing.
	uint16_t keyboardSessionBlend = keyboardSidebarMorphing ? smoothProgress(65535 - clippedProgress) : 0;

	const deluge::ui::scenes::timeline::TimelineState timeline = deluge::gui::shell_host::song_clip_timeline();
	int32_t greyStart = timeline.square_from_pos(clipLength - 1) + 1;
	int32_t xEnd = std::min(kDisplayWidth, greyStart);

	int32_t greyTop, greyBottom;

	if (currentUIMode == UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING) {
		greyTop = kDisplayHeight;
		greyBottom = 0;
	}

	else {
		greyTop = animatedRowGoingTo[0] + 1 + (((kDisplayHeight - animatedRowGoingTo[0]) * progress + 32768) >> 16);
		greyBottom = animatedRowGoingTo[0] - (((animatedRowGoingTo[0]) * progress + 32768) >> 16);
		if (greyTop > kDisplayHeight) {
			greyTop = kDisplayHeight;
		}
		if (greyBottom < 0) {
			greyBottom = 0;
		}
	}

	if (xEnd < kDisplayWidth) {

		if (xEnd < 0) {
			xEnd = 0;
		}

		for (int32_t yDisplay = greyBottom; yDisplay < greyTop; yDisplay++) {
			auto* begin = &image[yDisplay][xEnd];
			std::fill(begin, begin + (kDisplayWidth - xEnd), deluge::ui::gfx::colors::grey);
		}
	}

	for (int32_t col = xStart; col < xEndOverall; col++) {

		if (col < kDisplayWidth) {
			if (col >= xEnd) {
				continue; // It's beyond the end of the Clip, and it's already been filled in grey
			}

			// Or if it's greyed out cos of triplets...
			if (!timeline.square_defined(col)) {
				for (int32_t yDisplay = greyBottom; yDisplay < greyTop; yDisplay++) {
					PadLEDs::image[yDisplay][col] = colors::grey;
				}
				continue;
			}
		}

		bool expandingMuteColumn = expanding && col == kDisplayWidth;
		bool keyboardSidebarColumn =
		    keyboardSidebarMorphing && col >= kDisplayWidth && col < kDisplayWidth + kSideBarWidth;

		if (expandingMuteColumn && animatedRowGoingTo[0] >= 0 && animatedRowGoingTo[0] < kDisplayHeight) {
			int32_t sessionMuteIntensity = 65535 - muteBlendProgress;
			PadLEDs::image[animatedRowGoingTo[0]][col] =
			    drawSquare(clipMuteSquareColour, sessionMuteIntensity, PadLEDs::image[animatedRowGoingTo[0]][col],
				           &occupancyMask[animatedRowGoingTo[0]][col]);
		}

		for (int32_t i = 0; i < numAnimatedRows; i++) {
			if (!occupancyMaskStore[i][col]) {
				continue; // Nothing to do if there was nothing in this square
			}

			// Work on a local copy so per-row colour morphs do not alter the stored source frame.
			Color squareColours = imageStore[i][col];

			int32_t intensity1 = intensity1Array[i];
			int32_t intensity2 = intensity2Array[i];

			if (transitioning) {

				// Keyboard's sidebar columns morph between their keyboard colours and the Session colours of the row
				// they collapse into / expand out of, in whichever direction we're going.
				if (keyboardSidebarColumn) {
					Color sessionColour = (col == kDisplayWidth) ? clipMuteSquareColour : clipSectionSquareColour;
					uint16_t sessionBlend = keyboardSessionBlend;
					if (animatedRowGoingTo[i] >= 0 && animatedRowGoingTo[i] < kDisplayHeight) {
						constexpr int32_t kKeyboardColourBlendDistance = 3 * 65536;
						// Cap the morph by how far this row still is from the Session row, so pads hold their keyboard
						// colours until they're visually close to it rather than changing colour across the display.
						int32_t distanceFromDestination =
						    newRowPositionArray[i] - ((int32_t)animatedRowGoingTo[i] * 65536);
						if (distanceFromDestination < 0) {
							distanceFromDestination = -distanceFromDestination;
						}
						uint16_t proximityBlend = 0;
						if (distanceFromDestination < kKeyboardColourBlendDistance) {
							// 64-bit intermediate: the numerator reaches 3 * 65536 * 65535, well past INT32_MAX.
							uint32_t proximityProgress =
							    ((uint64_t)(kKeyboardColourBlendDistance - distanceFromDestination) * 65535)
							    / kKeyboardColourBlendDistance;
							proximityBlend = smoothProgress(std::min<uint32_t>(proximityProgress, 65535));
						}
						sessionBlend = std::min(sessionBlend, proximityBlend);
					}
					squareColours = Color::blend(sessionColour, squareColours, sessionBlend);
				}

				// The clip's audition column has nowhere to go in Session view, so fade it as we go: `progress` runs
				// forwards when expanding and backwards when collapsing, so this fades it in and out respectively.
				else if (col == kDisplayWidth + kSideBarWidth - 1) {
					intensity1 = ((uint32_t)intensity1 * progress) >> 16;
					intensity2 = ((uint32_t)intensity2 * progress) >> 16;
				}

				// If the mute-col, we want to alter the colour
				else if (col == kDisplayWidth) {
					if (expandingMuteColumn) {
						// Fade in the session mute pad underneath as the clip mute column expands out of it.
						intensity1 = ((uint32_t)intensity1 * muteBlendProgress) >> 16;
						intensity2 = ((uint32_t)intensity2 * muteBlendProgress) >> 16;
					}
					squareColours = Color::blend(squareColours, clipMuteSquareColour, muteBlendProgress);
				}
			}

			if (newRowPosition1Array[i] >= 0 && newRowPosition1Array[i] < kDisplayHeight) {
				PadLEDs::image[newRowPosition1Array[i]][col] =
				    drawSquare(squareColours, intensity1, PadLEDs::image[newRowPosition1Array[i]][col],
					           &occupancyMask[newRowPosition1Array[i]][col]);
			}

			if (newRowPosition1Array[i] >= -1 && newRowPosition1Array[i] < kDisplayHeight - 1) {
				PadLEDs::image[newRowPosition1Array[i] + 1][col] =
				    drawSquare(squareColours, intensity2, PadLEDs::image[newRowPosition1Array[i] + 1][col],
					           &occupancyMask[newRowPosition1Array[i] + 1][col]);
			}
		}
	}

	sendOutMainPadColours();
	sendOutSidebarColours();
}

void setupAudioClipCollapseOrExplodeAnimation(AudioClip* clip) {
	clipLength = clip->loopLength();
	audioClipColour = clip->getColour();

	sampleReversed = clip->sampleControls.isCurrentlyReversed();

	Sample* sample = (Sample*)clip->sampleHolder.audioFile;

	// No Sample (e.g. an empty AudioClip) - animate a flat waveform rather than dereference null
	if (!sample) {
		if (ALPHA_OR_BETA_VERSION) {
			FREEZE_WITH_ERROR("E311");
		}
		// Peak and span are divisors in the waveform renderer, so must not be 0
		sampleMaxPeakFromZero = 1;
		sampleValueCentrePoint = 0;
		sampleValueSpan = 1;
		waveformColumns = deluge::ui::views::waveform::PeakRead::all_past_end();
		return;
	}

	sampleMaxPeakFromZero = sample->getMaxPeakFromZero();
	sampleValueCentrePoint = sample->getFoundValueCentrePoint();
	sampleValueSpan = sample->getValueSpan();

	// The clip view's columns, at the scroll and zoom it shows.
	int64_t xScrollSamples = 0;
	int64_t xZoomSamples = 0;
	clip->getScrollAndZoomInSamples(currentSong->persistentView.xScroll[NAVIGATION_CLIP],
	                                currentSong->persistentView.xZoom[NAVIGATION_CLIP], &xScrollSamples, &xZoomSamples);
	waveformColumns = deluge::sample::waveform_columns(
	    *sample, clip->recorder != nullptr ? std::optional<uint64_t>{clip->recorder->numSamplesCaptured} : std::nullopt,
	    {.scroll = xScrollSamples, .zoom = xZoomSamples});
}

void renderAudioClipCollapseAnimation(int32_t progress) {
	memset(image, 0, sizeof(image));

	int32_t endSquareDisplay = divide_round_negative(
	    clipLength - currentSong->persistentView.xScroll[NAVIGATION_CLIP] - 1,
	    currentSong->persistentView
	        .xZoom[NAVIGATION_CLIP]); // Rounds it well down, so we get the "final square" kinda...
	int32_t greyStart = endSquareDisplay + 1;
	int32_t xEnd = std::min(kDisplayWidth, greyStart);

	for (int32_t col = 0; col < xEnd; col++) {
		waveformRenderer.renderOneColForCollapseAnimation(col, col, sampleMaxPeakFromZero, progress, PadLEDs::image,
		                                                  waveformColumns, audioClipColour, sampleReversed,
		                                                  sampleValueCentrePoint, sampleValueSpan);
	}

	if (xEnd < kDisplayWidth) {

		if (xEnd < 0) {
			xEnd = 0;
		}

		int32_t greyTop =
		    waveformRenderer.collapseAnimationToWhichRow + 1
		    + (((kDisplayHeight - waveformRenderer.collapseAnimationToWhichRow) * progress + 32768) >> 16);
		int32_t greyBottom = waveformRenderer.collapseAnimationToWhichRow
		                     - (((waveformRenderer.collapseAnimationToWhichRow) * progress + 32768) >> 16);

		if (greyTop > kDisplayHeight) {
			greyTop = kDisplayHeight;
		}
		if (greyBottom < 0) {
			greyBottom = 0;
		}

		for (int32_t yDisplay = greyBottom; yDisplay < greyTop; yDisplay++) {
			auto* begin = &PadLEDs::image[yDisplay][xEnd];
			std::fill(begin, begin + (kDisplayWidth - xEnd), colors::grey);
		}
	}

	// What about the sidebar, did I just not animate that?

	sendOutMainPadColours();
}

// 2^16 used in place of "1" in "big" arithmetic below
void renderAudioClipExplodeAnimation(int32_t explodedness, bool shouldSendOut) {

	memset(PadLEDs::image, 0, sizeof(PadLEDs::image));
	memset(occupancyMask, 0, sizeof(occupancyMask));

	int32_t startBigNow = (((int64_t)explodeAnimationXStartBig * (65536 - explodedness)) >> 16);
	int32_t widthBigWhenExploded = (kDisplayWidth << 16);
	int32_t widthBigWhenNotExploded = explodeAnimationXWidthBig;
	int32_t difference = widthBigWhenExploded - widthBigWhenNotExploded;
	int32_t widthBigNow = widthBigWhenNotExploded + (((int64_t)difference * explodedness) >> 16);

	int32_t inverseScale = ((uint64_t)widthBigWhenExploded << 16) / widthBigNow;

	int32_t xSourceRightEdge = 0;

	for (int32_t xDestSquareRightEdge = 0; xDestSquareRightEdge <= kDisplayWidth; xDestSquareRightEdge++) {

		int32_t xSourceLeftEdge =
		    xSourceRightEdge; // What was the last square's right edge is now the current square's left edge

		// From here on, we talk about the right edge of the destination square
		int32_t xDestBig = xDestSquareRightEdge << 16;
		int32_t xDestBigRelativeToStart = xDestBig - startBigNow;

		int32_t xSourceBigRelativeToStartNow = ((int64_t)xDestBigRelativeToStart * inverseScale) >> 16;
		int32_t xSourceBig = xSourceBigRelativeToStartNow;
		xSourceRightEdge = xSourceBig >> 16;

		// For first iteration, we just wanted that value, to use next time - and we should get out now
		if (!xDestSquareRightEdge) {
			continue;
		}

		if (xSourceRightEdge <= 0) {
			continue; // <=0 probably looks a little bit better than <0
		}

		// Ok, we need the max values between xSourceLeftEdge and xSourceRightEdge
		// The source columns are 0..kDisplayWidth - 1, and renderOneColForCollapseAnimationZoomedOut() includes both
		// edges
		int32_t xSourceLeftEdgeLimited = std::max(xSourceLeftEdge, 0_i32);
		int32_t xSourceRightEdgeLimited = std::min(xSourceRightEdge, kDisplayWidth - 1);
		if (xSourceLeftEdgeLimited > xSourceRightEdgeLimited) {
			continue;
		}

		int32_t xDest = xDestSquareRightEdge - 1;
		waveformRenderer.renderOneColForCollapseAnimationZoomedOut(
		    xSourceLeftEdgeLimited, xSourceRightEdgeLimited, xDest, sampleMaxPeakFromZero, explodedness, PadLEDs::image,
		    waveformColumns, audioClipColour, sampleReversed, sampleValueCentrePoint, sampleValueSpan);

		if (xSourceRightEdge >= kDisplayWidth) {
			break; // If we got to the right edge of everything we want to draw onscreen
		}
	}

	if (shouldSendOut) {
		sendOutMainPadColours();
		uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, 35);
	}
}

// 2^16 used in place of "1" in "big" arithmetic below
void renderExplodeAnimation(int32_t explodedness, bool shouldSendOut) {
	memset(image, 0, sizeof(image));
	memset(occupancyMask, 0, sizeof(occupancyMask));

	// Set up some stuff for each x-pos that we don't want to be constantly re-calculating
	int32_t xDestArray[kDisplayWidth];
	uint16_t xIntensityArray[kDisplayWidth][2];

	int32_t xStart = 0;
	int32_t xEnd = kDisplayWidth;

	for (int32_t xSource = 0; xSource < kDisplayWidth; xSource++) {
		int32_t xSourceBig = xSource << 16;
		int32_t xOriginBig = explodeAnimationXStartBig
		                     + (((int64_t)explodeAnimationXWidthBig * xSourceBig) >> (kDisplayWidthMagnitude + 16));
		// xOriginBig = std::min(xOriginBig, explodeAnimationXStartBig + explodeAnimationXWidthBig - 65536);

		xOriginBig &= ~(uint32_t)65535; // Make sure each pixel's "origin-point" is right on an exact square - rounded
		                                // to the left. That'll match what we'll see in the arranger

		int32_t xSourceBigRelativeToOrigin = xSourceBig - xOriginBig;
		int32_t xDestBig = xOriginBig + (((int64_t)xSourceBigRelativeToOrigin * explodedness) >> 16);

		// Ok, so we're gonna squish this source square amongst 4 destination squares
		xDestArray[xSource] = xDestBig >> 16;

		// May as well narrow things down if we know now that some xSources won't end up onscreen
		if (xDestArray[xSource] < -1) {
			xStart = xSource + 1;
			continue;
		}
		else if (xDestArray[xSource] >= kDisplayWidth) {
			xEnd = xSource;
			break;
		}
		xIntensityArray[xSource][1] = xDestBig; // & 65535;
		xIntensityArray[xSource][0] = 65535 - xIntensityArray[xSource][1];
	}

	for (int32_t ySource = -1; ySource < kDisplayHeight + 1; ySource++) {

		int32_t ySourceBig = ySource << 16;
		int32_t ySourceBigRelativeToOrigin = ySourceBig - explodeAnimationYOriginBig;
		int32_t yDestBig = explodeAnimationYOriginBig + (((int64_t)ySourceBigRelativeToOrigin * explodedness) >> 16);
		int32_t yDest = yDestBig >> 16;

		uint32_t yIntensity[2];
		yIntensity[1] = yDestBig & 65535;
		yIntensity[0] = 65535 - yIntensity[1];

		for (int32_t xSource = xStart; xSource < xEnd; xSource++) {

			if (occupancyMaskStore[ySource + 1][xSource]) { // If there's actually anything in this source square...

				for (int32_t xOffset = 0; xOffset < 2; xOffset++) {
					int32_t xNow = xDestArray[xSource] + xOffset;
					if (xNow < 0) {
						continue;
					}
					if (xNow >= kDisplayWidth) {
						break;
					}

					for (int32_t yOffset = 0; yOffset < 2; yOffset++) {
						int32_t yNow = yDest + yOffset;
						if (yNow < 0) {
							continue;
						}
						if (yNow >= kDisplayHeight) {
							break;
						}

						uint32_t intensityNow = (yIntensity[yOffset] * xIntensityArray[xSource][xOffset]) >> 16;
						PadLEDs::image[yNow][xNow] = drawSquare(imageStore[ySource + 1][xSource], intensityNow,
						                                        PadLEDs::image[yNow][xNow], &occupancyMask[yNow][xNow]);
					}
				}
			}
		}
	}

	if (shouldSendOut) {
		sendOutMainPadColours();
		// Nice small number of milliseconds here. This animation is prone to looking jerky
		uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, 35);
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
	intToString(refreshTime, buffer);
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
	intToString((25 - dimmerInterval) << 2, pos);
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

	int32_t progress;

	if (deluge::gui::shell_host::shell_transition_running()) {
		// The shell plays this transition on its own tick; the modes it holds are only for the readers of them.
	}

	else if (isUIModeActive(UI_MODE_HORIZONTAL_ZOOM)) {
		renderZoom();
	}

	else if (isUIModeActive(UI_MODE_HORIZONTAL_SCROLL)) {
		horizontal::renderScroll();
	}

	else if (isUIModeActive(UI_MODE_AUDIO_CLIP_EXPANDING) || isUIModeActive(UI_MODE_AUDIO_CLIP_COLLAPSING)) {
		renderAudioClipExpandOrCollapse();
	}

	else if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_INSTRUMENT_CLIP_EXPANDING)) {
		renderClipExpandOrCollapse();
	}

	else if (isUIModeActive(UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING)) {
		renderNoteRowExpandOrCollapse();
	}

	else if (isUIModeActive(UI_MODE_EXPLODE_ANIMATION) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		Clip* clip = getCurrentClip();

		progress = getTransitionProgress();
		if (progress >= 65536) { // If finished transitioning...

			// If going to keyboard screen, no sidebar or anything to fade in
			if (explodeAnimationDirection == 1 && clip->type == ClipType::INSTRUMENT
			    && ((InstrumentClip*)clip)->onKeyboardScreen) {
				currentUIMode = UI_MODE_NONE;
				changeRootUI(&keyboardScreen);
			}

			// Otherwise, there's stuff we want to fade in / to
			else {
				int32_t explodedness = (explodeAnimationDirection == 1) ? 65536 : 0;
				if ((clip->type == ClipType::INSTRUMENT) || (clip->onAutomationClipView)) {
					renderExplodeAnimation(explodedness, false);
				}
				else {
					renderAudioClipExplodeAnimation(explodedness, false);
				}
				memcpy(PadLEDs::imageStore, PadLEDs::image,
				       (kDisplayWidth + kSideBarWidth) * kDisplayHeight * sizeof(Color));

				bool anyZoomingDone = false;
				currentUIMode = UI_MODE_ANIMATION_FADE;
				if (explodeAnimationDirection == 1) {
					if (clip->onAutomationClipView) {
						changeRootUI(&automation_root_view()); // We want to fade the sidebar in
						anyZoomingDone = deluge::gui::shell_host::clip_arrival_zoom(true);
						if (anyZoomingDone) {
							uiNeedsRendering(&automation_root_view(), 0, 0xFFFFFFFF);
						}
					}
					else if (clip->type == ClipType::INSTRUMENT) {
						changeRootUI(&instrumentClipView); // We want to fade the sidebar in
						anyZoomingDone = deluge::gui::shell_host::clip_arrival_zoom(true);
						if (anyZoomingDone) {
							uiNeedsRendering(&instrumentClipView, 0, 0xFFFFFFFF);
						}
					}
					else {
						changeRootUI(&audioClipView);
						goto stopFade; // No need for fade since no sidebar, and also if we tried it'd get glitchy cos
						               // we're not set up for it
					}
				}
				else {
					UI* nextUI = &arrangerView;
					if (explodeAnimationTargetUI != nullptr) {
						nextUI = explodeAnimationTargetUI;
						explodeAnimationTargetUI = nullptr;
					}

					changeRootUI(nextUI);

					if (nextUI == &arrangerView && deluge::gui::shared_arrangement_follow().following()) {
						goto stopFade; // If we suddenly just started doing an auto-scroll, there's no time to fade
					}
					else if (nextUI == &sessionView) {
						sessionFinishedTransitioningHere();
					}
				}

				// if you zoomed in and re-rendered the sidebar, pause the animation
				// we'll continue the transition and render the fade after the next refresh
				// this ensures that the sidebar doesn't get rendered empty
				if (anyZoomingDone) {
					uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, UI_MS_PER_REFRESH);
				}
				// continue transition and render the fade
				else {
					recordTransitionBegin(130);
					renderFade(0);
				}
			}
		}
		else {
			int32_t explodedness = (explodeAnimationDirection == 1) ? 0 : 65536;
			explodedness += progress * explodeAnimationDirection;

			if ((clip->type == ClipType::INSTRUMENT) || (clip->onAutomationClipView)) {
				renderExplodeAnimation(explodedness);
			}
			else {
				renderAudioClipExplodeAnimation(explodedness);
			}
		}
	}

	else if (isUIModeActive(UI_MODE_ANIMATION_FADE)) {
		progress = getTransitionProgress();
		if (progress >= 65536) {
stopFade:
			currentUIMode = UI_MODE_NONE;
			renderingNeededRegardlessOfUI(); // Just in case some waveforms couldn't be rendered when the store was
			                                 // written to, we want to re-render everything now
		}
		else {
			renderFade(progress);
		}
	}

	else {
		// Progress greyout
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

void renderAudioClipExpandOrCollapse() {

	int32_t progress = getTransitionProgress();
	if (isUIModeActive(UI_MODE_AUDIO_CLIP_EXPANDING)) {
		if (progress >= 65536) {
			currentUIMode = UI_MODE_NONE;
			changeRootUI(&audioClipView);
			return;
		}
	}

	else {
		// If collapse finished, switch to session view and do fade-in
		if (progress >= 65536) {
			memset(imageStore, 0, sizeof(imageStore));
			if (const int32_t row = waveformRenderer.collapseAnimationToWhichRow; row >= 0 && row < kDisplayHeight) {
				sessionTransitionRow(static_cast<uint8_t>(row), imageStore[row], occupancyMaskStore[row]);
			}
			sessionFinishedTransitioningHere();
			return;
		}
		progress = 65536 - progress;
	}

	renderAudioClipCollapseAnimation(progress);

	uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, UI_MS_PER_REFRESH);
}

void renderClipExpandOrCollapse() {
	int32_t progress = getTransitionProgress();
	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_EXPANDING)) {
		if (progress >= 65536) {
			currentUIMode = UI_MODE_NONE;

			Clip* clip = getCurrentClip();

			bool onKeyboardScreen = ((clip->type == ClipType::INSTRUMENT) && ((InstrumentClip*)clip)->onKeyboardScreen);

			// when transitioning back to clip, if keyboard view is enabled, it takes precedent
			// over automation and instrument clip views.
			if (clip->onAutomationClipView && !onKeyboardScreen) {
				changeRootUI(&automation_root_view());
				// If we need to zoom in horizontally because the Clip's too short...
				bool anyZoomingDone = deluge::gui::shell_host::clip_arrival_zoom(true);
				if (anyZoomingDone) {
					uiNeedsRendering(&automation_root_view(), 0, 0xFFFFFFFF);
				}
			}
			else {
				if (onKeyboardScreen) {
					changeRootUI(&keyboardScreen);
				}
				else {
					changeRootUI(&instrumentClipView);
					// If we need to zoom in horizontally because the Clip's too short...
					bool anyZoomingDone = deluge::gui::shell_host::clip_arrival_zoom(true);
					if (anyZoomingDone) {
						uiNeedsRendering(&instrumentClipView, 0, 0xFFFFFFFF);
					}
				}
			}
			return;
		}
	}

	else {
		// If collapse finished, switch to session view and do fade-in
		if (progress >= 65536) {
			renderInstrumentClipCollapseAnimation(0, kDisplayWidth + kSideBarWidth, 0);
			memcpy(imageStore, PadLEDs::image, sizeof(PadLEDs::image));
			sessionFinishedTransitioningHere();
			return;
		}
		progress = 65536 - progress;
	}

	renderInstrumentClipCollapseAnimation(0, kDisplayWidth + kSideBarWidth, progress);

	// The sidebar rows move a long way over this short transition, so keep the samples close to one row apart.
	uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, kClipExpandCollapseRefreshMs);
}

void renderNoteRowExpandOrCollapse() {
	int32_t progress = getTransitionProgress();
	if (progress >= 65536) {
		currentUIMode = UI_MODE_NONE;
		if (getCurrentClip()->onAutomationClipView) {
			uiNeedsRendering(&automation_root_view());
		}
		else {
			uiNeedsRendering(&instrumentClipView);
		}
		return;
	}

	renderInstrumentClipCollapseAnimation(0, kDisplayWidth + 1, 65536 - progress);

	uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, UI_MS_PER_REFRESH);
}

void renderZoom() {
	AudioEngine::logAction("MatrixDriver::renderZoom");

	int32_t transitionProgress = getTransitionProgress();
	// If we've finished zooming...
	if (transitionProgress >= 65536) {
		exitUIMode(UI_MODE_HORIZONTAL_ZOOM);
		uiNeedsRendering(getCurrentUI(), 0xFFFFFFFF, 0);
		return;
	}

	if (!zoomingIn) {
		transitionProgress = 65536 - transitionProgress;
	}

	uint32_t sineValue = (kSineTable.value((transitionProgress + 98304) & 131071, 17) >> 16) + 32768;

	// The commented line is equivalent to the other lines just below
	// int32_t negativeFactorProgress = pow(zoomFactor, transitionProgress - 1) * 134217728; // Sorry, the purpose of
	// this variable has got a bit cryptic, it exists after much simplification
	int32_t powersOfTwo = ((int32_t)(transitionProgress >> 7) - 512) << zoomMagnitude;
	int32_t fine = powersOfTwo & 1023;
	int32_t coarse = powersOfTwo >> 10;

	// Numbers below here represent 1 as 65536

	// inImageWidthComparedToNormal and outImageWidthComparedToNormal show how much bigger than "normal" those two
	// images are to appear. E.g. when fully zoomed out, the out-image would be "1" (65536), and the in-image would be
	// "0.5" (32768). And so on.

	uint32_t inImageTimesBiggerThanNormal = kLinearTableInterpolator.interpolate(
	    fine, 10, deluge::dsp::fixed::kExpTable.data()); // could run on more input bits
	inImageTimesBiggerThanNormal = increaseMagnitude(inImageTimesBiggerThanNormal, coarse - 14);

	renderZoomWithProgress(inImageTimesBiggerThanNormal, sineValue, &imageStore[0][0][0],
	                       &imageStore[kDisplayHeight][0][0], 0, 0, kDisplayWidth, kDisplayWidth,
	                       kDisplayWidth + kSideBarWidth, kDisplayWidth + kSideBarWidth);

	sendOutMainPadColours();
	uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, UI_MS_PER_REFRESH);
}

// inImageFadeAmount is how much of the in-image we'll see, out of 65536
void renderZoomWithProgress(int32_t inImageTimesBiggerThanNative, uint32_t inImageFadeAmount,
                            uint8_t* __restrict__ innerImage, uint8_t* __restrict__ outerImage,
                            int32_t innerImageLeftEdge, int32_t outerImageLeftEdge, int32_t innerImageRightEdge,
                            int32_t outerImageRightEdge, int32_t innerImageTotalWidth, int32_t outerImageTotalWidth) {

	uint32_t outImageTimesBiggerThanNative = inImageTimesBiggerThanNative << zoomMagnitude;

	uint32_t inImageTimesSmallerThanNative =
	    4294967295u / inImageTimesBiggerThanNative; // How many squares of the zoomed-in image fit into each square of
		                                            // our output image, at current zoom level
	uint32_t outImageTimesSmallerThanNative =
	    4294967295u / outImageTimesBiggerThanNative; // How many squares of the zoomed-out image fit into each square of
		                                             // our output image, at current zoom level

	int32_t lastZoomPinSquareDone = 2147483647;

	// To save on stack usage, these arrays are stored in the string buffer
	int32_t* outputSquareStartOnInImage = (int32_t*)&miscStringBuffer[kDisplayWidth * sizeof(int32_t) * 0];
	int32_t* outputSquareEndOnInImage = (int32_t*)&miscStringBuffer[kDisplayWidth * sizeof(int32_t) * 1];
	int32_t* outputSquareStartOnOutImage = (int32_t*)&miscStringBuffer[kDisplayWidth * sizeof(int32_t) * 2];
	int32_t* outputSquareEndOnOutImage = (int32_t*)&miscStringBuffer[kDisplayWidth * sizeof(int32_t) * 3];
	uint16_t* inImageFadePerCol = (uint16_t*)shortStringBuffer; // 0 means show none. 65536 means show all, only
#define zoomPinSquareInner zoomPinSquare
#define zoomPinSquareOuter zoomPinSquare

	// Go through each row
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (transitionTakingPlaceOnRow[yDisplay]) {

			// If this row doesn't have the same pin-square as the last, we have to calculate some stuff. Otherwise,
			// this can be reused.
			if (zoomPinSquare[yDisplay] != lastZoomPinSquareDone) {
				lastZoomPinSquareDone = zoomPinSquare[yDisplay];

				// Work out what square the thinner image begins at (i.e. its left-most edge)
				int32_t inImagePos0Onscreen = zoomPinSquare[yDisplay]
				                              - (zoomPinSquareInner[yDisplay] >> 8)
				                                    * (inImageTimesBiggerThanNative >> 8); // Beware rounding inaccuracy
				int32_t inImageLeftEdgeOnscreen =
				    inImagePos0Onscreen + inImageTimesBiggerThanNative * innerImageLeftEdge;
				int32_t inImageRightEdgeOnscreen =
				    inImagePos0Onscreen + inImageTimesBiggerThanNative * innerImageRightEdge;

				// Do some pre-figuring-out for each column of the final-rendered image - which we can hopefully refer
				// to for each row
				for (int32_t xDisplay = 0; xDisplay < kDisplayWidth; xDisplay++) {

					int32_t outputSquareLeftEdge = xDisplay * 65536;
					int32_t outputSquareRightEdge = outputSquareLeftEdge + 65536;

					// Work out how much of this square will be covered by the "in" (thinner) image (often it'll be all
					// of it, or none)
					int32_t inImageOverlap = std::min(outputSquareRightEdge, inImageRightEdgeOnscreen)
					                         - std::max(outputSquareLeftEdge, inImageLeftEdgeOnscreen);
					if (inImageOverlap < 0) {
						inImageOverlap = 0;
					}

					// Convert that into knowing what proportion of colour from each image we want to grab
					inImageFadePerCol[xDisplay] = ((uint32_t)inImageOverlap * inImageFadeAmount) >> 16;

					int32_t outputSquareLeftEdgePositionRelativeToPinSquare =
					    zoomPinSquare[yDisplay] - outputSquareLeftEdge;

					int32_t outputSquareLeftEdgePositionOnInImageRelativeToPinSquare =
					    ((int64_t)outputSquareLeftEdgePositionRelativeToPinSquare * inImageTimesSmallerThanNative)
					    >> 16;
					int32_t outputSquareLeftEdgePositionOnOutImageRelativeToPinSquare =
					    ((int64_t)outputSquareLeftEdgePositionRelativeToPinSquare * outImageTimesSmallerThanNative)
					    >> 16;

					// Work out, for this square/col/pixel, the corresponding local coordinate for both the in- and
					// out-images. Do that for both the leftmost and rightmost edge of this square
					outputSquareStartOnOutImage[xDisplay] =
					    zoomPinSquareOuter[yDisplay] - outputSquareLeftEdgePositionOnOutImageRelativeToPinSquare;
					outputSquareStartOnInImage[xDisplay] =
					    zoomPinSquareInner[yDisplay] - outputSquareLeftEdgePositionOnInImageRelativeToPinSquare;

					outputSquareEndOnInImage[xDisplay] =
					    outputSquareStartOnInImage[xDisplay] + inImageTimesSmallerThanNative;
					outputSquareEndOnOutImage[xDisplay] =
					    outputSquareStartOnOutImage[xDisplay] + outImageTimesSmallerThanNative;
				}
			}

			// Go through each column onscreen
			for (int32_t xDisplay = 0; xDisplay < kDisplayWidth; xDisplay++) {

				uint32_t outValue[3];
				memset(outValue, 0, sizeof(outValue));

				bool drawingAnything = false;

				if (inImageFadePerCol[xDisplay]) {

					renderZoomedSquare(outputSquareStartOnInImage[xDisplay], outputSquareEndOnInImage[xDisplay],
					                   inImageTimesBiggerThanNative, inImageFadePerCol[xDisplay], outValue, innerImage,
					                   innerImageRightEdge, &drawingAnything);
				}

				{
					renderZoomedSquare(outputSquareStartOnOutImage[xDisplay], outputSquareEndOnOutImage[xDisplay],
					                   outImageTimesBiggerThanNative, 65535 - inImageFadePerCol[xDisplay], outValue,
					                   outerImage, outerImageRightEdge, &drawingAnything);
				}

				if (drawingAnything) {
					for (int32_t colour = 0; colour < 3; colour++) {
						int32_t result = rshift_round(outValue[colour], 16);
						PadLEDs::image[yDisplay][xDisplay][colour] =
						    std::min<int32_t>(std::numeric_limits<uint8_t>::max(), result);
					}
				}
				else {
					PadLEDs::image[yDisplay][xDisplay] = colors::black;
				}
			}
		}

		innerImage += innerImageTotalWidth * 3;
		outerImage += outerImageTotalWidth * 3;
	}
}

void renderZoomedSquare(int32_t outputSquareStartOnSourceImage, int32_t outputSquareEndOnSourceImage,
                        uint32_t sourceImageTimesBiggerThanNormal, uint32_t sourceImageFade, uint32_t* output,
                        uint8_t* inputImageRow, int32_t inputImageWidth, bool* drawingAnything) {

	int32_t outImageStartSquareLeftEdge = (uint32_t)(outputSquareStartOnSourceImage) & ~(uint32_t)65535;
	for (int32_t sourceSquareLeftEdge = std::max((int32_t)0, outImageStartSquareLeftEdge); true;
	     sourceSquareLeftEdge += 65536) {
		if (sourceSquareLeftEdge >= outputSquareEndOnSourceImage) {
			break;
		}
		int32_t xSource = sourceSquareLeftEdge >> 16;
		if (xSource >= inputImageWidth) {
			break;
		}

		// If nothing (i.e. black) at this input pixel, continue. A pixel is three bytes, so it's read a byte at a time.
		uint8_t const* pixel = &inputImageRow[xSource * 3];
		if ((pixel[0] | pixel[1] | pixel[2]) == 0) {
			continue;
		}

		*drawingAnything = true;

		int32_t sourceSquareRightEdge = sourceSquareLeftEdge + 65536;
		uint32_t intensity =
		    std::min(sourceSquareRightEdge, outputSquareEndOnSourceImage)
		    - std::max(sourceSquareLeftEdge, outputSquareStartOnSourceImage); // Will end up at max 65536

		intensity = ((uint64_t)intensity * sourceImageFade * sourceImageTimesBiggerThanNormal) >> 32;

		for (int32_t colour = 0; colour < 3; colour++) {
			output[colour] += (int32_t)inputImageRow[xSource * 3 + colour] * intensity;
		}
	}
}

bool horizontal::isSidebarScrolling() {
	return areaToScroll > kDisplayWidth;
}

void horizontal::renderScroll() {

	squaresScrolled++;
	int32_t copyCol = (scrollDirection > 0) ? squaresScrolled - 1 : areaToScroll - squaresScrolled;
	int32_t startSquare = (scrollDirection > 0) ? 0 : areaToScroll - 1;
	int32_t endSquare = (scrollDirection > 0) ? areaToScroll - 1 : 0;
	for (int32_t row = 0; row < kDisplayHeight; row++) {
		if (transitionTakingPlaceOnRow[row]) {
			for (int32_t colour = 0; colour < 3; colour++) {
				for (int32_t x = startSquare; x != endSquare; x += scrollDirection) {
					PadLEDs::image[row][x][colour] = PadLEDs::image[row][x + scrollDirection][colour];
				}
				// And, bring in a col from the temp image
				if (scrollingIntoNothing) {
					PadLEDs::image[row][endSquare][colour] = 0;
				}
				else {
					PadLEDs::image[row][endSquare][colour] = imageStore[row][copyCol][colour];
				}
			}

			Color rowColour = prepareColour(endSquare, row, image[row][endSquare]);
			deluge_control_scroll_row(row, {rowColour.r, rowColour.g, rowColour.b});
		}
	}

	deluge_control_scroll_done();
	deluge_control_flush();

	if (squaresScrolled >= areaToScroll) {
		getCurrentUI()->scrollFinished();
	}
	else {
		uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, UI_MS_PER_REFRESH_SCROLLING);
	}
}

void horizontal::setupScroll(int8_t thisScrollDirection, uint8_t thisAreaToScroll, bool scrollIntoNothing,
                             int32_t numSquaresToScroll) {
	scrollDirection = thisScrollDirection;
	areaToScroll = thisAreaToScroll;
	squaresScrolled = thisAreaToScroll - numSquaresToScroll;
	scrollingIntoNothing = scrollIntoNothing;

	uint8_t flags = 0;
	if (thisScrollDirection >= 0) {
		flags |= 1;
	}
	if (thisAreaToScroll == kDisplayWidth + kSideBarWidth) {
		flags |= 2;
	}
	deluge_control_scroll_horizontal(flags);
	renderScroll();
}

void vertical::renderScroll() {
	squaresScrolled++;
	int32_t copyRow = (scrollDirection > 0) ? squaresScrolled - 1 : kDisplayHeight - squaresScrolled;
	int32_t startSquare = (scrollDirection > 0) ? 0 : 1;
	int32_t endSquare = (scrollDirection > 0) ? kDisplayHeight - 1 : 0;

	// matrixDriver.greyoutMinYDisplay = (scrollDirection > 0) ? kDisplayHeight - squaresScrolled : squaresScrolled;

	// Move the scrolling region
	memmove(image[startSquare], image[1 - startSquare],
	        (kDisplayWidth + kSideBarWidth) * (kDisplayHeight - 1) * sizeof(Color));

	// And, bring in a row from the temp image (or from nowhere)
	if (scrollingToNothing) {
		memset(image[endSquare], 0, (kDisplayWidth + kSideBarWidth) * 3);
	}
	else {
		memcpy(image[endSquare], imageStore[copyRow], (kDisplayWidth + kSideBarWidth) * sizeof(Color));
	}

	std::array<Color, kDisplayWidth + kSideBarWidth> colours{};
	for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
		colours[x] = prepareColour(x, endSquare, image[endSquare][x]);
	}
	deluge_control_scroll_vertical(scrollDirection > 0, reinterpret_cast<const DelugeColour*>(colours.data()),
	                               colours.size());
	deluge_control_flush();
}

void vertical::setupScroll(int8_t thisScrollDirection, bool scrollIntoNothing) {
	scrollDirection = thisScrollDirection;
	scrollingToNothing = scrollIntoNothing;
	squaresScrolled = 0;
}

void renderFade(int32_t progress) {
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
			PadLEDs::image[y][x] = Color::transform2(
			    imageStore[y][x], imageStore[y + kDisplayHeight][x], [progress](auto channelA, auto channelB) {
				    int32_t difference = (int32_t)channelB - (int32_t)channelA;
				    uint32_t progressedDifference = rshift_round(difference * progress, 16);
				    return channelA + progressedDifference;
			    });
		}
	}
	sendOutMainPadColours();
	sendOutSidebarColours();
	uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, UI_MS_PER_REFRESH);
}

void recordTransitionBegin(uint32_t newTransitionLength) {
	clearPendingUIRendering();
	transitionLength = newTransitionLength * 44;
	transitionStartTime = AudioEngine::audioSampleTimer;
}

int32_t getTransitionProgress() {
	return ((uint64_t)(AudioEngine::audioSampleTimer - transitionStartTime) * 65536) / transitionLength;
}

void copyBetweenImageStores(Color* __restrict__ dest, Color* __restrict__ source, int32_t destWidth,
                            int32_t sourceWidth, int32_t copyWidth) {
	if (destWidth == sourceWidth && copyWidth >= sourceWidth - 2) {
		memcpy(dest, source, sourceWidth * kDisplayHeight * sizeof(Color));
		return;
	}

	Color* destEndOverall = dest + destWidth * kDisplayHeight;
	for (; dest < destEndOverall; dest += destWidth, source += sourceWidth) {
		memcpy(dest, source, copyWidth * sizeof(Color));
	}
}

void moveBetweenImageStores(uint8_t* dest, uint8_t* source, int32_t destWidth, int32_t sourceWidth, int32_t copyWidth) {

	uint8_t* destEndOverall = dest + destWidth * kDisplayHeight * 3;
	do {
		memmove(dest, source, copyWidth * 3);
		dest += destWidth * 3;
		source += sourceWidth * 3;
	} while (dest < destEndOverall);
}

} // namespace PadLEDs
