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

#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/views/bar_page_layout.h"
#include "hid/button.h"
#include "model/time_signature.h"

class InstrumentClip;
class NoteRow;
class StringBuf;

namespace deluge::gui {

class TimelineView : public RootUI {
public:
	TimelineView() = default;

	void scrollFinished() override;

	TimelineView* toTimelineView() final { return this; }

	virtual uint32_t getMaxZoom() = 0;
	virtual bool calculateZoomPinSquares(uint32_t oldScroll, uint32_t newScroll, uint32_t newZoom,
	                                     uint32_t oldZoom); // Returns false if no animation needed
	virtual uint32_t getMaxLength() = 0;
	virtual bool setupScroll(uint32_t oldScroll); // Returns false if no animation needed
	[[nodiscard]] virtual int32_t getNavSysId() const { return NAVIGATION_CLIP; }

	// By default, animate every row during a zoom transition. A row that renders identically before and after simply
	// animates invisibly, so skipping rows is only ever a micro-optimization (e.g. ArrangerView overrides this to skip
	// empty output rows). SessionView doesn't use this; it does the equivalent a different way, in
	// calculateZoomPinSquares().
	virtual void tellMatrixDriverWhichRowsContainSomethingZoomable();

	ActionResult buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) override;
	void displayZoomLevel(bool justPopup = false);
	ActionResult horizontalEncoderAction(int32_t offset) override;
	void displayScrollPos();
	void displayNumberOfBarsAndBeats(uint32_t number, uint32_t quantization, bool countFromOne,
	                                 char const* tooLongText);
	void initiateXScroll(uint32_t newXScroll, int32_t numSquaresToScroll = kDisplayWidth);
	bool zoomToMax(bool inOnly = false);
	void initiateXZoom(int32_t zoomMagnitude, int32_t newScroll, uint32_t oldZoom);
	void midiLearnFlash() override;

	bool scrollRightToEndOfLengthIfNecessary(int32_t maxLength);

	bool scrollLeftIfTooFarRight(int32_t maxLength);

	void tripletsButtonPressed();
	void setTripletsLEDState();

	[[nodiscard]] int32_t getPosFromSquare(int32_t square, int32_t localScroll = -1) const;
	[[nodiscard]] int32_t getPosFromSquare(int32_t square, int32_t xScroll, uint32_t xZoom) const;
	int32_t getSquareFromPos(int32_t pos, bool* rightOnSquare = nullptr, int32_t localScroll = -1);
	int32_t getSquareFromPos(int32_t pos, bool* rightOnSquare, int32_t xScroll, uint32_t xZoom);
	int32_t getSquareEndFromPos(int32_t pos, int32_t localScroll = -1);
	bool isSquareDefined(int32_t square, int32_t xScroll = -1);
	bool isSquareDefined(int32_t square, int32_t xScroll, uint32_t xZoom);

	[[nodiscard]] bool inTripletsView() const;

	/// The time signature this view lays its grid out by, bar by bar, or nullptr for plain pages.
	[[nodiscard]] virtual const TimeSignature* getLayoutTimeSignature() const { return nullptr; }
	/// The grid's bar-aligned page layout at a zoom; inactive (plain pages) without a time signature, or where a bar
	/// isn't a whole number of columns. Triplets view lays its triplets out within it, from each bar's start.
	[[nodiscard]] BarPageLayout getBarPageLayout(uint32_t xZoom) const;
	/// Where a zoom from oldZoom to newZoom scrolls to: the page holding the one shown.
	[[nodiscard]] int32_t getScrollForZoom(uint32_t oldZoom, uint32_t newZoom) const;
	/// Where the page shown starts: the song's scroll, or with bar pages, the start of the page containing it.
	[[nodiscard]] int32_t getShownScroll() const;
	/// How far apart cross-screen edit repeats notes: a page, or bar by bar, the layout's period (a bar, or the
	/// whole bars on a page).
	[[nodiscard]] uint32_t getCrossScreenEditLevel() const;

	/// Where a position falls among bars, for the counting popups.
	struct BarsAndBeats {
		/// Counting from 0.
		uint32_t bar;
		uint32_t posWithinBar;
		uint32_t beatLength;
	};
	/// By default, bars of the view's time signature (getLayoutTimeSignature()), or of 4/4.
	[[nodiscard]] virtual BarsAndBeats getBarsAndBeats(uint32_t pos) const;
	/// The name of a zoom level, for its popup. By default, the note length a column is.
	virtual void getZoomLevelName(StringBuf& text, uint32_t xZoom) const;

private:
	/// Used when scrolling horizontally to briefly catch on clip's max zoom
	uint32_t delayHorizontalZoomUntil = 0;
	/// Horizontal scroll is only delayed in the direction that clip's max zoom was crossed in.
	/// This is the direction (-1 or +1).
	int8_t delayHorizontalZoomMagnitude;
};

} // namespace deluge::gui

using deluge::gui::TimelineView;
