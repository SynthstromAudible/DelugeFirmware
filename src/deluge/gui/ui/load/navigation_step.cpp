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

#include "gui/ui/load/navigation_step.h"

namespace deluge::gui {

namespace {

/// From @p i, on by @p offset while the entry is a preset in the song being skipped: past the end to the start and
/// before the start to the end, each a wrap, the skipping ending at the second.
Land walkFrom(std::span<const NavigationItem> items, int32_t i, int32_t offset, bool skipInSong, int32_t wraps) {
	const auto size = static_cast<int32_t>(items.size());
	if (offset == 0) {
		offset = 1; // a stride of nothing would never leave a preset in the song
	}
	for (;;) {
		if (i < 0) {
			++wraps;
			i = size - 1;
		}
		else if (i >= size) {
			++wraps;
			i = 0;
		}
		if (skipInSong && items[i].inSong && wraps < 2) {
			i += offset;
			continue;
		}
		return Land{.index = i, .wraps = wraps, .windowWraps = wraps};
	}
}

} // namespace

NavigationDecision decideNavigation(std::span<const NavigationItem> items, int32_t start, bool startListed,
                                    int32_t offset, bool skipInSong) {
	const auto size = static_cast<int32_t>(items.size());
	const bool forward = offset >= 0;
	if (offset == 0) {
		offset = 1;
	}
	// Main's first read: the entries past the name, the name itself left out.
	const int32_t begin = forward ? (startListed ? start + 1 : start) : 0;
	const int32_t end = forward ? size : start;
	// Whether any entry lies on the name's other side: then off the read's far end main reads the folder again.
	const bool otherSide = forward ? start > 0 : (startListed ? start + 1 : start) < size;
	int32_t wraps = 0;
	if (begin < end) {
		int32_t i = forward ? begin : end - 1;
		for (;;) {
			if (i < begin || i >= end) {
				++wraps;
				if (otherSide) {
					break; // read again from the far end
				}
				i = forward ? begin : end - 1;
			}
			if (skipInSong && items[i].inSong && wraps < 2) {
				i += offset;
				continue;
			}
			return Land{.index = i, .wraps = wraps, .windowWraps = wraps};
		}
	}
	else {
		wraps = 1; // nothing past the name: main reads again from the far end, a wrap
	}
	// The whole folder, from its far end.
	if (size == 0 || (size == 1 && items[0].isOld)) {
		return GetOut{};
	}
	const Land land = walkFrom(items, forward ? 0 : size - 1, offset, skipInSong, wraps);
	return Land{.index = land.index, .wraps = land.wraps, .windowWraps = land.wraps - wraps};
}

NavigationDecision movePile(std::span<const NavigationItem> items, int32_t landed, int32_t offset, bool skipInSong,
                            int32_t wrapped) {
	if (items.empty()) {
		return GetOut{};
	}
	return walkFrom(items, landed + offset, offset, skipInSong, wrapped);
}

} // namespace deluge::gui
