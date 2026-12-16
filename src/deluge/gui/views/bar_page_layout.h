/*
 * Copyright © 2026 Mark Adams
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

#include "model/time_signature.h"

#include <array>
#include <cstdint>
#include <optional>
#include <tuple>

namespace deluge::gui {

/// How the grid splits up the repeating part of a time signature (a bar, or several short bars). Each segment starts on
/// a new page and takes as many pages as it needs; the columns left over on its last page are greyed out.
struct PageSegments {
	/// How many entries of lengths are in use. 0 means the grid uses plain 16-column pages.
	int32_t numSegments = 0;
	/// Segment lengths, in ticks.
	std::array<int32_t, kMaxTimeSignatureGroups> lengths{};
};

/// Splits a time signature's bars into page segments at a zoom (ticks per column):
/// - a bar that fits on a page: as many whole bars as fit make one segment;
/// - a longer bar without grouping: the bar is one segment;
/// - a longer bar with grouping: consecutive groups share a segment while they fit on a page, and a group longer
///   than a page is a segment of its own.
/// Inactive for 4/4 without grouping, and when a bar or a segment isn't a whole number of columns.
PageSegments pageSegmentsFor(const TimeSignature& signature, uint32_t fourFourBarLength, uint32_t xZoom);

/// Where the grid's pages start and how many of their columns are live, for a layout repeating every period. When
/// inactive, pages are the plain 16 columns they have always been. Positions are in ticks, and >= 0.
class BarPageLayout {
public:
	BarPageLayout(const PageSegments& segments, uint32_t xZoom);

	[[nodiscard]] bool active() const { return segments_.numSegments > 0; }
	/// The length the layout repeats at: a bar, or the whole bars on a page. Only meaningful when active.
	[[nodiscard]] int32_t period() const { return period_; }
	[[nodiscard]] int32_t pageStartContaining(int32_t pos) const;
	/// The end of the page starting at pageStart, which is where the next page starts.
	[[nodiscard]] int32_t pageEnd(int32_t pageStart) const;
	[[nodiscard]] int32_t liveColumns(int32_t pageStart) const;
	/// The start of the page this many pages after (or, if negative, before) pageStart, stopping at 0.
	[[nodiscard]] int32_t pageStartAfter(int32_t pageStart, int32_t pages) const;

private:
	/// The start and end of the segment holding pos, in ticks, or nothing when inactive.
	[[nodiscard]] std::optional<std::tuple<int32_t, int32_t>> segmentContaining(int32_t pos) const;

	PageSegments segments_;
	int32_t xZoom_;
	int32_t pageLength_;
	int32_t period_ = 0;
};

} // namespace deluge::gui
