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

/// @file
/// @brief The edit of one baseline (Track Link): a control of a linked track's lane makes its value the baseline,
/// every clip of the track following with its offset kept. A turn's run is one undo step, undone by its pairs: the
/// owner's baselines, and a route's clear's cables as their sets' records. A preset save between the edit and its undo
/// moves the baselines the undo gives back by the save's move; what an int32 cannot hold moves the owner's lanes.

#include "base/error.h"
#include "model/edits/edit.h"
#include "project/baseline_address.h"

import std.compat;

namespace deluge::edits {

/// @brief Make @p value the baseline at @p at: an engine param's, a route's (with its polarity) or a CC's. Every clip
/// of the owner keeps its offset, so each value moves with it.
///
/// Its step holds the owner's baselines' versions either side, and the sets a route's clear took cables out of (their
/// records' versions, with those cables' lanes): undo restores them, refused where a set they give back a cable has no
/// slot for it now. A CC the edit gave a clip lacking it stays after the undo (#5425's).
class SetBaseline final : public Edit {
public:
	/// @param at       The baseline.
	/// @param value    Its new value: a param's, a route's amount (0 erases the route) or a CC's (0 erases it).
	/// @param polarity A route's new polarity; none keeps the route's.
	SetBaseline(project::BaselineAddress at, int32_t value, std::optional<uint8_t> polarity = {})
	    : at_(at), value_(value), polarity_(polarity) {}

	/// A route's strength set nonzero needs every set of the owner to patch within a voice's routes, else it is refused
	/// with Error::TooManyPatchCables, changing nothing. A clear needs no slot: it takes out each set's cable of the
	/// route holding nothing of its own.
	[[nodiscard]] Error apply(Context& ctx) override;

private:
	project::BaselineAddress at_;
	int32_t value_;
	std::optional<uint8_t> polarity_;
};

} // namespace deluge::edits
