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
/// @brief The engine stack of a lane the bridge resolves, for tests that drive engine code taking one (the bridge's
///        lane functions build none). Each is the bridge's lane_* function, then bridge::stack_of.

#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "project/param_address.h"

#include <optional>

class Song;

namespace deluge::test {

/// @brief The stack of @p lane, built in @p memory, or null for none.
inline ModelStackWithAutoParam* stack_or_null(const std::optional<bridge::LaneTarget>& lane, void* memory) {
	return lane ? bridge::stack_of(*lane, memory) : nullptr;
}

/// @brief bridge::lane_at's lane as a stack in @p memory (MODEL_STACK_MAX_SIZE bytes).
inline ModelStackWithAutoParam* param_stack_at(::Song& song, const project::ParamAddress& address, void* memory) {
	return stack_or_null(bridge::lane_at(song, address), memory);
}

/// @brief bridge::lane_for_write's lane as a stack in @p memory; @p address moves to where the write lands.
inline ModelStackWithAutoParam* param_stack_for_write(::Song& song, project::ParamAddress& address, void* memory) {
	return stack_or_null(bridge::lane_for_write(song, address), memory);
}

/// @brief bridge::lane_following_take's lane as a stack in @p memory.
inline ModelStackWithAutoParam* param_stack_following_take(::Song& song, const project::ParamAddress& address,
                                                           void* memory) {
	return stack_or_null(bridge::lane_following_take(song, address), memory);
}

/// @brief bridge::lane_exact's lane as a stack in @p memory.
inline ModelStackWithAutoParam* param_stack_exact(::Song& song, const project::ParamAddress& address, void* memory) {
	return stack_or_null(bridge::lane_exact(song, address), memory);
}

/// @brief bridge::cable_lane_at's lane as a stack in @p memory.
inline ModelStackWithAutoParam* cable_stack_at(::Song& song, const project::ParamAddress& address,
                                               instruments::classic::Polarity polarity, void* memory) {
	return stack_or_null(bridge::cable_lane_at(song, address, polarity), memory);
}

} // namespace deluge::test
