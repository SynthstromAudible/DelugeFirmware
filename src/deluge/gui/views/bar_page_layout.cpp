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

#include "gui/views/bar_page_layout.h"

#include <algorithm>

namespace deluge::gui {

namespace {
// Columns on a page. The grid's width, kDisplayWidth, kept here so this stays free of the firmware's headers.
constexpr int32_t kColumns = 16;
} // namespace

PageSegments pageSegmentsFor(const TimeSignature& signature, uint32_t fourFourBarLength, uint32_t xZoom) {
	PageSegments segments;
	if (signature.isDefault() || !signature.isValid() || xZoom == 0) {
		return segments;
	}
	const auto zoom = static_cast<int32_t>(xZoom);
	const int32_t page = zoom * kColumns;
	const auto bar = static_cast<int32_t>(signature.barLength(fourFourBarLength));
	// Pages start on a column, so a bar that ends part way through one can't be laid out
	if (bar == 0 || bar % zoom != 0) {
		return segments;
	}

	auto add = [&](int32_t length) { segments.lengths[segments.numSegments++] = length; };

	if (bar <= page) {
		// Short bars: as many whole bars as fit share a page
		add(page / bar * bar);
		return segments;
	}
	if (signature.numGroups == 0) {
		// Long bars: each bar starts a page
		add(bar);
		return segments;
	}

	// Long bars with grouping: a group starts a new page unless it fits on the page with the groups before it
	int32_t packed = 0;
	for (int32_t i = 0; i < signature.numGroups; i++) {
		const auto group = static_cast<int32_t>(signature.groupLength(i, fourFourBarLength));
		if (packed > 0 && packed + group > page) {
			add(packed);
			packed = 0;
		}
		packed += group;
	}
	add(packed);

	// A group can end part way through a column, which a page can't start at
	for (int32_t i = 0; i < segments.numSegments; i++) {
		if (segments.lengths[i] % zoom != 0) {
			return PageSegments{};
		}
	}
	return segments;
}

BarPageLayout::BarPageLayout(const PageSegments& segments, uint32_t xZoom)
    : segments_(segments), xZoom_(static_cast<int32_t>(xZoom)), pageLength_(static_cast<int32_t>(xZoom) * kColumns) {
	for (int32_t i = 0; i < segments_.numSegments; i++) {
		period_ += segments_.lengths[i];
	}
	if (period_ == 0 || pageLength_ == 0) {
		segments_.numSegments = 0;
		period_ = 0;
	}
}

std::optional<std::tuple<int32_t, int32_t>> BarPageLayout::segmentContaining(int32_t pos) const {
	if (!active()) {
		return std::nullopt;
	}
	int32_t start = pos / period_ * period_;
	for (int32_t i = 0; i < segments_.numSegments; i++) {
		const int32_t end = start + segments_.lengths[i];
		if (pos < end) {
			return std::tuple{start, end};
		}
		start = end;
	}
	return std::nullopt; // Not reached: the segments add up to the period
}

int32_t BarPageLayout::pageStartContaining(int32_t pos) const {
	pos = std::max<int32_t>(pos, 0);
	if (auto segment = segmentContaining(pos)) {
		const int32_t start = std::get<0>(*segment);
		return start + (pos - start) / pageLength_ * pageLength_;
	}
	return pos / pageLength_ * pageLength_;
}

int32_t BarPageLayout::pageEnd(int32_t pageStart) const {
	if (auto segment = segmentContaining(pageStart)) {
		return std::min(pageStart + pageLength_, std::get<1>(*segment));
	}
	return pageStart + pageLength_;
}

int32_t BarPageLayout::liveColumns(int32_t pageStart) const {
	return (pageEnd(pageStart) - pageStart) / xZoom_;
}

int32_t BarPageLayout::pageStartAfter(int32_t pageStart, int32_t pages) const {
	for (; pages > 0; pages--) {
		pageStart = pageEnd(pageStart);
	}
	for (; pages < 0 && pageStart > 0; pages++) {
		pageStart = pageStartContaining(pageStart - 1);
	}
	return pageStart;
}

} // namespace deluge::gui
