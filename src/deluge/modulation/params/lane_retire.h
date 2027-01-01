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

import std;

namespace deluge::modulation {

struct LaneSnapshot;

/// @brief How a collection's lane slot retires a snapshot: the snapshot goes on the engine's retire list, into room
///        reserved first, and lets go of its lanes when it is reclaimed (each going with the last snapshot holding
///        it). Defined in lane_publication.cpp.
struct LaneRetire {
	/// @brief The retires @p old and its lanes @p successor does not share take.
	[[nodiscard]] static std::size_t room_for(const LaneSnapshot& old, const LaneSnapshot* successor) noexcept;
	static void reserve(std::size_t n);
	static void retire(LaneSnapshot* old, const LaneSnapshot* successor) noexcept;
};

/// @brief Frees a snapshot, letting go of its lanes: what a slot holding one at its own end frees.
struct LaneSnapshotDelete {
	void operator()(LaneSnapshot* snapshot) const noexcept;
};

} // namespace deluge::modulation
