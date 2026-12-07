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

#include <cstdint>
#include <optional>

class ParamCollection;
namespace deluge::project::lane_play {
struct PlayState;
struct Context;
} // namespace deluge::project::lane_play

namespace deluge::players {

/// @brief What is bound to a collection's published set: told when the collection goes, before its snapshots are
///        freed, so it stops reading them.
class Binding {
public:
	/// @brief [interaction] or [render] @p collection is going (the render held off, or out of its reach).
	virtual void sourceGone(const ParamCollection& collection) = 0;
	/// @brief [render] The manager stepped lane @p key of @p collection at @p where: the player steps its own cursor
	///        on the lane there too (shadow, P5-4a2b1b Task 3).
	/// @param plays_published Whether the lane is the published one (not a working copy), as the manager played it.
	/// @param copy_written Whether the manager's step wrote the lane's working copy (the recording drift-back): the
	///        player then takes the manager's cursor, @p manager, since one lane has one writer.
	virtual void stepped(const ParamCollection& collection, int32_t key, const project::lane_play::Context& where,
	                     bool plays_published, bool copy_written, const project::lane_play::PlayState& manager) = 0;
	/// @brief The manager sought lane @p key of @p collection at @p where (a playhead move, a clip's position set): the
	///        player seeks its cursor there too. [interaction] only with the render held off.
	virtual void sought(const ParamCollection& collection, int32_t key, const project::lane_play::Context& where) = 0;
	/// @brief The manager grabbed lane @p key's value at @p pos of a loop @p length long: the player does too.
	virtual void grabbed(const ParamCollection& collection, int32_t key, int32_t pos, int32_t length) = 0;
	/// @brief The value the player plays on lane @p key of @p collection, if it has a slot for it.
	[[nodiscard]] virtual std::optional<int32_t> played(const ParamCollection& collection, int32_t key) const = 0;
	/// @brief Whether the player's cursor on lane @p key of @p collection overrides it (or latches).
	[[nodiscard]] virtual bool overriding(const ParamCollection& collection, int32_t key) const = 0;
	/// @brief Apply @p command, for a lane of a collection it is bound to. [interaction] only with the render held off.
	virtual void apply(const struct PlayerCommand& command) = 0;
	/// @brief [render] The manager ticked @p collection's interpolation by @p ticks.
	virtual void ticked_ticks(const ParamCollection& collection, int32_t ticks) = 0;

protected:
	~Binding() = default;
};

} // namespace deluge::players
