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
/// @brief The edit of one lane's clip value (#5425's layered editing): the lane's nodes keep their offsets, so an
/// automated curve moves with it. Its step holds the lane's pair, never an inverse, and a turn's run is one step.

#include "base/error.h"
#include "model/edits/edit.h"
#include "project/param_address.h"

import std.compat;

namespace deluge::edits {

/// @brief Make @p value the clip value of the lane at an address, unclamped: what it plays where it has no automation,
/// and what its automation's offsets are from. A route the set lacks is made; one left with no strength, no automation
/// and no baseline is taken out (#5425's delete-at-zero). Its step's pairs undo it: the lane's, and the set's manager
/// for a route it made or took out (its cable list, the route's polarity in it).
class SetClipValue final : public Edit {
public:
	/// @param address  The lane.
	/// @param value    Its clip value, unclamped.
	/// @param polarity A route the edit makes takes it; none takes its source's default.
	SetClipValue(project::ParamAddress address, int64_t value, std::optional<uint8_t> polarity = {})
	    : address_(address), value_(value), polarity_(polarity) {}

	/// A route the set lacks needs its slot: refused with Error::TooManyPatchCables, changing nothing, without one.
	[[nodiscard]] Error apply(Context& ctx) override;

	/// The lane it edits.
	[[nodiscard]] const project::ParamAddress& address() const noexcept { return address_; }

private:
	project::ParamAddress address_;
	int64_t value_;
	std::optional<uint8_t> polarity_;
};

} // namespace deluge::edits
