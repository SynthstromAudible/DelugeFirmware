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

#include "host/memory/host_memory.h"

#include "host/memory/platform.h"
#include "host/memory/render_arena.h"
#include "plugin/memory_service.h"
#include "plugin/types/placement.h"

import std;
import deluge.base.containers.block_pool;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::host {

using plugin::BlockPoolId;
using plugin::Placement;
using plugin::Reservation;

HostMemory::HostMemory(Platform& platform) : platform_{platform}, arena_{platform, kTapeArena} {
}

HostMemory::~HostMemory() {
	for (Pool& pool : std::span{pools_}.first(pool_count_)) {
		if (!pool.blocks) {
			continue;
		}
		base::containers::BlockPool& blocks = *pool.blocks;
		// a chunk with a block still taken cannot be freed
		deluge::contract::expects(blocks.taken() == 0);
		for (std::span<std::byte> chunk = blocks.remove_free_chunk(); !chunk.empty();
		     chunk = blocks.remove_free_chunk()) {
			platform_.free(chunk.data());
		}
	}
}

void* HostMemory::allocate(std::size_t bytes, std::size_t align, Placement where) {
	return platform_.allocate(bytes, align, where);
}

void HostMemory::free(void* p) {
	platform_.free(p);
}

// ---- Reservations ---------------------------------------------------------------------------------------------------

std::size_t HostMemory::slot_of(Reservation r) {
	// a reservation this service never made
	deluge::contract::check(static_cast<bool>(r), "HM01"_f);
	return std::size_t{r.id} - 1;
}

Reservation HostMemory::reserve(std::size_t bytes) {
	if (!arena_.prepare_capacity(1)) {
		return {};
	}
	ArenaChange change = arena_.prepare(RenderArena::Intent::Opening);
	std::size_t slot = 0;
	platform_.exclude_render([&] {
		slot = arena_.open_slot(bytes);
		arena_.commit(change);
	});
	arena_.finish(change);
	if (!arena_.margin_holds()) {
		platform_.wake();
	}
	return Reservation{.id = static_cast<std::uint32_t>(slot + 1)};
}

void HostMemory::resize(Reservation r, std::size_t bytes) {
	const std::size_t slot = slot_of(r);
	platform_.exclude_render([&] { arena_.set_reserve(slot, bytes); });
	if (!arena_.margin_holds()) {
		platform_.wake();
	}
}

void HostMemory::release(Reservation r) {
	const std::size_t slot = slot_of(r);
	ArenaChange change = arena_.prepare(RenderArena::Intent::Closing);
	platform_.exclude_render([&] {
		arena_.close_slot(slot);
		arena_.commit(change);
	});
	arena_.finish(change);
}

void* HostMemory::take(Reservation r, std::size_t bytes) {
	if (!r) {
		// an owner whose reservation was refused: as short as a take the arena has no room for
		unreserved_takes_.fetch_add(1, std::memory_order_relaxed);
		return nullptr;
	}
	arena_.raise_reserve(slot_of(r), bytes);
	return arena_.take(bytes);
}

void HostMemory::give(Reservation r, void* block, std::size_t bytes) {
	(void)slot_of(r);
	arena_.give_back(block, bytes);
}

// ---- Block pools ----------------------------------------------------------------------------------------------------

base::containers::BlockPool& HostMemory::pool_of(BlockPoolId p) {
	const bool known = p.id != 0 && p.id <= pools_published_.load(std::memory_order_acquire);
	std::optional<base::containers::BlockPool>& blocks = pools_[known ? p.id - 1 : 0].blocks;
	if (!known || !blocks) {
		// a pool this service never made
		deluge::contract::check(false, "HM02"_f);
		std::unreachable();
	}
	return *blocks;
}

BlockPoolId HostMemory::pool(std::size_t bytes, std::size_t align) {
	for (std::size_t i = 0; i < pool_count_; i++) {
		if (pools_[i].bytes == bytes && pools_[i].align == align) {
			return BlockPoolId{.id = static_cast<std::uint32_t>(i + 1)};
		}
	}
	if (pool_count_ == kMaxPools) {
		return {};
	}
	Pool& pool = pools_[pool_count_];
	pool.bytes = bytes;
	pool.align = align;
	pool.blocks.emplace(bytes, std::max(align, alignof(void*)));
	if (!grow(pool)) {
		pool.blocks.reset();
		return {};
	}
	pools_published_.store(++pool_count_, std::memory_order_release);
	return BlockPoolId{.id = static_cast<std::uint32_t>(pool_count_)};
}

void* HostMemory::take(BlockPoolId p) {
	base::containers::BlockPool& pool = pool_of(p);
	void* block = pool.take();
	if (block == nullptr) {
		pool_refusals_.fetch_add(1, std::memory_order_relaxed);
	}
	if (pool.free_blocks() < kPoolLowWater) {
		platform_.wake();
	}
	return block;
}

void HostMemory::give(BlockPoolId p, void* block) {
	base::containers::BlockPool& pool = pool_of(p);
	pool.give(block);
	// Past the trim mark, once: the job gives the surplus chunks back.
	if (pool.free_blocks() == kPoolChunkBlocks + kPoolLowWater + 1) {
		platform_.wake();
	}
}

bool HostMemory::grow(Pool& pool) {
	if (!pool.blocks) {
		return false;
	}
	base::containers::BlockPool& blocks = *pool.blocks;
	const std::size_t bytes = blocks.chunk_bytes(kPoolChunkBlocks);
	void* memory = nullptr;
	if (blocks.render_chunks() < kPoolRenderChunks) {
		memory = platform_.allocate(bytes, blocks.align(), Placement::Render);
	}
	const bool render_class = memory != nullptr;
	if (memory == nullptr) {
		memory = platform_.allocate(bytes, blocks.align(), Placement::Large);
	}
	if (memory == nullptr) {
		return false;
	}
	bool added = false;
	platform_.exclude_render(
	    [&] { added = blocks.add_chunk(std::span{static_cast<std::byte*>(memory), bytes}, render_class); });
	if (!added) {
		platform_.free(memory);
		return false;
	}
	chunks_spilled_ += render_class ? 0 : 1;
	return true;
}

bool HostMemory::trim(Pool& pool) {
	if (!pool.blocks) {
		return false;
	}
	std::span<std::byte> chunk;
	platform_.exclude_render([&] { chunk = pool.blocks->remove_free_chunk(); });
	if (chunk.empty()) {
		return false;
	}
	platform_.free(chunk.data());
	return true;
}

// ---- The job --------------------------------------------------------------------------------------------------------

void HostMemory::maintain() {
	// One region a pass, until the margin holds: a load can reserve several of the largest blocks at once.
	for (std::size_t pass = 0; pass < kArenaMaxRegions; pass++) {
		const std::size_t before = arena_.regions();
		ArenaChange change = arena_.prepare(RenderArena::Intent::Keeping);
		const bool lent = change.lent != nullptr;
		platform_.exclude_render([&] { arena_.commit(change); });
		arena_.finish(change);
		if (!lent || arena_.regions() <= before || arena_.margin_holds()) {
			break;
		}
	}
	// The render changes the pools' free counts: read them with it held off.
	std::array<std::size_t, kMaxPools> free{};
	platform_.exclude_render([&] {
		for (std::size_t i = 0; i < pool_count_; i++) {
			free[i] = pools_[i].blocks ? pools_[i].blocks->free_blocks() : 0;
		}
	});
	for (std::size_t i = 0; i < pool_count_; i++) {
		if (free[i] < kPoolLowWater) {
			(void)grow(pools_[i]);
		}
		else {
			// every wholly free chunk past the mark, spilled first
			while (free[i] > kPoolChunkBlocks + kPoolLowWater && trim(pools_[i])) {
				free[i] -= kPoolChunkBlocks;
			}
		}
	}
	runs_++;
}

std::size_t HostMemory::taken(BlockPoolId p) const {
	if (p.id == 0 || p.id > pool_count_) {
		return 0;
	}
	const std::optional<base::containers::BlockPool>& blocks = pools_[p.id - 1].blocks;
	return blocks ? blocks->taken() : 0;
}

HostMemory::Stats HostMemory::stats() const {
	return Stats{
	    .shortfalls = arena_.shortfalls() + unreserved_takes_.load(std::memory_order_relaxed),
	    .regions = static_cast<std::uint32_t>(arena_.regions()),
	    .reservations = static_cast<std::uint32_t>(arena_.open_slots()),
	    .pool_refusals = pool_refusals_.load(std::memory_order_relaxed),
	    .chunks_spilled = chunks_spilled_,
	    .runs = runs_,
	};
}

} // namespace deluge::host
