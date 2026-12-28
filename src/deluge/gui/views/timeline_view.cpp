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

#include "gui/views/timeline_view.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/ui/load/load_pattern_ui.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "lib/printf.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include <algorithm>
#include <string.h>

namespace deluge::gui {

void TimelineView::scrollFinished() {
	exitUIMode(UI_MODE_HORIZONTAL_SCROLL);
	// Needed because sometimes we initiate a scroll before reverting an Action, so we need to
	// properly render again afterwards
	uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0);
}

// Virtual function
bool TimelineView::setupScroll(uint32_t oldScroll) {
	memset(PadLEDs::transitionTakingPlaceOnRow, 1, sizeof(PadLEDs::transitionTakingPlaceOnRow));

	renderMainPads(0xFFFFFFFF, PadLEDs::imageStore, &PadLEDs::occupancyMaskStore[kDisplayHeight], true);

	return true;
}

bool TimelineView::calculateZoomPinSquares(uint32_t oldScroll, uint32_t newScroll, uint32_t newZoom, uint32_t oldZoom) {

	int32_t zoomPinSquareBig = ((int64_t)(int32_t)(oldScroll - newScroll) << 16) / (int32_t)(newZoom - oldZoom);

	for (int32_t i = 0; i < kDisplayHeight; i++) {
		PadLEDs::zoomPinSquare[i] = zoomPinSquareBig;
	}

	tellMatrixDriverWhichRowsContainSomethingZoomable();

	return true;
}

void TimelineView::tellMatrixDriverWhichRowsContainSomethingZoomable() {
	memset(PadLEDs::transitionTakingPlaceOnRow, 1, sizeof(PadLEDs::transitionTakingPlaceOnRow));
}

ActionResult TimelineView::buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	using namespace deluge::hid::button;

	// Horizontal encoder button
	if (b == X_ENC) {
		if (on) {
			// Show current zoom level
			if (isNoUIModeActive()) {
				displayZoomLevel();
			}

			enterUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON);
		}

		else {

			if (isUIModeActive(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)) {
				display->cancelPopup();
				exitUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON);
			}
		}
	}

	// Triplets button
	else if (b == TRIPLETS) {
		if (view.tripletsButtonLatches(on)) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			view.sustainLatchButtonAction(on);
		}
		else if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			tripletsButtonPressed();
		}
	}

#ifdef soloButtonX
	// Solo button
	else if (b == solo) {
		if (on) {
			if (isNoUIModeActive()) {
				enterUIMode(UI_MODE_SOLO_BUTTON_HELD);
				indicator_leds::blinkLed(IndicatorLED::SOLO, 255, 1);
			}
		}
		else {
			exitUIMode(UI_MODE_SOLO_BUTTON_HELD);
			indicator_leds::setLedState(IndicatorLED::SOLO, false);
		}
	}

#endif

	else {
		return view.buttonAction(b, on, inCardRoutine);
	}

	return ActionResult::DEALT_WITH;
}

void TimelineView::displayZoomLevel(bool justPopup) {
	DEF_STACK_STRING_BUF(text, 30);
	getZoomLevelName(text, currentSong->xZoom[getNavSysId()]);

	display->displayPopup(text.data(), justPopup ? 3 : 0, true);
}

bool horizontalEncoderActionLock = false;

ActionResult TimelineView::horizontalEncoderAction(int32_t offset) {

	if (sdRoutineLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}

	// These next two, I had here before adding the actual SD lock check / remind-later above. Maybe they're not still
	// necessary? If either was true, wouldn't sdRoutineLock be true also for us to have gotten here?
	if (pendingUIRenderingLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE; // Would possibly prefer to have this case cause it to
		                                                     // still come back later and do it, but oh well
	}
	if (horizontalEncoderActionLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE; // Really wouldn't want to get in here multiple times,
		                                                     // while pre-rendering the waveforms for the new navigation
	}
	horizontalEncoderActionLock = true;

	int32_t navSysId = getNavSysId();

	// exception to usual checks for zooming and scrolling
	// if you're in the note row editor, UI mode auditioning will always be active
	// in addition, if shift is enabled, we allow zooming and scrolling
	bool inNoteRowEditor = getCurrentUI() == &soundEditor && soundEditor.inNoteRowEditor();

	// Encoder button pressed, zoom.
	if (isUIModeActive(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)) {

		// in note row editor we are holding horizontal encoder + auditioning to zoom
		if (isUIModeActiveExclusively(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON) || inNoteRowEditor) {
			int32_t oldXZoom = currentSong->xZoom[navSysId];
			int32_t zoomMagnitude = -offset;
			uint32_t newZoom = zoomMagnitude == -1 ? oldXZoom >> 1 : oldXZoom << 1;
			uint32_t clipLengthMaxZoom = getMaxZoom();

			// When this timer is set, we may need to wait a bit before allowing zooming
			if (delayHorizontalZoomUntil != 0) {
				bool isWithinZoomDelay = util::infinite_a_lt_b(AudioEngine::audioSampleTimer, delayHorizontalZoomUntil);

				// Prevent further zooming in the delayed direction (see below)
				if (isWithinZoomDelay && (delayHorizontalZoomMagnitude == zoomMagnitude)) {
					goto getOut;
				}

				delayHorizontalZoomUntil = 0;
			}

			// Prevent quickly scrolling past the clip's max zoom level
			if (newZoom == clipLengthMaxZoom && delayHorizontalZoomUntil == 0) {
				delayHorizontalZoomUntil = AudioEngine::audioSampleTimer + kShortPressTime;
				delayHorizontalZoomMagnitude = zoomMagnitude;
			}

			// Constrain to zoom limits
			if ((zoomMagnitude == -1 && oldXZoom <= 3)
			    || (zoomMagnitude == 1 && oldXZoom >= std::min<uint32_t>(clipLengthMaxZoom * 16, kMaxZoom))) {
				goto getOut;
			}

			currentSong->xZoom[navSysId] = newZoom;
			int32_t newScroll = getScrollForZoom(oldXZoom, newZoom);

			initiateXZoom(zoomMagnitude, newScroll, oldXZoom);
			displayZoomLevel();
		}
	}

	// Encoder button not pressed, scroll
	else if (isNoUIModeActive() || isUIModeActiveExclusively(UI_MODE_AUDITIONING)) {
		// If shift button not pressed
		// or it's pressed and you're in note row editor
		if (!Buttons::isShiftButtonPressed() || inNoteRowEditor) {

			int32_t newXScroll = currentSong->xScroll[navSysId] + offset * currentSong->xZoom[navSysId] * kDisplayWidth;
			// Bar by bar, a page a detent, whatever its length.
			BarPageLayout layout = getBarPageLayout(currentSong->xZoom[navSysId]);
			if (layout.active()) {
				newXScroll = layout.pageStartAfter(layout.pageStartContaining(currentSong->xScroll[navSysId]), offset);
			}

			// Make sure we don't scroll too far left
			if (newXScroll < 0) {
				newXScroll = 0;
			}

			// Make sure we don't scroll too far right
			if (newXScroll < getMaxLength() || offset < 0) {
				if (newXScroll != currentSong->xScroll[navSysId]) {
					initiateXScroll(newXScroll);
				}
			}
			displayScrollPos();
		}
	}

getOut:
	horizontalEncoderActionLock = false;
	return ActionResult::DEALT_WITH;
}

void TimelineView::displayScrollPos() {

	int32_t navSysId = getNavSysId();
	uint32_t quantization = currentSong->xZoom[navSysId];
	if (navSysId == NAVIGATION_CLIP) {
		quantization *= kDisplayWidth;
	}

	displayNumberOfBarsAndBeats(currentSong->xScroll[navSysId], quantization, true, "FAR");
}

void TimelineView::displayNumberOfBarsAndBeats(uint32_t number, uint32_t quantization, bool countFromOne,
                                               char const* tooLongText) {

	// Bars and beats of the view's time signature, and sixteenths (or the beat, if shorter).
	const BarsAndBeats position = getBarsAndBeats(number);
	const uint32_t oneBeat = position.beatLength;
	const uint32_t oneSubBeat = std::min(oneBeat, currentSong->getBarLength() >> 4);

	uint32_t whichBar = position.bar;

	uint32_t posWithinBar = position.posWithinBar;

	uint32_t whichBeat = posWithinBar / oneBeat;

	uint32_t posWithinBeat = posWithinBar - whichBeat * oneBeat;

	uint32_t whichSubBeat = posWithinBeat / oneSubBeat;

	if (countFromOne) {
		whichBar++;
		whichBeat++;
		whichSubBeat++;
	}

	if (display->haveOLED()) {
		// Three numbers of up to 11 chars each (very long clips have bar counts in the millions) plus " : " twice
		char buffer[40];
		snprintf(buffer, sizeof(buffer), "%d : %d : %d", whichBar, whichBeat, whichSubBeat);
		display->popupTextTemporary(buffer);
	}
	else {
		char text[5];

		uint8_t dotMask = 0b10000000;

		if (whichBar >= 10000) {
			strcpy(text, tooLongText);
		}
		else {
			strcpy(text, "    ");

			if (whichBar < 10) {
				intToString(whichBar, &text[1]);
			}
			else {
				intToString(whichBar, &text[0]);
			}

			if (whichBar < 100) {
				dotMask |= 1 << 2;

				// A beat of two digits (up to 32 in a bar) takes both digits after the bar
				if (whichBeat >= 10) {
					intToString(whichBeat, &text[2]);
				}
				else if (quantization >= oneBeat) {
					text[2] = ' ';
					intToString(whichBeat, &text[3]);
				}
				else {
					intToString(whichBeat, &text[2]);
					dotMask |= 1 << 1;

					intToString(whichSubBeat, &text[3]);
				}
			}
			else if (whichBar < 1000) {
				dotMask |= 1 << 1;

				// Only a beat of one digit fits after the bar
				if (whichBeat < 10) {
					intToString(whichBeat, &text[3]);
				}
				else {
					text[3] = ' ';
				}
			}
		}

		display->displayPopup(text, 3, false, dotMask);
	}
}

TimelineView::BarsAndBeats TimelineView::getBarsAndBeats(uint32_t pos) const {
	const uint32_t fourFourBar = currentSong->getBarLength();
	const TimeSignature* signature = getLayoutTimeSignature();
	const uint32_t oneBar = (signature != nullptr) ? signature->barLength(fourFourBar) : fourFourBar;
	const uint32_t oneBeat = (signature != nullptr) ? fourFourBar / signature->unit : fourFourBar >> 2;
	const uint32_t bar = pos / oneBar;
	return BarsAndBeats{.bar = bar, .posWithinBar = pos - bar * oneBar, .beatLength = oneBeat};
}

void TimelineView::getZoomLevelName(StringBuf& text, uint32_t xZoom) const {
	currentSong->getNoteLengthName(text, xZoom, "-notes", true);
}

// Changes the actual xScroll.
void TimelineView::initiateXScroll(uint32_t newXScroll, int32_t numSquaresToScroll) {

	uint32_t oldXScroll = currentSong->xScroll[getNavSysId()];

	int32_t scrollDirection = (newXScroll > currentSong->xScroll[getNavSysId()]) ? 1 : -1;

	currentSong->xScroll[getNavSysId()] = newXScroll;

	bool anyAnimationToDo = setupScroll(oldXScroll);

	if (anyAnimationToDo) {
		currentUIMode |=
		    UI_MODE_HORIZONTAL_SCROLL; // Must set this before calling PadLEDs::setupScroll(), which might then unset it
		PadLEDs::horizontal::setupScroll(scrollDirection, kDisplayWidth, false, numSquaresToScroll);
	}
}

// Returns whether any zooming took place - I think?
bool TimelineView::zoomToMax(bool inOnly) {
	uint32_t maxZoom = getMaxZoom();
	uint32_t oldZoom = currentSong->xZoom[getNavSysId()];
	if (maxZoom != oldZoom && (!inOnly || maxZoom < oldZoom)) {

		// Zoom to view what's new
		currentSong->xZoom[getNavSysId()] = maxZoom;

		int32_t newScroll = getScrollForZoom(oldZoom, maxZoom);

		initiateXZoom(howMuchMoreMagnitude(maxZoom, oldZoom), newScroll, oldZoom);
		return true;
	}
	else {
		return false;
	}
}

// Puts us into zoom mode. Assumes we've already altered currentSong->xZoom.
void TimelineView::initiateXZoom(int32_t zoomMagnitude, int32_t newScroll, uint32_t oldZoom) {

	memcpy(PadLEDs::imageStore[(zoomMagnitude < 0) ? kDisplayHeight : 0], PadLEDs::image,
	       (kDisplayWidth + kSideBarWidth) * kDisplayHeight * sizeof(RGB));

	uint32_t oldScroll = currentSong->xScroll[getNavSysId()];

	currentSong->xScroll[getNavSysId()] = newScroll;
	bool anyToAnimate = calculateZoomPinSquares(oldScroll, newScroll, currentSong->xZoom[getNavSysId()], oldZoom)
	                    && getCurrentUI() != &loadPatternUI;

	if (anyToAnimate) {

		int32_t storeOffset = (zoomMagnitude < 0) ? 0 : kDisplayHeight;

		renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[storeOffset], &PadLEDs::occupancyMaskStore[storeOffset], true);

		PadLEDs::zoomingIn = (zoomMagnitude < 0);
		PadLEDs::zoomMagnitude = PadLEDs::zoomingIn ? -zoomMagnitude : zoomMagnitude;

		enterUIMode(UI_MODE_HORIZONTAL_ZOOM);
		PadLEDs::recordTransitionBegin(kZoomSpeed);
		PadLEDs::renderZoom();
	}
}

bool TimelineView::scrollRightToEndOfLengthIfNecessary(int32_t maxLength) {

	// If we're not scrolled all the way to the right, go there now
	if (getPosFromSquare(kDisplayWidth) < maxLength) {

		uint32_t displayLength = currentSong->xZoom[getNavSysId()] * kDisplayWidth;

		BarPageLayout layout = getBarPageLayout(currentSong->xZoom[getNavSysId()]);
		if (layout.active()) {
			initiateXScroll(layout.pageStartContaining(maxLength - 1));
		}
		else {
			initiateXScroll((maxLength - 1) / displayLength * displayLength);
		}
		// displayScrollPos();
		return true;
	}
	return false;
}

bool TimelineView::scrollLeftIfTooFarRight(int32_t maxLength) {

	if (getPosFromSquare(0) >= maxLength) {
		BarPageLayout layout = getBarPageLayout(currentSong->xZoom[getNavSysId()]);
		if (layout.active()) {
			initiateXScroll(layout.pageStartAfter(layout.pageStartContaining(currentSong->xScroll[getNavSysId()]), -1));
		}
		else {
			initiateXScroll(currentSong->xScroll[getNavSysId()] - currentSong->xZoom[getNavSysId()] * kDisplayWidth);
		}
		// displayScrollPos();
		return true;
	}
	return false;
}

void TimelineView::tripletsButtonPressed() {

	currentSong->tripletsOn = !currentSong->tripletsOn;
	if (currentSong->tripletsOn) {
		currentSong->tripletsLevel = currentSong->xZoom[getNavSysId()] * 4 / 3;
	}
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	setTripletsLEDState();
}

void TimelineView::setTripletsLEDState() {
	if (view.tripletsLEDShowsLatch()) {
		view.setSustainLatchLEDState();
		return;
	}
	indicator_leds::setLedState(IndicatorLED::TRIPLETS, inTripletsView());
}

namespace {

// Triplets view's pos for a square, zoomed in far enough for triplets (xZoom < tripletsLevel * 2). Blocks of triplets
// count from pos 0.
int32_t tripletPosFromSquare(int32_t square, int32_t xScroll, uint32_t xZoom, uint32_t tripletsLevel) {
	// If zoomed in just a normal amount...
	if (xZoom < tripletsLevel) {
		int32_t prevBlockStart = xScroll / (tripletsLevel * 3) * (tripletsLevel * 3);
		int32_t blockStartRelativeToScroll = (prevBlockStart - xScroll) / 3 * 4; // Negative or 0

		int32_t posRelativeToBlock =
		    ((int32_t)square) * (xZoom * 4 / 3) - blockStartRelativeToScroll; // Relative to block start pos
		uint32_t numBlocksIn = posRelativeToBlock / (tripletsLevel * 4);

		// These two lines affect the resulting "pos" of cols which are "undefined" so they can be detected as such
		uint32_t numTripletsIn = posRelativeToBlock / tripletsLevel;
		if (numTripletsIn % 4 == 3) {
			posRelativeToBlock = (numBlocksIn + 1) * tripletsLevel * 3;
		}
		else {
			posRelativeToBlock -= numBlocksIn * tripletsLevel;
		}

		return posRelativeToBlock + prevBlockStart;
	}
	return xScroll + square * xZoom + (square % 2) * tripletsLevel / 2;
}

// The square holding pos, the inverse of tripletPosFromSquare().
int32_t tripletSquareFromPos(int32_t pos, bool* rightOnSquare, int32_t xScroll, uint32_t xZoom,
                             uint32_t tripletsLevel) {
	int32_t posRelativeToScroll = pos - xScroll;

	if (xZoom < tripletsLevel) {
		int32_t blockStartPos = xScroll / (tripletsLevel * 3) * (tripletsLevel * 3);
		int32_t blockStartRelativeToScroll = blockStartPos - xScroll; // Will be negative or 0
		int32_t posRelativeToBlockStart = pos - blockStartPos;

		if (rightOnSquare) {
			*rightOnSquare =
			    (posRelativeToBlockStart % (xZoom * 4 / 3) == 0); // Will the % be ok if it's negative? No! :O
		}

		int32_t numBlocksIn = divide_round_negative(posRelativeToBlockStart,
		                                            tripletsLevel * 3); // Keep as separate step, for rounding purposes

		int32_t semiFinal = posRelativeToBlockStart + blockStartRelativeToScroll * 4 / 3 + numBlocksIn * tripletsLevel;
		int32_t final = divide_round_negative(semiFinal, xZoom * 4 / 3);
		return final;
	}
	int32_t posRelativeToTripletsStart =
	    posRelativeToScroll % (tripletsLevel * 3); // Will the % be ok if it's negative? No! :O
	if (rightOnSquare) {
		*rightOnSquare = (posRelativeToTripletsStart == 0 || posRelativeToTripletsStart == tripletsLevel * 2);
	}

	if (posRelativeToTripletsStart >= tripletsLevel * 2) {
		posRelativeToTripletsStart -= tripletsLevel * 2;
	}
	return divide_round_negative(posRelativeToScroll - posRelativeToTripletsStart, xZoom);
}

} // namespace

int32_t TimelineView::getPosFromSquare(int32_t square, int32_t xScroll, uint32_t xZoom) const {

	if (inTripletsView() && xZoom < currentSong->tripletsLevel * 2) {
		// Bar by bar: the page holding xScroll, its triplets counting from the start of its bar (or group), and its
		// columns past the bar greyed and all at the bar's end. Squares off the page are the next page's.
		BarPageLayout layout = getBarPageLayout(xZoom);
		if (layout.active()) {
			int32_t pageStart = layout.pageStartContaining(xScroll);
			bool offPage = square >= kDisplayWidth;
			if (offPage) {
				pageStart = layout.pageEnd(pageStart);
				square -= kDisplayWidth;
			}
			auto [segmentStart, segmentEnd] = *layout.segmentContaining(pageStart);
			int32_t pos = segmentStart
			              + tripletPosFromSquare(square, pageStart - segmentStart, xZoom, currentSong->tripletsLevel);
			return offPage ? pos : std::min(pos, segmentEnd);
		}
		return tripletPosFromSquare(square, xScroll, xZoom, currentSong->tripletsLevel);
	}

	// Bar by bar: the page holding xScroll, its columns past the bar greyed and all at the page's end, and squares
	// off the page carrying on from there.
	BarPageLayout layout = getBarPageLayout(xZoom);
	if (layout.active()) {
		int32_t pageStart = layout.pageStartContaining(xScroll);
		if (square < layout.liveColumns(pageStart)) {
			return pageStart + square * static_cast<int32_t>(xZoom);
		}
		int32_t pageEnd = layout.pageEnd(pageStart);
		return pageEnd + std::max<int32_t>(square - kDisplayWidth, 0) * static_cast<int32_t>(xZoom);
	}

	return xScroll + square * xZoom;
}

int32_t TimelineView::getPosFromSquare(int32_t square, int32_t xScroll) const {

	int32_t navSys = getNavSysId();

	if (xScroll == -1) {
		xScroll = currentSong->xScroll[navSys]; // Sets default
	}

	uint32_t xZoom = currentSong->xZoom[navSys];

	return getPosFromSquare(square, xScroll, xZoom);
}

int32_t TimelineView::getSquareFromPos(int32_t pos, bool* rightOnSquare, int32_t xScroll, uint32_t xZoom) {

	int32_t posRelativeToScroll = pos - xScroll;

	if (inTripletsView() && xZoom < currentSong->tripletsLevel * 2) {
		BarPageLayout layout = getBarPageLayout(xZoom);
		if (layout.active()) {
			// As getPosFromSquare(): past what the page shows, the next page's squares, from kDisplayWidth.
			int32_t pageStart = layout.pageStartContaining(xScroll);
			int32_t firstSquare = 0;
			if (pos >= getPosFromSquare(kDisplayWidth, pageStart, xZoom)) {
				pageStart = layout.pageEnd(pageStart);
				firstSquare = kDisplayWidth;
			}
			int32_t segmentStart = std::get<0>(*layout.segmentContaining(pageStart));
			return firstSquare
			       + tripletSquareFromPos(pos - segmentStart, rightOnSquare, pageStart - segmentStart, xZoom,
			                              currentSong->tripletsLevel);
		}
		return tripletSquareFromPos(pos, rightOnSquare, xScroll, xZoom, currentSong->tripletsLevel);
	}

	BarPageLayout layout = getBarPageLayout(xZoom);
	if (layout.active()) {
		const auto zoom = static_cast<int32_t>(xZoom);
		int32_t pageStart = layout.pageStartContaining(xScroll);
		int32_t pageEnd = layout.pageEnd(pageStart);
		if (pos >= pageEnd) {
			if (rightOnSquare) {
				*rightOnSquare = ((pos - pageEnd) % zoom) == 0;
			}
			return kDisplayWidth + (pos - pageEnd) / zoom;
		}
		int32_t posRelativeToPage = pos - pageStart;
		if (rightOnSquare) {
			*rightOnSquare = (posRelativeToPage >= 0 && (posRelativeToPage % zoom) == 0);
		}
		return divide_round_negative(posRelativeToPage, zoom);
	}

	if (rightOnSquare) {
		*rightOnSquare = (posRelativeToScroll >= 0
		                  && (posRelativeToScroll % xZoom) == 0); // Will the % be ok if it's negative? No! :O
	}

	// Have to divide the two things separately before subtracting, otherwise negative results get rounded the wrong
	// way!
	return divide_round_negative(pos - xScroll, xZoom);
}

int32_t TimelineView::getSquareFromPos(int32_t pos, bool* rightOnSquare, int32_t xScroll) {

	int32_t navSys = getNavSysId();

	if (xScroll == -1) {
		xScroll = currentSong->xScroll[navSys]; // Defaults to main currentSong->xScroll
	}

	uint32_t xZoom = currentSong->xZoom[navSys];

	return getSquareFromPos(pos, rightOnSquare, xScroll, xZoom);
}

int32_t TimelineView::getSquareEndFromPos(int32_t pos, int32_t localScroll) {
	bool rightOnSquare;
	int32_t square = getSquareFromPos(pos, &rightOnSquare, localScroll);
	if (!rightOnSquare) {
		square++;
	}
	return square;
}

bool TimelineView::isSquareDefined(int32_t square, int32_t xScroll, uint32_t xZoom) {
	if (!inTripletsView()) {
		BarPageLayout layout = getBarPageLayout(xZoom);
		if (layout.active()) {
			// The columns past the bar on its page; squares off the page are another page's.
			return square < layout.liveColumns(layout.pageStartContaining(xScroll)) || square >= kDisplayWidth;
		}
		return true;
	}
	// Bar by bar, the columns past the bar are at its end too, so take no time.
	if (xZoom > currentSong->tripletsLevel && !getBarPageLayout(xZoom).active()) {
		return true;
	}
	return (getPosFromSquare(square + 1, xScroll, xZoom) > getPosFromSquare(square, xScroll, xZoom));
}

// Deprecate this.
bool TimelineView::isSquareDefined(int32_t square, int32_t xScroll) {
	if (xScroll == -1) {
		xScroll = currentSong->xScroll[getNavSysId()];
	}
	return isSquareDefined(square, xScroll, currentSong->xZoom[getNavSysId()]);
}

bool TimelineView::inTripletsView() const {
	return (supportsTriplets() && currentSong->tripletsOn);
}

int32_t TimelineView::getShownScroll() const {
	int32_t navSysId = getNavSysId();
	int32_t xScroll = currentSong->xScroll[navSysId];
	BarPageLayout layout = getBarPageLayout(currentSong->xZoom[navSysId]);
	return layout.active() ? layout.pageStartContaining(xScroll) : xScroll;
}

int32_t TimelineView::getScrollForZoom(uint32_t oldZoom, uint32_t newZoom) const {
	int32_t xScroll = currentSong->xScroll[getNavSysId()];
	BarPageLayout newLayout = getBarPageLayout(newZoom);
	if (newLayout.active()) {
		// The page holding the one shown, so a zoom stays in the bar it was in.
		BarPageLayout oldLayout = getBarPageLayout(oldZoom);
		return newLayout.pageStartContaining(oldLayout.active() ? oldLayout.pageStartContaining(xScroll) : xScroll);
	}
	return xScroll / (newZoom * kDisplayWidth) * (newZoom * kDisplayWidth);
}

uint32_t TimelineView::getCrossScreenEditLevel() const {
	// Cross-screen edit is the clip's, at the clip's zoom, as it has always been taken.
	uint32_t xZoom = currentSong->xZoom[NAVIGATION_CLIP];
	BarPageLayout layout = getBarPageLayout(xZoom);
	if (layout.active()) {
		return layout.period();
	}
	return xZoom * kDisplayWidth;
}

// BarPageLayout counts a page's columns itself, to stay free of the firmware's headers.
static_assert(kDisplayWidth == 16, "BarPageLayout assumes 16 columns a page");

BarPageLayout TimelineView::getBarPageLayout(uint32_t xZoom) const {
	const TimeSignature* signature = getLayoutTimeSignature();
	if (signature == nullptr) {
		return BarPageLayout{PageSegments{}, xZoom};
	}
	return BarPageLayout{pageSegmentsFor(*signature, currentSong->getBarLength(), xZoom), xZoom};
}

void TimelineView::midiLearnFlash() {
	uiNeedsRendering(this, 0, 0xFFFFFFFF);
}

} // namespace deluge::gui
