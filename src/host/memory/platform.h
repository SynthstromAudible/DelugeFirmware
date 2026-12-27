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

#include "base/function_ref.h"
#include "plugin/types/placement.h"

import std;

namespace deluge::host {

/// @brief What the host's memory needs from the firmware: its heaps by placement, a heap over a region, the section
/// that holds the render off, and a wake for the host's memory job.
/// @details The firmware implements it once (and the tests over plain memory); the host's memory calls no allocator,
/// heap or loop of its own, so it builds for the device, the host app and the specs alike.
class Platform {
public:
	Platform() = default;
	Platform(const Platform&) = delete;
	Platform& operator=(const Platform&) = delete;
	Platform(Platform&&) = delete;
	Platform& operator=(Platform&&) = delete;
	virtual ~Platform() = default;

	/// @brief [interaction] A block from the firmware's heaps.
	/// @param bytes The block's size.
	/// @param align Its alignment: a power of two.
	/// @param where Which memory: plugin::Placement::Render is on-chip memory only.
	/// @return The block; null when there is none.
	[[nodiscard]] virtual void* allocate(std::size_t bytes, std::size_t align, plugin::Placement where) = 0;
	/// @brief [interaction] Returns a block @ref allocate gave.
	/// @param block The block; null is ignored.
	virtual void free(void* block) = 0;
	/// @brief [interaction] A heap over the whole of @p region.
	/// @param region The region, which the heap's control block lives in.
	/// @param bytes Its size.
	/// @return The heap; null when the region cannot hold one.
	[[nodiscard]] virtual void* create_heap(void* region, std::size_t bytes) = 0;
	/// @brief [any tier] A block from @p heap, 16-byte aligned, in bounded time.
	/// @param heap A heap @ref create_heap built.
	/// @param bytes The block's size.
	/// @return The block; null when the heap has no room.
	[[nodiscard]] virtual void* heap_alloc(void* heap, std::size_t bytes) = 0;
	/// @brief [any tier] Returns a block to @p heap, in bounded time.
	/// @param heap The heap @p block came from.
	/// @param block The block.
	virtual void heap_free(void* heap, void* block) = 0;
	/// @brief [interaction] Runs @p body with the render held off.
	/// @param body What runs; it must not allocate.
	virtual void exclude_render(base::function_ref<void()> body) = 0;
	/// @brief [any tier] Asks for the host's memory job to run on the interaction tier.
	virtual void wake() = 0;
};

} // namespace deluge::host
