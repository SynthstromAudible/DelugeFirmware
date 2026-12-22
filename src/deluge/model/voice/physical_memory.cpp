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

#include "model/voice/physical_pool.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include <memory>

using deluge::dsp::fixed::physical::kStringFront;
using deluge::dsp::fixed::physical::kStringLineAlign;
using deluge::dsp::fixed::physical::SourceState;

namespace {
/// @p allocation's address, rounded up to @p alignment
uintptr_t alignUp(void* allocation, uintptr_t alignment) {
	return (reinterpret_cast<uintptr_t>(allocation) + alignment - 1) & ~(alignment - 1);
}
} // namespace

PhysicalPool& physicalPartPool() {
	using Part = PhysicalVoiceMemory::Part;
	// The allocator rounds a request and its 8-byte header up to a power of two, in MemoryRegion::padSize(): past 1016
	// bytes every part would take a 2 KB block, doubling the pool
	static_assert(sizeof(Part) + alignof(Part) - 1 + 8 <= 1024, "a physical part no longer fits a 1 KB pool block");
	static PhysicalPool pool{sizeof(Part) + alignof(Part) - 1};
	return pool;
}

void maintainPhysicalPools() {
	const bool active = physicalSoundCount() > 0;
	const uint32_t now = AudioEngine::audioSampleTimer;
	stringLinePool().maintain(active, now);
	physicalPartPool().maintain(active, now);
}

int32_t PhysicalVoiceMemory::prepare(const SourceRequests& requests) {
	if (parts_ == nullptr && !acquirePart()) [[unlikely]] {
		return 0;
	}

	Part& part = parts_[0];
	for (int32_t source = 0; source < 2; source++) {
		const SourceRequest& request = requests[source];
		// A string whose source isn't asked for isn't in use, so selectString() takes it a line once it comes to be
		part.selectedStrings[source] = request.active && request.stringSelected;
		const bool wantsLine = request.active && request.stringSelected && request.baseIncrement != 0
		                       && request.baseIncrement < 0x80000000u;
		if (wantsLine && part.lines[source] == nullptr) {
			acquireLine(part, source);
		}
	}
	return numParts_;
}

bool PhysicalVoiceMemory::acquirePart() {
	void* allocation = physicalPartPool().acquire();
	if (allocation == nullptr) [[unlikely]] {
		return false;
	}
	// A spare's own storage held its free-list link: the part's constructed fresh over it
	parts_ = std::construct_at(reinterpret_cast<Part*>(alignUp(allocation, alignof(Part))));
	static uint32_t seed = 0;
	parts_->sources = {SourceState::starting(seed, 0), SourceState::starting(seed + 8, 1)};
	seed += 16;
	parts_->allocation = allocation;
	numParts_ = 1;
	return true;
}

void PhysicalVoiceMemory::acquireLine(Part& part, int32_t source) {
	void* allocation = stringLinePool().acquire();
	if (allocation == nullptr) [[unlikely]] {
		return; // that string's silent
	}
	auto* storage = reinterpret_cast<float*>(alignUp(allocation, kStringLineAlign));
	part.lines[source] = storage + kStringFront;
	part.lineAllocations[source] = allocation;
	// Not cleared: an old note's samples can be in it, zeroed as the taps come to reach them (StringState::clean)
	part.sources[source].resonator.string.clean = 0;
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
		acquireLine(selectedPart, source);
	}
}

void PhysicalVoiceMemory::retrigger() {
	for (int32_t p = 0; p < numParts_; p++) {
		for (SourceState& source : parts_[p].sources) {
			source.retrigger();
		}
	}
}

void PhysicalVoiceMemory::release() {
	const uint32_t now = AudioEngine::audioSampleTimer;
	for (int32_t p = 0; p < numParts_; p++) {
		Part& part = parts_[p];
		for (void* allocation : part.lineAllocations) {
			stringLinePool().release(allocation, now); // ignores null
		}
		void* allocation = part.allocation;
		std::destroy_at(&part);
		physicalPartPool().release(allocation, now);
	}
	parts_ = nullptr;
	numParts_ = 0;
}
