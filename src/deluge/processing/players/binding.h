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

#include "processing/players/played_set.h"
#include "project/lane_play.h"
#include <cstdint>
#include <optional>

class ParamCollection;

namespace deluge::players {

/// @brief What a clip or row hands its player each time it processes its position: what its manager took.
struct Advance {
	int32_t ticks_since_last{};
	Position at;                               ///< the clip's or row's position, its loop's length and direction
	project::lane_play::Recording recording{}; ///< recording now, and where playback will cut
};

/// @brief What is bound to a collection's published set: told when the collection goes, before its snapshots are
///        freed, so it stops reading them.
class Binding {
public:
	/// @brief [interaction] or [render] @p collection is going (the render held off, or out of its reach).
	virtual void sourceGone(const ParamCollection& collection) = 0;
	/// @brief [render] Step each automated lane due by now, as the manager stepped its sets: its own countdown to the
	///        next event (the minimum over its lanes), the drift-back written while recording.
	/// @return The ticks to its next event, or nothing when no lane it plays is automated (a manager with no automation
	///         is not stepped, and gives the clip no next event).
	virtual std::optional<int32_t> advance(const struct Advance& advance) = 0;
	/// @brief [render] Step the set this binding plays from @p collection: one that keeps a schedule per set (the
	///        expression player's rows, each at its own position) steps that set alone; the rest step all they play.
	virtual std::optional<int32_t> advance_set(const ParamCollection& /*collection*/, const struct Advance& advance) {
		return this->advance(advance);
	}
	/// @brief [interaction] @p collection's lanes changed (a lane made): a binding that keys its slots by lane re-keys
	///        at once, so a write in the same edit reaches it.
	virtual void keys_changed(const ParamCollection& /*collection*/) {}
	/// @brief Whether it keeps a schedule per set (the clip player): a step asks it for each set it plays, not once.
	[[nodiscard]] virtual bool schedules_per_set() const { return false; }
	/// @brief [render] Whether any lane it plays is automated (advance() would step something): a clip or row with
	///        none, and no automated expression, is not stepped, as a manager with no automation was not.
	[[nodiscard]] virtual bool has_automation() = 0;
	/// @brief The countdown to @p collection's next event was cut short (its automation changed, a seek, a ping-pong,
	///        a publish): the player steps the set it plays the collection in at its next advance.
	virtual void schedule_now(const ParamCollection& collection) = 0;
	/// @brief Play turned round on @p collection (a ping-pong): the player turns each interpolation of the set it plays
	///        the collection in, as the manager turns its own.
	virtual void pingponged(const ParamCollection& collection) = 0;
	/// @brief The countdown to the manager's next event was cut short: the player looks at its sets at its next
	/// advance.
	virtual void schedule_all_now() = 0;
	/// @brief [render] Play turned round on every set it plays (a ping-pong of its owner): each set's interpolations
	///        turn and each set steps at the next advance. Default: the step alone.
	virtual void pingponged_all() { schedule_all_now(); }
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

protected:
	~Binding() = default;
};

} // namespace deluge::players
