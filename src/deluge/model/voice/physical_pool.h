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

#include <cstddef>
#include <cstdint>

/// Spare blocks of one size for the physical engine (string lines, and parts), so a note-on takes one instead of
/// allocating. Spares are internal-RAM blocks only, on an intrusive free list: a free block's own storage holds its
/// link and the time it was released. maintain(), from a low-priority repeating task (deluge.cpp's "physical pools"),
/// keeps a few ready while a physical sound exists and gives back the ones beyond that once they've gone unused for a
/// while.
///
/// Times are audioSampleTimer values, which wrap: they're only ever compared by unsigned subtraction.
/// Not locked: main-loop context only (note-ons, the render, that repeating task), never an interrupt.
class PhysicalPool {
public:
	static constexpr size_t kMinSpares = 2; ///< Kept ready while a physical sound exists
	static constexpr size_t kMaxSpares = 4; ///< Kept at most while one does; none while none does
	/// How long a spare beyond the allowance must go unused before it's freed: about two renders
	static constexpr uint32_t kSpareLingerSamples = 256;

	/// @p bytes: the allocation size requested for each block. At least the size of a free block's link and time.
	explicit PhysicalPool(uint32_t bytes) : bytes_(bytes) {}
	~PhysicalPool();
	PhysicalPool(const PhysicalPool&) = delete;
	PhysicalPool& operator=(const PhysicalPool&) = delete;
	PhysicalPool(PhysicalPool&&) = delete;
	PhysicalPool& operator=(PhysicalPool&&) = delete;

	/// The spare released most recently (still warm in the cache), else a new allocation (allocMaxSpeed), else null.
	[[nodiscard]] void* acquire();
	/// Keep @p allocation as a spare, released at @p now, or free it if it isn't in internal RAM.
	void release(void* allocation, uint32_t now);
	/// While @p active (a physical sound exists), top the spares up to kMinSpares from internal RAM. Free the spares
	/// beyond (active ? kMaxSpares : 0) which have gone unused for kSpareLingerSamples, oldest first.
	void maintain(bool active, uint32_t now);

	[[nodiscard]] size_t spares() const { return spares_; }

private:
	/// What a spare holds in its own storage
	struct FreeBlock {
		FreeBlock* next;
		uint32_t released;
	};

	void push(void* allocation, uint32_t now);

	FreeBlock* top_ = nullptr; ///< Most recently released first: each released no later than the one above it
	size_t spares_ = 0;
	uint32_t bytes_;
};

/// The string lines' pool, shared by all physical voices: blocks of kStringLineRequest bytes.
PhysicalPool& stringLinePool();
