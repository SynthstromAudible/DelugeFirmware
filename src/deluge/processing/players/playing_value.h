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
#include <optional>

class ParamCollection;
class ModelStackWithAutoParam;
class Song;

namespace deluge::bridge {
struct LaneTarget;
}

namespace deluge::players {

/// @brief [interaction] The value lane @p key of @p collection plays now, from the player bound to it (a collection
///        has one only while its instance plays it); nullopt when no player plays it, and the manager's is the value.
[[nodiscard]] std::optional<int32_t> playingValue(const ParamCollection& collection, int32_t key);

/// @brief [interaction] As playingValue() for the lane at @p address in @p song (found through the AddressIndex).
[[nodiscard]] std::optional<int32_t> playingValue(::Song& song, const project::ParamAddress& address);

/// @brief [interaction] The value lane @p key of @p collection plays now: its player's, where one plays it; else its
///        manager's (a set no player plays now: one not playing, expression, MIDI, the song's).
[[nodiscard]] int32_t shownValue(const ParamCollection& collection, int32_t key);
/// @brief Whether lane @p key of @p collection holds something other than @p neutral: automated (the model's lane has
///        nodes), or its value playing away from @p neutral.
[[nodiscard]] bool containsSomething(const ParamCollection& collection, int32_t key, uint32_t neutral);
/// @copydoc shownValue(const ParamCollection&, int32_t)
[[nodiscard]] int32_t shownValue(const ModelStackWithAutoParam& stack);
/// @brief [interaction] The lane's value at @p pos (an unautomated lane's reads as its view does), or, @p pos negative,
///        the value playing now (shownValue()): the player's where one plays, else the model's.
[[nodiscard]] int32_t valuePossiblyAtPos(ModelStackWithAutoParam& stack, int32_t pos);
/// @copydoc valuePossiblyAtPos(ModelStackWithAutoParam&, int32_t)
[[nodiscard]] int32_t valuePossiblyAtPos(const bridge::LaneTarget& lane, int32_t pos);

/// @brief [interaction] Whether the player playing lane @p key of @p collection overrides it; nullopt when none plays
/// it.
[[nodiscard]] std::optional<bool> playingOverride(const ParamCollection& collection, int32_t key);

/// @brief [interaction] As shownValue() for the lane at @p address in @p song (found through the AddressIndex); 0
///        where @p song holds no such lane.
[[nodiscard]] int32_t shownValue(::Song& song, const project::ParamAddress& address);
/// @brief [interaction] As playingOverride() for the lane at @p address in @p song; nullopt where it holds none.
[[nodiscard]] std::optional<bool> playingOverride(::Song& song, const project::ParamAddress& address);

/// @brief [interaction] As shownValue() for @p lane, a lane its caller resolved just now: by its collection.
[[nodiscard]] int32_t shownValue(const bridge::LaneTarget& lane);
/// @brief [interaction] As playingOverride() for @p lane, a lane its caller resolved just now: by its collection.
[[nodiscard]] std::optional<bool> playingOverride(const bridge::LaneTarget& lane);

/// @brief The collection the interaction hooks read @p lane through: its own. On the host, off the render, a lane
///        whose address names another collection through the AddressIndex is counted (addressIndexSplits): the
///        index's check against a resolution made just now.
[[nodiscard]] ParamCollection* collectionByAddress(const bridge::LaneTarget& lane);

} // namespace deluge::players
