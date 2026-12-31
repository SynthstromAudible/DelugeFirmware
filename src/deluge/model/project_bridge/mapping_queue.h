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
/// @brief The table writes the render holds for the app loop (mapping_bridge.h's `applyPendingMappingOps`). The render
///        pushes and a song swap on the render drops them, so the queue's code stays in SRAM (`mapping_queue.cpp`);
///        the app loop's side, which applies them, is `mapping_bridge.cpp`'s.

#include "model/project_bridge/mapping_bridge.h"
import std.compat;

class Song;

namespace deluge::bridge::mapping_queue {

/// A table write the render made, held for the app loop.
struct PendingOp {
	enum class Kind : uint8_t { CLONE_OUTPUT, FORGET_CLIP, FORGET_OUTPUT, FORGET_DRUM, ARRIVING_OUTPUT, ARRIVING_DRUM };
	Kind kind;
	uint32_t id;                 ///< the clip, output or drum; a clone's source
	uint32_t to{0};              ///< a clone's output
	const ::Song* song{nullptr}; ///< whose table: the song current when the render made the write
};

/// The table writes the render made: written only on the render (its one producer), read with it excluded.
struct PendingOps {
	std::array<PendingOp, kPendingMappingOps> ops{};
	std::atomic<size_t> count{0};
	std::atomic<bool> overflowed{false};
};

/// @return The queue.
PendingOps& pendingOps();

/// @brief [audio] Hold @p op for the app loop, in order; past the queue's room, note that some were lost. Called only
/// on
///        the render: the push is not atomic, so a second producer could overwrite a slot.
void enqueue(PendingOp op);

} // namespace deluge::bridge::mapping_queue
