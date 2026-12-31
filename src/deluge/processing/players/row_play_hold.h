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

#pragma once

#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "playback/move_section.h"

import std.compat;

namespace deluge::players {

/// @brief [task] The render held off for the scope where the caller is off it and not already holding it: a row's play
///        state is the render's, and a claim of its player unheld goes nowhere (ClipPlayer::claim()), leaving the
///        write to a scratch. Nothing is allocated under the hold, and its span is timed as "row-player hold". Inside
///        a hold already open (an outer RowPlayHold or section), and on the render, it opens nothing: the outermost
///        hold is the one timed.
class RowPlayHold {
public:
	RowPlayHold() {
		if (!memory::onRenderTier() && deluge_audio_excluded_depth() == 0) {
			held_.emplace();
		}
	}
	RowPlayHold(const RowPlayHold&) = delete;
	RowPlayHold& operator=(const RowPlayHold&) = delete;

private:
	/// Ended in reverse: the span, then the render runs again.
	struct Held {
		AudioExcludedSection section;
		memory::NoAllocationScope no_allocation;
		playback::MaskedSpan span{"row-player hold"};
	};
	std::optional<Held> held_;
};

} // namespace deluge::players
