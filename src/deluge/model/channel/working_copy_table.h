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

#include "libdeluge/system.h"

#include <array>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <utility>

/// One channel for what the render produces while recording: render-owned working copies of model data.
///
/// The interaction tier makes a copy with room reserved and installs it with the render held off; the render finds it
/// by handle, writes only the copy and marks it written; the interaction tier commits written copies into the model
/// before every job, and releases them once their take ends, freeing each through the engine's retire list so no
/// render block still reading it sees it go. A payload kind (a lane, an output's arrangement instances) supplies what
/// it is a copy of and the memory to free; the table supplies the slots, the handles and the take's lifecycle.
namespace deluge::channel {

/// How long a working copy is held.
enum class Hold : uint8_t {
	TAKE,   ///< until the take ends: the render may write it as long as the take goes on
	WRITES, ///< until a commit finds the render has not written it since the last
};

/// A working copy's slot as the interaction tier installed it: it names no copy once the slot is emptied, even when the
/// slot holds another copy since.
struct CopyHandle {
	uint8_t index{0};
	uint32_t generation{0}; ///< 0 names no copy
};

/// The memory a released copy hands back, freed once the render cannot be reading it.
struct RetiredCopy {
	void* memory{nullptr};
	void (*destroy)(void*){nullptr};
};

/// @brief [interaction] Room for @p count retirements; false when out of memory.
[[nodiscard]] bool reserve_retirements(std::size_t count) noexcept;
/// @brief [interaction] Frees @p copy once no render block can be reading it.
void retire(RetiredCopy copy);

/// What a payload kind supplies: whether it holds a copy, and its copy's memory to free when released.
template <class P>
concept CopyPayload = std::default_initializable<P> && requires(const P& held, P& payload) {
	{ held.holds_copy() } -> std::same_as<bool>;
	{ payload.take_copy() } -> std::same_as<RetiredCopy>; // empties the payload
};

/// The slots of one payload kind's working copies.
template <CopyPayload P, std::size_t Capacity>
class WorkingCopyTable {
	static_assert(Capacity <= 256, "a CopyHandle's index is one byte");

public:
	/// One slot: its payload and the take state the table keeps for it.
	struct Slot {
		P payload{};
		/// [render] set, [interaction] cleared: the render changed the copy since the last commit.
		bool written{false};
		Hold hold{Hold::TAKE}; ///< [interaction]
		/// [render] or [interaction] set: the take ended for the copy; the render neither plays nor writes it, and the
		/// next commit carries what the render wrote into it into the model, then frees it.
		std::atomic<bool> ended{false};
		/// The handle's generation: a fresh one for each copy the slot holds, 0 while it is empty.
		uint32_t generation{0};
	};

	/// @return Whether @p slot holds a copy whose take goes on.
	[[nodiscard]] static bool live(const Slot& slot) noexcept {
		return slot.payload.holds_copy() && !slot.ended.load(std::memory_order_relaxed);
	}

	/// @return An empty slot, or nullptr when every slot holds a copy.
	[[nodiscard]] Slot* free_slot() noexcept {
		for (Slot& slot : slots_) {
			if (!slot.payload.holds_copy()) {
				return &slot;
			}
		}
		return nullptr;
	}

	/// @brief [interaction] Fills @p slot (from free_slot()) with @p payload under a fresh generation. The caller holds
	///        the render off.
	/// @return Its handle.
	CopyHandle install(Slot& slot, P&& payload, Hold hold) noexcept {
		slot.payload = std::move(payload);
		slot.written = false;
		slot.hold = hold;
		slot.ended.store(false, std::memory_order_relaxed);
		if (++generation_ == 0) {
			++generation_; // 0 names no copy
		}
		slot.generation = generation_;
		return handle_of(slot);
	}

	/// @return The handle of the copy @p slot holds.
	[[nodiscard]] CopyHandle handle_of(const Slot& slot) const noexcept {
		return {.index = static_cast<uint8_t>(&slot - slots_.data()), .generation = slot.generation};
	}

	/// @brief [render] or [interaction] The live copy @p handle names.
	/// @return Its slot, or nullptr when the slot was emptied since @p handle was made, or its take ended.
	[[nodiscard]] Slot* at(CopyHandle handle) noexcept {
		if (handle.generation == 0 || handle.index >= Capacity) {
			return nullptr;
		}
		Slot& slot = slots_[handle.index];
		return (slot.generation == handle.generation && live(slot)) ? &slot : nullptr;
	}

	/// @return The slots, each holding a copy or not.
	[[nodiscard]] std::array<Slot, Capacity>& slots() noexcept { return slots_; }
	/// @return The slots, each holding a copy or not.
	[[nodiscard]] const std::array<Slot, Capacity>& slots() const noexcept { return slots_; }

	/// @return How many slots hold a copy.
	[[nodiscard]] std::size_t held() const noexcept {
		std::size_t count = 0;
		for (const Slot& slot : slots_) {
			count += slot.payload.holds_copy() ? 1 : 0;
		}
		return count;
	}

	/// @brief [interaction] Frees the copies of the slots @p pick picks, each once the render cannot be reading it.
	///
	/// With the render held off @p pick is asked and the picked slots are emptied; @p on_freed is told, for each,
	/// whether its take had ended. Out of memory for the retirements, the picked slots are ended instead, and freed by
	/// a later release.
	/// @return Whether a copy whose take had ended was freed.
	template <class Pick, class OnFreed>
	bool release(Pick&& pick, OnFreed&& on_freed) {
		const std::size_t count_held = held();
		if (count_held == 0) {
			return false;
		}
		const bool reserved = reserve_retirements(count_held);
		std::array<RetiredCopy, Capacity> freed{};
		std::size_t count = 0;
		bool ended_freed = false;
		{
			AudioExcludedSection section;
			for (Slot& slot : slots_) {
				if (!slot.payload.holds_copy() || !pick(slot)) {
					continue;
				}
				if (!reserved) {
					slot.ended.store(true, std::memory_order_relaxed);
					continue;
				}
				const bool ended = slot.ended.load(std::memory_order_relaxed);
				ended_freed = ended_freed || ended;
				on_freed(slot.payload, ended);
				freed[count++] = slot.payload.take_copy();
				empty(slot);
			}
		}
		for (std::size_t i = 0; i < count; i++) {
			retire(freed[i]);
		}
		return ended_freed;
	}

	/// @brief [render] or [interaction] Empties @p slot without freeing its copy (the caller has taken it). The render
	///        is held off, or cannot reach the slot.
	static void empty(Slot& slot) noexcept {
		slot.payload = P{};
		slot.written = false;
		slot.hold = Hold::TAKE;
		slot.ended.store(false, std::memory_order_relaxed);
		slot.generation = 0;
	}

private:
	std::array<Slot, Capacity> slots_{};
	uint32_t generation_{0}; ///< [interaction] the generation the last copy installed was given
};

} // namespace deluge::channel
