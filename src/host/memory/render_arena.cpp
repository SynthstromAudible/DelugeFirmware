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

#include "host/memory/render_arena.h"

#include "host/memory/platform.h"
#include "plugin/types/placement.h"

import std;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::host {

namespace {

/// The smallest slot table the arena makes.
constexpr std::size_t kMinSlots = 16;

/// @return A table of @p size zeroed reserves from @p platform; empty when it has no memory.
std::span<std::size_t> make_table(Platform& platform, std::size_t size) {
	void* memory = platform.allocate(size * sizeof(std::size_t), alignof(std::size_t), plugin::Placement::Fast);
	if (memory == nullptr) {
		return {};
	}
	const std::span table{static_cast<std::size_t*>(memory), size};
	std::ranges::uninitialized_fill(table, std::size_t{0});
	return table;
}

/// Frees @p table and empties it.
void free_table(Platform& platform, std::span<std::size_t>& table) {
	platform.free(table.data());
	table = {};
}

} // namespace

RenderArena::RenderArena(Platform& platform, Shape shape) : platform_{platform}, shape_{shape} {
	deluge::contract::expects(shape.headroom_blocks <= kMaxHeadroom);
}

RenderArena::~RenderArena() {
	for (std::size_t i = 0; i < count_; i++) {
		platform_.free(regions_[i].base);
	}
	for (std::span<std::size_t>* table : {&slots_, &spare_, &retired_, &scratch_}) {
		free_table(platform_, *table);
	}
}

void* RenderArena::take(std::size_t bytes) {
	for (std::size_t i = 0; i < count_; i++) {
		Region& region = regions_[i];
		if (void* block = platform_.heap_alloc(region.heap, bytes); block != nullptr) {
			region.live++;
			region.used_bytes += bytes + shape_.block_overhead;
			if (!margin_by_count()) {
				margin_ok_.store(false, std::memory_order_relaxed);
				platform_.wake();
			}
			return block;
		}
	}
	shortfalls_.fetch_add(1, std::memory_order_relaxed);
	margin_ok_.store(false, std::memory_order_relaxed);
	platform_.wake();
	return nullptr;
}

void RenderArena::give_back(void* block, std::size_t bytes) {
	const std::size_t i = region_of(block);
	// a block the arena never handed out: a double give-back or a foreign block
	deluge::contract::check(i != count_, "RA02"_f);
	Region& region = regions_[i];
	platform_.heap_free(region.heap, block);
	region.live--;
	region.used_bytes -= std::min(region.used_bytes, bytes + shape_.block_overhead);
	if (margin_by_count()) {
		margin_ok_.store(true, std::memory_order_relaxed);
	}
}

bool RenderArena::prepare_capacity(std::size_t slots) {
	free_table(platform_, retired_);
	const std::size_t need = open_ + slots;
	const std::size_t have = std::max(slots_.size(), spare_.size());
	if (need <= have && scratch_.size() >= have) {
		return true;
	}
	const std::size_t size = std::max({kMinSlots, need, have * 2});
	std::span<std::size_t> table = make_table(platform_, size);
	std::span<std::size_t> scratch = make_table(platform_, size);
	if (table.empty() || scratch.empty()) {
		free_table(platform_, table);
		free_table(platform_, scratch);
		return false;
	}
	free_table(platform_, spare_);
	free_table(platform_, scratch_);
	spare_ = table;
	scratch_ = scratch;
	return true;
}

ArenaChange RenderArena::prepare(Intent intent) {
	ArenaChange change{.closing = intent == Intent::Closing};
	const bool may_need = intent == Intent::Opening || (intent == Intent::Keeping && open_ > 0);
	if (may_need && !margin_ok_.load(std::memory_order_relaxed) && count_ < kArenaMaxRegions) {
		change.lent = platform_.allocate(shape_.region_bytes, 16, plugin::Placement::Large);
	}
	return change;
}

void RenderArena::commit(ArenaChange& change) {
	if (change.lent != nullptr && open_ > 0 && !holds_margin() && attach(change.lent)) {
		change.lent = nullptr;
	}
	// Regions are returned only as slots close: a delay ringing out keeps its region for its next start.
	for (std::size_t i = count_; change.closing && i-- > 0;) {
		if (regions_[i].live != 0 || (open_ > 0 && !holds_margin_without(i))) {
			continue;
		}
		change.returned[change.returned_count++] = regions_[i].base;
		std::shift_left(regions_.begin() + static_cast<std::ptrdiff_t>(i),
		                regions_.begin() + static_cast<std::ptrdiff_t>(count_), 1);
		count_--;
		regions_[count_] = Region{};
	}
	margin_ok_.store(open_ > 0 && holds_margin(), std::memory_order_relaxed);
}

void RenderArena::finish(ArenaChange& change) {
	platform_.free(std::exchange(change.lent, nullptr));
	for (std::size_t i = 0; i < change.returned_count; i++) {
		platform_.free(change.returned[i]);
	}
	change.returned_count = 0;
}

bool RenderArena::holds_margin() {
	return holds_margin_without(kArenaMaxRegions);
}

bool RenderArena::margin_packs(std::size_t skip, std::span<const std::size_t> reserves) const {
	std::array<std::size_t, kArenaMaxRegions> free{};
	for (std::size_t i = 0; i < count_; i++) {
		free[i] = i == skip ? 0 : shape_.region_bytes - std::min(shape_.region_bytes, regions_[i].used_bytes);
	}
	const auto place = [&](std::size_t bytes) {
		for (std::size_t i = 0; i < count_; i++) {
			if (free[i] >= bytes) {
				free[i] -= bytes;
				return true;
			}
		}
		return false;
	};
	for (std::size_t m = 0; m < shape_.headroom_blocks; m++) {
		if (!place(shape_.largest_bytes + shape_.block_overhead)) {
			return false;
		}
	}
	return std::ranges::all_of(reserves,
	                           [&](std::size_t bytes) { return bytes == 0 || place(bytes + shape_.block_overhead); });
}

bool RenderArena::margin_by_count() const {
	if (open_ == 0) {
		return false;
	}
	const bool empty_region =
	    std::ranges::any_of(std::span{regions_}.first(count_), [](const Region& region) { return region.live == 0; });
	// The render's own count packs in the slots' order, without the interaction tier's sorted scratch.
	return empty_region && margin_packs(kArenaMaxRegions, slots_.first(used_));
}

bool RenderArena::holds_margin_without(std::size_t skip) {
	// Largest first packs tightest. The scratch belongs to the interaction tier and was sized beforehand; an insertion
	// sort, as the slots are few (one an owner) and a general sort's code would cost on-chip memory.
	const std::span<std::size_t> sorted = scratch_.first(used_);
	for (std::size_t n = 0; n < used_; n++) {
		const std::size_t reserve = slots_[n];
		std::size_t at = n;
		for (; at > 0 && sorted[at - 1] < reserve; at--) {
			sorted[at] = sorted[at - 1];
		}
		sorted[at] = reserve;
	}
	if (!margin_packs(skip, sorted)) {
		return false;
	}
	// The largest blocks need contiguous room: take them for a moment, each from the first region that has it.
	std::array<std::pair<void*, void*>, kMaxHeadroom> trial{};
	bool fits = true;
	for (auto& [heap, block] : std::span{trial}.first(shape_.headroom_blocks)) {
		for (std::size_t i = 0; i < count_ && block == nullptr; i++) {
			if (i != skip) {
				heap = regions_[i].heap;
				block = platform_.heap_alloc(heap, shape_.largest_bytes);
			}
		}
		fits = fits && block != nullptr;
	}
	for (auto& [heap, block] : trial) {
		if (block != nullptr) {
			platform_.heap_free(heap, block);
		}
	}
	return fits;
}

std::size_t RenderArena::region_of(const void* block) const {
	const auto* at = static_cast<const std::byte*>(block);
	for (std::size_t i = 0; i < count_; i++) {
		if (at >= regions_[i].base && at < regions_[i].base + shape_.region_bytes) {
			return i;
		}
	}
	return count_;
}

bool RenderArena::attach(void* region) {
	if (count_ == kArenaMaxRegions) {
		return false;
	}
	void* heap = platform_.create_heap(region, shape_.region_bytes);
	if (heap == nullptr) {
		return false;
	}
	regions_[count_++] = Region{.base = static_cast<std::byte*>(region), .heap = heap};
	return true;
}

void RenderArena::adopt_spare() {
	std::ranges::copy(slots_.first(used_), spare_.begin());
	retired_ = std::exchange(slots_, std::exchange(spare_, {}));
}

std::size_t RenderArena::open_slot(std::size_t bytes) {
	const std::size_t reserve = std::max<std::size_t>(bytes, 1);
	open_++;
	for (std::size_t slot = 0; slot < used_; slot++) {
		if (slots_[slot] == 0) {
			slots_[slot] = reserve;
			return slot;
		}
	}
	if (used_ == slots_.size() && spare_.size() > used_) {
		adopt_spare();
	}
	// a slot opened with no room made for it before the section
	deluge::contract::check(used_ < slots_.size(), "RA03"_f);
	slots_[used_] = reserve;
	return used_++;
}

void RenderArena::set_reserve(std::size_t slot, std::size_t bytes) {
	if (slot < used_ && slots_[slot] != 0) {
		slots_[slot] = std::max<std::size_t>(bytes, 1);
		margin_ok_.store(margin_by_count(), std::memory_order_relaxed);
	}
}

void RenderArena::raise_reserve(std::size_t slot, std::size_t bytes) {
	if (slot >= used_ || slots_[slot] == 0 || bytes <= slots_[slot]) {
		return;
	}
	slots_[slot] = bytes;
	if (!margin_by_count()) {
		margin_ok_.store(false, std::memory_order_relaxed);
		platform_.wake();
	}
}

void RenderArena::close_slot(std::size_t slot) {
	// closing a slot that is not open
	deluge::contract::check(slot < used_ && slots_[slot] != 0, "RA01"_f);
	slots_[slot] = 0;
	open_--;
}

std::size_t RenderArena::live_blocks() const {
	std::size_t live = 0;
	for (std::size_t i = 0; i < count_; i++) {
		live += regions_[i].live;
	}
	return live;
}

} // namespace deluge::host
