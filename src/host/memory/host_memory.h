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

#include "host/memory/platform.h"
#include "host/memory/render_arena.h"
#include "plugin/memory_service.h"
#include "plugin/types/placement.h"

import std;
import deluge.base.containers.block_pool;

namespace deluge::host {

/// @brief The host's memory service: blocks by placement from the platform, and the render tier's memory over it.
/// @details Reservations are slots of one render arena, whose regions are SDRAM (the delays' tapes). Block pools are
/// shared by size and alignment; a pool's first chunks ask on-chip memory, up to a quota, and the rest spill to SDRAM,
/// counted. The render's takes wake the platform's job when a margin runs short; @ref maintain, on the interaction
/// tier, lends regions and adds and removes chunks.
class HostMemory final : public plugin::MemoryService {
public:
	/// @brief The tapes' arena: 1.5 MB regions, each room for two of the largest tape (88,200 frames and the 20-frame
	/// write lag, 8 bytes a frame) and its heap's control block. The delays check their largest tape against it.
	static constexpr RenderArena::Shape kTapeArena{.region_bytes = std::size_t{1536} * 1024,
	                                               .largest_bytes = std::size_t{88200 + 20} * 8,
	                                               .headroom_blocks = 2,
	                                               .block_overhead = 64};
	/// @brief The most block pools the service holds.
	static constexpr std::size_t kMaxPools = 8;
	/// @brief The blocks a pool's chunk holds.
	static constexpr std::size_t kPoolChunkBlocks = 16;
	/// @brief A take leaving fewer free blocks wakes the job, which adds a chunk.
	static constexpr std::size_t kPoolLowWater = 8;
	/// @brief The chunks a pool asks of on-chip memory; the rest are SDRAM.
	static constexpr std::size_t kPoolRenderChunks = 4;

	/// @brief What the service has done, for the scenarios and the bench.
	struct Stats {
		std::uint32_t shortfalls;     ///< takes that found no room, or no reservation (one that was refused)
		std::uint32_t regions;        ///< regions the arena holds
		std::uint32_t reservations;   ///< reservations open
		std::uint32_t pool_refusals;  ///< pool takes that found no free block
		std::uint32_t chunks_spilled; ///< pool chunks placed in SDRAM
		std::uint32_t runs;           ///< maintain runs
	};

	/// @brief A service over @p platform, holding no regions and no pools.
	/// @param platform The firmware's heaps, section and wake.
	explicit HostMemory(Platform& platform);
	/// @brief Frees the pools' chunks.
	/// @pre No block is taken.
	~HostMemory() override;
	HostMemory(const HostMemory&) = delete;
	HostMemory& operator=(const HostMemory&) = delete;
	HostMemory(HostMemory&&) = delete;
	HostMemory& operator=(HostMemory&&) = delete;

	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align, plugin::Placement where) override;
	void free(void* p) override;

	[[nodiscard]] plugin::Reservation reserve(std::size_t bytes) override;
	void resize(plugin::Reservation r, std::size_t bytes) override;
	void release(plugin::Reservation r) override;
	[[nodiscard]] void* take(plugin::Reservation r, std::size_t bytes) override;
	void give(plugin::Reservation r, void* block, std::size_t bytes) override;

	[[nodiscard]] plugin::BlockPoolId pool(std::size_t bytes, std::size_t align) override;
	[[nodiscard]] void* take(plugin::BlockPoolId p) override;
	void give(plugin::BlockPoolId p, void* block) override;

	/// @brief [interaction, outside any section] The job: lends regions, one a pass, until the arena's margin holds;
	/// adds a chunk to each pool under its low water; removes free chunks from each pool, spilled ones first, while it
	/// holds a chunk's worth of blocks past its low water. A give that crosses that mark wakes it.
	void maintain();

	/// @return What the service has done.
	[[nodiscard]] Stats stats() const;
	/// @brief [the render, or inside the platform's section] How many blocks of @p p are taken.
	/// @param p A pool pool() returned.
	/// @return The blocks taken, 0 for a pool this service never made.
	[[nodiscard]] std::size_t taken(plugin::BlockPoolId p) const;
	/// @return The tapes' arena.
	[[nodiscard]] const RenderArena& arena() const { return arena_; }

private:
	/// A pool and what it was asked for.
	struct Pool {
		std::size_t bytes = 0;
		std::size_t align = 0;
		std::optional<base::containers::BlockPool> blocks;
	};

	/// Adds a chunk to @p pool: allocated before the section, added inside it. @return Whether it was added.
	bool grow(Pool& pool);
	/// Removes a free chunk from @p pool inside a section, and frees it after. @return Whether there was one.
	bool trim(Pool& pool);
	/// @return The slot of @p r.
	[[nodiscard]] static std::size_t slot_of(plugin::Reservation r);
	/// @return The pool of @p p.
	[[nodiscard]] base::containers::BlockPool& pool_of(plugin::BlockPoolId p);

	Platform& platform_;
	RenderArena arena_;
	std::array<Pool, kMaxPools> pools_{};
	std::size_t pool_count_ = 0; ///< pools made; the interaction tier's
	/// Pools the render may take from: published once each pool is whole, after the interaction tier made it.
	std::atomic<std::size_t> pools_published_{0};
	std::atomic<std::uint32_t> pool_refusals_{0};
	std::atomic<std::uint32_t> unreserved_takes_{0}; ///< takes against no reservation (one that was refused)
	std::uint32_t chunks_spilled_ = 0;
	std::uint32_t runs_ = 0;
};

} // namespace deluge::host
