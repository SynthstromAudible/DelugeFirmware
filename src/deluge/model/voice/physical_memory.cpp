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
#include "model/voice/physical_memory.h"

#include "memory/general_memory_allocator.h"
#include <algorithm>
#include <bit>
#include <limits>
#include <memory>

using deluge::dsp::fixed::physical::kStringFront;
using deluge::dsp::fixed::physical::kStringStorage;
using deluge::dsp::fixed::physical::SourceState;

int32_t PhysicalVoiceMemory::prepare(const SourceRequests& requests) {
	uint8_t lineMask = 0;
	for (int32_t source = 0; source < 2; source++) {
		const SourceRequest& request = requests[source];
		if (request.active && request.stringSelected && request.baseIncrement != 0
		    && request.baseIncrement < 0x80000000u) {
			lineMask |= static_cast<uint8_t>(1u << source);
		}
	}

	const bool fresh = parts_ == nullptr;
	if (fresh) {
		if (!allocateBlock(lineMask)) [[unlikely]] {
			bool allocated = false;
			for (int32_t source = 0; source < 2 && !allocated; source++) {
				const uint8_t sourceMask = static_cast<uint8_t>(1u << source);
				if (sourceMask != lineMask && (lineMask & sourceMask) != 0) {
					allocated = allocateBlock(sourceMask);
				}
			}
			if (!allocated && lineMask != 0) {
				allocated = allocateBlock(0);
			}
			if (!allocated) [[unlikely]] {
				return 0;
			}
		}
	}

	for (int32_t source = 0; source < 2; source++) {
		parts_[0].selectedStrings[source] = requests[source].stringSelected;
		if (!fresh && (lineMask & (1u << source)) != 0 && parts_[0].lines[source] == nullptr) [[unlikely]] {
			allocateSupplementalLine(parts_[0], source);
		}
	}
	return numParts_;
}

bool PhysicalVoiceMemory::allocateBlock(uint8_t lineMask) {
	constexpr size_t kLineBytes = kStringStorage * sizeof(float);
	static_assert(kLineBytes % alignof(Part) == 0);
	const size_t lineCount = std::popcount(static_cast<unsigned int>(lineMask));
	const size_t allocationBytes = sizeof(Part) + lineCount * kLineBytes + alignof(Part) - 1;
	if (allocationBytes > std::numeric_limits<uint32_t>::max()) [[unlikely]] {
		return false;
	}
	void* allocation = GeneralMemoryAllocator::get().allocMaxSpeed(static_cast<uint32_t>(allocationBytes));
	if (allocation == nullptr) [[unlikely]] {
		return false;
	}

	const uintptr_t address = reinterpret_cast<uintptr_t>(allocation);
	const uintptr_t alignedAddress = (address + alignof(Part) - 1) & ~(static_cast<uintptr_t>(alignof(Part)) - 1);
	parts_ = std::construct_at(reinterpret_cast<Part*>(alignedAddress));
	static uint32_t seed = 0;
	parts_->sources = {SourceState::starting(seed), SourceState::starting(seed + 8)};
	seed += 16;

	float* storage = reinterpret_cast<float*>(alignedAddress + sizeof(Part));
	for (int32_t source = 0; source < 2; source++) {
		if ((lineMask & (1u << source)) == 0) {
			continue;
		}
		std::fill_n(storage, kStringStorage, 0.f);
		parts_->lines[source] = storage + kStringFront;
		storage += kStringStorage;
	}
	allocation_ = allocation;
	numParts_ = 1;
	return true;
}

float* PhysicalVoiceMemory::allocateSupplementalLine(Part& part, int32_t source) {
	constexpr size_t kAlignment = alignof(Part);
	constexpr size_t kLineBytes = kStringStorage * sizeof(float);
	const size_t allocationBytes = kLineBytes + kAlignment - 1;
	if (allocationBytes > std::numeric_limits<uint32_t>::max()) [[unlikely]] {
		return nullptr;
	}
	void* allocation = GeneralMemoryAllocator::get().allocMaxSpeed(static_cast<uint32_t>(allocationBytes));
	if (allocation == nullptr) [[unlikely]] {
		return nullptr;
	}
	const uintptr_t address = reinterpret_cast<uintptr_t>(allocation);
	const uintptr_t alignedAddress = (address + kAlignment - 1) & ~(static_cast<uintptr_t>(kAlignment) - 1);
	auto* storage = reinterpret_cast<float*>(alignedAddress);
	std::fill_n(storage, kStringStorage, 0.f);
	part.lines[source] = storage + kStringFront;
	part.supplementalAllocations[source] = allocation;
	part.sources[source].resonator.line_fresh = true;
	return part.lines[source];
}

float* PhysicalVoiceMemory::line(int32_t part, int32_t source) const {
	if (part < 0 || part >= numParts_ || source < 0 || source >= 2) [[unlikely]] {
		return nullptr;
	}
	return parts_[part].lines[source];
}

void PhysicalVoiceMemory::selectString(int32_t part, int32_t source, bool selected) {
	if (part < 0 || part >= numParts_ || source < 0 || source >= 2) [[unlikely]] {
		return;
	}
	Part& selectedPart = parts_[part];
	const bool changed = selectedPart.selectedStrings[source] != selected;
	selectedPart.selectedStrings[source] = selected;
	if (changed && selected && selectedPart.lines[source] == nullptr) [[unlikely]] {
		allocateSupplementalLine(selectedPart, source);
	}
}

void PhysicalVoiceMemory::retrigger() {
	for (int32_t p = 0; p < numParts_; p++) {
		for (SourceState& source : parts_[p].sources) {
			source.retrigger();
		}
		parts_[p].limiter = {};
	}
}

void PhysicalVoiceMemory::release() {
	for (int32_t p = 0; p < numParts_; p++) {
		for (void* allocation : parts_[p].supplementalAllocations) {
			if (allocation != nullptr) {
				GeneralMemoryAllocator::get().dealloc(allocation);
			}
		}
	}
	if (allocation_ != nullptr) {
		std::destroy_n(parts_, numParts_);
		GeneralMemoryAllocator::get().dealloc(allocation_);
	}
	allocation_ = nullptr;
	parts_ = nullptr;
	numParts_ = 0;
}
