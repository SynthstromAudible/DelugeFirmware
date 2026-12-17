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

#include "serialization/value.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

/// @file
/// @brief A slot chain's state: its slots by stable id, each its kind and the effect's own state. Plain data, so an
/// owner's state can hold one without the chain's CLAP machinery.
namespace deluge::effects {

/// @brief The most slots a chain holds.
inline constexpr std::size_t kMaxSlots = 8;
/// @brief A slot's id: stable across reorders, never reused within a chain's life.
using SlotId = uint8_t;

/// @brief One slot as a state holds it: its id, its kind's CLAP id (empty: an empty slot) and the effect's state.
struct SlotState {
	SlotId id = 0;
	std::string kind; ///< e.g. "deluge.fx.svf"; owned, so a kind read from a file and not known here is kept.
	serialization::Value state = serialization::Value::make_map(); ///< The effect's own (deluge.state-tree); may nest.
	bool operator==(const SlotState&) const = default;
};

/// @brief A chain's state: its slots in processing order.
struct ChainState {
	std::array<SlotState, kMaxSlots> slots{}; ///< The first count, in processing order.
	uint8_t count = 0;
	SlotId next_id = 1; ///< The id the next new slot takes; 0 once 255 has been given (ids are never reused).
	bool operator==(const ChainState&) const = default;
};

} // namespace deluge::effects
