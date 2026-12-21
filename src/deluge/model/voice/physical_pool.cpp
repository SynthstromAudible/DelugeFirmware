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
#include "model/voice/physical_pool.h"

#include "dsp/fixed/osc/physical/state.h"
#include "memory/general_memory_allocator.h"
#include <new>

namespace {
bool isInternal(void* allocation) {
	const int32_t region = GeneralMemoryAllocator::get().getRegion(allocation);
	return region == MEMORY_REGION_INTERNAL || region == MEMORY_REGION_INTERNAL_SMALL;
}
} // namespace

PhysicalPool::~PhysicalPool() {
	while (top_ != nullptr) {
		FreeBlock* block = top_;
		top_ = block->next;
		GeneralMemoryAllocator::get().dealloc(block);
	}
	spares_ = 0;
}

void* PhysicalPool::acquire() {
	if (top_ != nullptr) {
		FreeBlock* block = top_;
		top_ = block->next;
		spares_--;
		return block;
	}
	return GeneralMemoryAllocator::get().allocMaxSpeed(bytes_);
}

void PhysicalPool::release(void* allocation, uint32_t now) {
	if (allocation == nullptr) {
		return;
	}
	if (!isInternal(allocation)) {
		// An external-RAM block isn't kept: a later acquire() can get internal RAM again once there's room.
		GeneralMemoryAllocator::get().dealloc(allocation);
		return;
	}
	push(allocation, now);
}

void PhysicalPool::maintain(bool active, uint32_t now) {
	if (active) {
		while (spares_ < kMinSpares) {
			// Internal RAM only: spares are kept there, and allocating an external block just to free it would churn.
			void* allocation = GeneralMemoryAllocator::get().allocInternal(bytes_);
			if (allocation == nullptr) {
				break;
			}
			push(allocation, now);
		}
	}

	const size_t allowance = active ? kMaxSpares : 0;
	if (spares_ <= allowance) {
		return;
	}
	// Keep the newest allowance spares. Below them, released no later going down, so the ones that have lingered are
	// the oldest.
	FreeBlock** link = &top_;
	for (size_t kept = 0; kept < allowance; kept++) {
		link = &(*link)->next;
	}
	while (*link != nullptr) {
		FreeBlock* block = *link;
		if (now - block->released >= kSpareLingerSamples) {
			*link = block->next;
			spares_--;
			GeneralMemoryAllocator::get().dealloc(block);
		}
		else {
			link = &block->next;
		}
	}
}

void PhysicalPool::push(void* allocation, uint32_t now) {
	top_ = new (allocation) FreeBlock{.next = top_, .released = now};
	spares_++;
}

PhysicalPool& stringLinePool() {
	static PhysicalPool pool{deluge::dsp::fixed::physical::kStringLineRequest};
	return pool;
}
