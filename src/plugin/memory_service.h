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
/// template over the host's type does not fit (a store that frees in its destructor), and the render tier's memory.
namespace deluge::plugin {

/// @brief An owner's claim on render-tier memory: what the render may take and give back against it. The default is
/// none.
struct Reservation {
	std::uint32_t id = 0; ///< 0 for none
	/// @return Whether it is a reservation.
	[[nodiscard]] explicit operator bool() const { return id != 0; }
	friend bool operator==(Reservation, Reservation) = default;
};
/// @brief A pool of fixed-size blocks the render takes and gives back. The default is none.
struct BlockPoolId {
	std::uint32_t id = 0; ///< 0 for none
	/// @return Whether it is a pool.
	[[nodiscard]] explicit operator bool() const { return id != 0; }
	friend bool operator==(BlockPoolId, BlockPoolId) = default;
};

/// @brief A host's memory: blocks by placement for the interaction tier, and the render tier's memory, which the
/// render takes and gives back in bounded time without calling a heap.
/// @details Two kinds of render memory. A reservation is a claim on variable-size blocks (a delay's tapes): the
/// interaction tier reserves, resizes and releases it, each in a render-excluding section of the host's own, so it
/// calls them outside any section. A block pool hands out blocks of one size and alignment (per-voice state); every
/// ask for the same pair shares one pool, which the host keeps topped up. A take that finds nothing returns null, and
/// the plugin decides what that sounds like.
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

	/// @brief [interaction, outside any section] Reserves @p bytes the render may take, from regions lent ahead.
	/// @param bytes The largest block the owner will take next.
	/// @return The reservation; none when the host has no memory for it.
	[[nodiscard]] virtual Reservation reserve(std::size_t bytes) = 0;
	/// @brief [interaction, outside any section] Sets @p r's reserve.
	/// @param r A reservation reserve() returned.
	/// @param bytes The largest block the owner will take next.
	virtual void resize(Reservation r, std::size_t bytes) = 0;
	/// @brief [interaction, outside any section] Ends @p r.
	/// @param r A reservation reserve() returned.
	/// @pre Every block taken against @p r was given back.
	virtual void release(Reservation r) = 0;
	/// @brief [render] A block of @p bytes against @p r, 16-byte aligned. A take larger than @p r's reserve raises it.
	/// @param r A reservation reserve() returned; none takes nothing.
	/// @param bytes The block's size.
	/// @return The block; null on a shortfall.
	[[nodiscard]] virtual void* take(Reservation r, std::size_t bytes) = 0;
	/// @brief [render] Gives back a block taken against @p r.
	/// @param r The reservation it was taken against.
	/// @param block The block.
	/// @param bytes The size passed to take.
	virtual void give(Reservation r, void* block, std::size_t bytes) = 0;

	/// @brief [interaction] The pool of @p bytes blocks aligned to @p align, made on the first ask; every ask for the
	/// same size and alignment gets the same pool, which lives as long as the service.
	/// @param bytes Each block's size.
	/// @param align Each block's alignment, a power of two.
	/// @return The pool; none when the host holds as many pools as it can, or has no memory for one.
	[[nodiscard]] virtual BlockPoolId pool(std::size_t bytes, std::size_t align) = 0;
	/// @brief [render] A block of @p p.
	/// @param p A pool pool() returned.
	/// @return The block; null when none is free.
	[[nodiscard]] virtual void* take(BlockPoolId p) = 0;
	/// @brief [render] Gives back a block take(p) returned.
	/// @param p The pool it came from.
	/// @param block The block.
	virtual void give(BlockPoolId p, void* block) = 0;
};

} // namespace deluge::plugin
