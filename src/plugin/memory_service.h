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

#include "plugin/types/placement.h"

import std;

/// @file
/// @brief A host's memory as an interface: what a plugin's code keeps at run time to allocate and free through, where a
/// template over the host's type does not fit (a store that frees in its destructor).
namespace deluge::plugin {

/// @brief Memory by placement, the injected form of instrument_host's allocate and free. Interaction tier only: the
/// render never allocates through it.
class MemoryService {
public:
	MemoryService() = default;
	virtual ~MemoryService() = default;
	MemoryService(const MemoryService&) = delete;
	MemoryService& operator=(const MemoryService&) = delete;
	MemoryService(MemoryService&&) = delete;
	MemoryService& operator=(MemoryService&&) = delete;

	/// @brief A block of memory.
	/// @param bytes Its size.
	/// @param align Its alignment, a power of two.
	/// @param where Where it should live.
	/// @return The block, or null when there is none.
	[[nodiscard]] virtual void* allocate(std::size_t bytes, std::size_t align, Placement where) = 0;
	/// @brief Returns a block allocate() gave.
	/// @param p The block; null is ignored.
	virtual void free(void* p) = 0;
};

} // namespace deluge::plugin
