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

import std;

namespace deluge::host {

/// @brief The most regions a render arena holds.
inline constexpr std::size_t kArenaMaxRegions = 32;

/// @brief A change to an arena's regions: the region @ref RenderArena::prepare lent before the owner's section, the
/// regions @ref RenderArena::commit detached inside it, and whether the change closes a slot.
struct ArenaChange {
	void* lent = nullptr; ///< attached by commit, or returned by finish
	std::array<void*, kArenaMaxRegions> returned{};
	std::size_t returned_count = 0;
	bool closing = false;
};

/// @brief Variable-size blocks for the render, from regions of memory the interaction tier lends, each its own heap,
/// which the render takes blocks from and gives them back to without calling the firmware's heaps.
/// @details Each owner holds a slot while it is on: the reserve it may take next, in bytes. While any slot is open,
/// the arena holds a margin: room for @ref Shape::headroom_blocks blocks of the largest size, and for each slot's
/// reserve, packed largest first into the regions' free space; the largest are confirmed by a trial. A take that
/// leaves the margin short wakes the host's memory job, which lends a region. Regions are kept while their owners stay
/// on, so a delay ringing out and starting again takes nothing new from the firmware; they are returned as slots close
/// and what remains holds the margin, all of them when no slot is open.
///
/// The interaction tier changes slots and regions only inside the platform's render-excluding section, which
/// allocates nothing: @ref prepare_capacity and @ref prepare run before it, @ref finish after.
class RenderArena {
public:
	/// @brief The sizes an arena works in.
	struct Shape {
		std::size_t region_bytes;    ///< each lent region; holds the headroom blocks and its heap's control block
		std::size_t largest_bytes;   ///< the largest block an owner takes
		std::size_t headroom_blocks; ///< how many largest blocks the margin holds room for, at most kMaxHeadroom
		std::size_t block_overhead;  ///< each block's heap overhead, counted against a region's free bytes
	};
	/// @brief The most largest blocks a margin holds room for.
	static constexpr std::size_t kMaxHeadroom = 4;
	/// @brief Which way a change moves the arena's slots.
	enum class Intent : std::uint8_t {
		Opening, ///< opens a slot: a short margin lends a region
		Keeping, ///< changes a reserve, or maintains: a short margin lends while a slot is open
		Closing, ///< closes a slot: lends nothing, returns the regions no longer needed
	};

	/// @brief An arena over @p platform, holding no regions yet.
	/// @param platform Its regions, heaps, section and wake.
	/// @param shape Its sizes.
	RenderArena(Platform& platform, Shape shape);
	/// @brief Returns every region and frees its own storage.
	/// @pre No block is taken.
	~RenderArena();
	RenderArena(const RenderArena&) = delete;
	RenderArena& operator=(const RenderArena&) = delete;
	RenderArena(RenderArena&&) = delete;
	RenderArena& operator=(RenderArena&&) = delete;

	/// @brief [render] A block of @p bytes from the first region with room. Wakes the job when it leaves the margin
	/// short.
	/// @param bytes The block's size.
	/// @return The block; null when no region has room (a shortfall, counted).
	[[nodiscard]] void* take(std::size_t bytes);
	/// @brief [render] Gives back a block @ref take returned.
	/// @param block The block.
	/// @param bytes The size passed to take.
	void give_back(void* block, std::size_t bytes);

	/// @brief [interaction, before the section] Makes room for @p slots more slots, so that opening them inside the
	/// section allocates nothing.
	/// @param slots How many slots the section may open.
	/// @return False when the platform has no memory for the slots' table.
	[[nodiscard]] bool prepare_capacity(std::size_t slots);
	/// @brief [interaction, before the section] Lends a region when @p intent may need one, a slot is or will be open,
	/// and the margin was last found short.
	/// @param intent Which way the change moves the slots.
	/// @return The change, for commit and finish.
	[[nodiscard]] ArenaChange prepare(Intent intent);
	/// @brief [interaction, inside the section, after the slot changes] Attaches the lent region if the margin is
	/// short without it, and, when the change closes a slot, detaches every empty region not needed for the margin
	/// (every one when no slot is open).
	/// @param change What prepare returned; receives the detached regions.
	void commit(ArenaChange& change);
	/// @brief [interaction, after the section] Returns the lent region commit did not attach, and the detached ones.
	/// @param change What commit filled in.
	void finish(ArenaChange& change);

	/// @brief [interaction, inside the section] Whether the arena holds the margin. Takes and gives back trial blocks.
	/// @return True if the margin holds.
	[[nodiscard]] bool holds_margin();

	/// @brief [interaction, inside the section] Opens a slot reserving @p bytes for one owner's next block.
	/// @param bytes The reserve.
	/// @pre prepare_capacity made room for it.
	/// @return The slot, for set_reserve, raise_reserve and close_slot.
	[[nodiscard]] std::size_t open_slot(std::size_t bytes);
	/// @brief [interaction, inside the section] Sets @p slot's reserve.
	/// @param slot An open slot.
	/// @param bytes The reserve.
	void set_reserve(std::size_t slot, std::size_t bytes);
	/// @brief [render] Raises @p slot's reserve to @p bytes when that is larger, waking the job when the margin no
	/// longer holds.
	/// @param slot An open slot.
	/// @param bytes The reserve to raise to.
	void raise_reserve(std::size_t slot, std::size_t bytes);
	/// @brief [interaction, inside the section] Closes @p slot.
	/// @param slot An open slot.
	void close_slot(std::size_t slot);
	/// @param slot The slot to query.
	/// @return @p slot's reserve in bytes; 0 for a closed or unknown slot.
	[[nodiscard]] std::size_t reserve(std::size_t slot) const { return slot < used_ ? slots_[slot] : 0; }

	/// @return How many regions the arena holds.
	[[nodiscard]] std::size_t regions() const { return count_; }
	/// @return Whether the margin was last found to hold.
	[[nodiscard]] bool margin_holds() const { return margin_ok_.load(std::memory_order_relaxed); }
	/// @return How many blocks are taken and not given back.
	[[nodiscard]] std::size_t live_blocks() const;
	/// @return How many slots are open.
	[[nodiscard]] std::size_t open_slots() const { return open_; }
	/// @return How many takes found no room.
	[[nodiscard]] std::uint32_t shortfalls() const { return shortfalls_.load(std::memory_order_relaxed); }
	/// @return The arena's sizes.
	[[nodiscard]] const Shape& shape() const { return shape_; }

private:
	/// A lent region: its storage, the heap over it, and the blocks taken from it.
	struct Region {
		std::byte* base = nullptr;
		void* heap = nullptr;
		std::uint32_t live = 0;     ///< blocks taken and not given back
		std::size_t used_bytes = 0; ///< their bytes plus the block overhead each
	};

	/// @return Whether the regions other than @p skip (none when out of range) hold the margin.
	[[nodiscard]] bool holds_margin_without(std::size_t skip);
	/// @return [render] Whether the margin holds by the render's own count: it packs in the slots' order (no sort)
	/// and a region is empty (an empty region holds the headroom blocks). No trial: it may find the margin short when
	/// the trial would not, never the other way.
	[[nodiscard]] bool margin_by_count() const;
	/// @return Whether the margin's items pack into the free space of the regions other than @p skip, each into the
	/// first with room: the headroom blocks, then @p reserves (0 for a closed slot) in their order.
	[[nodiscard]] bool margin_packs(std::size_t skip, std::span<const std::size_t> reserves) const;
	/// @return The index of the region holding @p block; count_ when none does.
	[[nodiscard]] std::size_t region_of(const void* block) const;
	/// @return Whether @p region was attached: a heap built over it.
	bool attach(void* region);
	/// Moves the slots into the table prepare_capacity made, inside the section.
	void adopt_spare();

	Platform& platform_;
	Shape shape_;
	std::array<Region, kArenaMaxRegions> regions_{};
	std::size_t count_ = 0;
	/// Each slot's reserve in bytes, 0 for a closed slot: platform memory, replaced only inside the section; the
	/// render writes only its own owner's slot.
	std::span<std::size_t> slots_;
	std::size_t used_ = 0; ///< slots ever opened in the table, open or closed
	std::size_t open_ = 0;
	std::span<std::size_t> spare_;       ///< the larger table prepare_capacity made, adopted inside the section
	std::span<std::size_t> retired_;     ///< the table adopt_spare replaced, freed outside the section
	std::span<std::size_t> scratch_;     ///< the sorted reserves, for margin_packs on the interaction tier
	std::atomic<bool> margin_ok_{false}; ///< written by the render and commit; read by prepare
	std::atomic<std::uint32_t> shortfalls_{0};
};

} // namespace deluge::host
