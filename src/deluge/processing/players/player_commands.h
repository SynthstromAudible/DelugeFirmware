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

#include "project/param_address.h"

#include <cstdint>

class ParamCollection;
class Song;

namespace deluge::bridge {
struct LaneTarget;
}

namespace deluge::players {

/// @brief [interaction] A value the snapshot must not hold, for the player of a lane: what a knob, a
/// learned
///        CC or a cable does to the played value while playing, which the executor owns (north star).
struct PlayerCommand {
	enum class Kind : uint8_t {
		OVERRIDE,  ///< `value` plays, overriding the lane from `overriding` (a sample time) until a node
		LATCH,     ///< `value` plays, latched (recording) until the next node
		TEMPORARY, ///< `value` plays; the base and the lane are unchanged (stutter's end, an edit at the playhead)
		CANCEL_OVERRIDES, ///< the lane follows its nodes again
	};
	Kind kind{Kind::OVERRIDE};
	/// The collection, compared by address with those players are bound to, never dereferenced otherwise.
	ParamCollection* collection{};
	uint32_t serial{}; ///< the collection's serial(), so a collection reused at the same address is not mistaken
	int32_t key{};
	int32_t value{};
	uint32_t overriding{};      ///< OVERRIDE: when the override began, as the kernel's PlayState holds it
	bool keeps_interpolation{}; ///< TEMPORARY: the cursor keeps moving as it was (an edit away from the playhead)
};

/// @brief [interaction] Tell the player of lane @p key of @p collection, if one is bound, that it now plays @p value
///        (overriding from @p overriding, for an OVERRIDE), as @p kind says: applied at once with the render held off.
///        Nothing when no player reads it.
void postPlayed(ParamCollection& collection, int32_t key, PlayerCommand::Kind kind, int32_t value,
                uint32_t overriding = 0, bool keeps_interpolation = false);
/// @brief [interaction] As postPlayed() for the lane at @p address in @p song (found through the AddressIndex); nothing
///        where @p song holds no such lane.
void postPlayed(::Song& song, const project::ParamAddress& address, PlayerCommand::Kind kind, int32_t value,
                uint32_t overriding = 0, bool keeps_interpolation = false);
/// @brief [interaction] As postPlayed() for @p lane: by its address where it has one, else by its collection.
void postPlayed(const bridge::LaneTarget& lane, PlayerCommand::Kind kind, int32_t value, uint32_t overriding = 0,
                bool keeps_interpolation = false);

} // namespace deluge::players
