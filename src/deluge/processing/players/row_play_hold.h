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

/// @brief [task] The render held off for the scope where the caller is off it: a row's play state is the render's, and
///        a claim of its player unheld goes nowhere (ClipPlayer::claim()), leaving the write to a scratch. Nothing is
///        allocated in the scope. Where the caller holds no section yet, it takes one and times its span as
///        "row-player hold"; inside one already open (an outer RowPlayHold, a MoveSection, a bare section), it takes
///        no second and times no span of its own. On the render it does nothing.
class RowPlayHold {
public:
	RowPlayHold() {
		if (memory::onRenderTier()) {
			return;
		}
		no_allocation_.emplace();
		if (deluge_audio_excluded_depth() == 0) {
			held_.emplace();
		}
	}
	RowPlayHold(const RowPlayHold&) = delete;
	RowPlayHold& operator=(const RowPlayHold&) = delete;

private:
	/// Ended in reverse: the span, then the render runs again.
	struct Held {
		AudioExcludedSection section;
		playback::MaskedSpan span{"row-player hold"};
	};
	/// A depth, so nested scopes are safe: ends last.
	std::optional<memory::NoAllocationScope> no_allocation_;
	std::optional<Held> held_;
};

} // namespace deluge::players
