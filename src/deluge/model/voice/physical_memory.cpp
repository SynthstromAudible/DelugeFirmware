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
#include <cstring>

using deluge::dsp::fixed::physical::kStringFront;
using deluge::dsp::fixed::physical::kStringStorage;
using deluge::dsp::fixed::physical::SourceState;

int32_t PhysicalVoiceMemory::reserve(int32_t numParts) {
	if (numParts <= numParts_) {
		return numParts_;
	}
	auto* parts = static_cast<Part*>(GeneralMemoryAllocator::get().allocMaxSpeed(numParts * sizeof(Part)));
	if (parts == nullptr) [[unlikely]] {
		return numParts_;
	}
	// Each source's noise its own: the seeds carry on from voice to voice
	static uint32_t seed = 0;
	for (int32_t p = 0; p < numParts; p++) {
		if (p < numParts_) {
			parts[p] = parts_[p];
			continue;
		}
		parts[p] = {.sources = {SourceState::starting(seed), SourceState::starting(seed + 8)}, .lines = {}};
		seed += 16;
	}
	if (parts_ != nullptr) {
		GeneralMemoryAllocator::get().dealloc(parts_);
	}
	parts_ = parts;
	numParts_ = numParts;
	return numParts_;
}

float* PhysicalVoiceMemory::allocateLine(float*& line) {
	auto* storage = static_cast<float*>(GeneralMemoryAllocator::get().allocMaxSpeed(kStringStorage * sizeof(float)));
	if (storage == nullptr) [[unlikely]] {
		return nullptr;
	}
	std::fill_n(storage, kStringStorage, 0.f);
	line = storage + kStringFront;
	return line;
}

void PhysicalVoiceMemory::retrigger() {
	for (int32_t p = 0; p < numParts_; p++) {
		for (SourceState& source : parts_[p].sources) {
			source.retrigger();
		}
	}
}

void PhysicalVoiceMemory::release() {
	for (int32_t p = 0; p < numParts_; p++) {
		for (float* line : parts_[p].lines) {
			if (line != nullptr) {
				GeneralMemoryAllocator::get().dealloc(line - kStringFront);
			}
		}
	}
	if (parts_ != nullptr) {
		GeneralMemoryAllocator::get().dealloc(parts_);
	}
	parts_ = nullptr;
	numParts_ = 0;
}
