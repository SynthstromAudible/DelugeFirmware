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

#include "processing/players/binding.h"
#include "processing/players/played_set.h"
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::players {

/// @brief A player's countdown to its next event, and the ticks since it last looked at its sets, as its manager kept.
struct Schedule {
	int32_t ticks_til_next{};
	int32_t ticks_skipped{};
	Position at; ///< where it last played (its bind or its last advance)
};

/// @brief Apply @p command to its slot of @p set (a player's played-value write: override, latch, temporary, cancel).
void applyCommand(PlayedSetCore& set, const struct PlayerCommand& command);
/// @brief Seek slot @p key of @p set to @p where, as a manager's seek of its lane (mirrored by the player).
void seekSlot(PlayedSetCore& set, int32_t key, const project::lane_play::Context& where);
/// @brief Grab slot @p key of @p set's value at @p pos of a loop @p length, as a manager's grab.
void grabSlot(PlayedSetCore& set, int32_t key, int32_t pos, int32_t length);

/// @brief The step and tick semantics every player shares: one owner's schedule over the sets it hands in, stepped as
///        ParamManagerForTimeline::processCurrentPos stepped its collections (their countdowns, tick interpolation
///        where it may not interpolate, the recording's drift-back). An owner differs only in its sets, how it indexes
///        their slots and what it does with their changes (its ChangeSink).
class LaneEngine {
public:
	/// @brief [render] Step every set due by now, in the order given.
	/// @return The ticks to the owner's next event; nullopt when none of @p sets is automated.
	std::optional<int32_t> advance(const Advance& advance, std::span<PlayedSetCore* const> sets);
	/// @brief [render] Move each interpolating slot of @p sets on by @p samples.
	void tick_samples(int32_t samples, std::span<PlayedSetCore* const> sets);
	/// @brief Whether any of @p sets has an automated lane (a set read from the model recounted first).
	[[nodiscard]] bool has_automation(std::span<PlayedSetCore* const> sets);
	/// @brief A bind at @p at: the sets step at the next advance.
	void reset(const Position& at);
	/// @brief A bind that takes a manager's schedule as it stands (its countdown and the ticks it skipped), so the
	/// owner
	///        steps when that manager would have.
	void take_schedule(const Position& at, int32_t ticks_til_next, int32_t ticks_skipped) {
		schedule_ = {.ticks_til_next = ticks_til_next, .ticks_skipped = ticks_skipped, .at = at};
	}
	/// @brief The owner steps at its next advance (a countdown cut short).
	void schedule_now() { schedule_.ticks_til_next = 0; }
	/// @brief Where the owner last played: its bind, or its last advance.
	[[nodiscard]] const Position& at() const { return schedule_.at; }

private:
	Schedule schedule_;
};

} // namespace deluge::players
