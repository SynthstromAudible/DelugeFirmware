/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "storage/multi_range/multisample_range.h"
#include "memory/general_memory_allocator.h"
#include "processing/sound/sound.h"
#include "util/functions.h"
#include <cstddef>
#include <new>

// Layout assertions. MultisampleRange inherits from MultiRange and both have data members, so it is
// not standard-layout by the C++ standard — but GCC computes the offsets correctly on ARM32.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
// sampleHolder must stay at its original offset (sizeof(MultiRange) on ARM32 = 8).
static_assert(offsetof(MultisampleRange, sampleHolder) == sizeof(MultiRange),
              "sampleHolder offset changed — check MultiRange base size or field ordering");
static_assert(offsetof(MultisampleRange, sampleHolder) % 8 == 0, "sampleHolder must be 8-byte aligned");
static_assert(offsetof(MultisampleRange, rrIndex) == offsetof(MultisampleRange, rrCount) + 1,
              "rrCount and rrIndex must be adjacent");
#pragma GCC diagnostic pop
// Per-zone overhead when no alternates are loaded: pointer (4) + rrCount (1) + rrIndex (1) + rrMode (1)
// + lastResolvedSlotIndex (1) = 8 bytes (no padding needed). This bound also guarantees the
// baseline-zero-cost property RRMode::Velocity depends on: per-slot velocity ranges live in
// SampleTable (see below), not as new fields here, so a zone that never touches
// round-robin at all - Velocity mode included - pays nothing beyond this unchanged 8 bytes.
static_assert(sizeof(MultisampleRange) <= sizeof(MultiRange) + sizeof(SampleHolderForVoice) + sizeof(void*) + 8,
              "MultisampleRange grew unexpectedly — check for unintended member additions");
// The SampleTable itself is only allocated once a zone actually uses round-robin (first
// alternate load, or first velocity-range edit); this bound just guards against unintended growth
// of that allocation: a pointer per slot, then a byte per slot for each of velocityRangeMin, velocityRangeMax and
// lastPlayed, and playClock, plus padding up to the pointer alignment.
static_assert(sizeof(SampleTable) <= sizeof(void*) * kMaxRoundRobinSlots + 3 * kMaxRoundRobinSlots + alignof(void*),
              "SampleTable grew unexpectedly — check for unintended member additions");

MultisampleRange::MultisampleRange()
    : alternates(nullptr), rrCount(0), rrIndex(0), rrMode(RRMode::Cycle), lastResolvedSlotIndex(0) {
}

MultisampleRange::~MultisampleRange() {
	if (alternates != nullptr) {
		for (int32_t i = 1; i < kMaxRoundRobinSlots; i++) {
			if (alternates->slots[i] != nullptr) {
				alternates->slots[i]->~SampleHolderForVoice();
				GeneralMemoryAllocator::get().dealloc(alternates->slots[i]);
			}
		}
		GeneralMemoryAllocator::get().dealloc(alternates);
	}
}

AudioFileHolder* MultisampleRange::getAudioFileHolder() {
	return static_cast<AudioFileHolder*>(&sampleHolder);
}

Error MultisampleRange::loadAllAudioFiles(bool reversed, bool mayActuallyReadFiles) {
	// Attempt every file even after an error, so one missing sample doesn't block the rest;
	// report the first error encountered.
	Error error = sampleHolder.loadFile(reversed, false, mayActuallyReadFiles, CLUSTER_ENQUEUE, nullptr, true);
	if (alternates != nullptr) {
		for (int32_t i = 1; i <= rrCount; i++) {
			if (alternates->slots[i] != nullptr) {
				Error alternateError = alternates->slots[i]->loadFile(reversed, false, mayActuallyReadFiles,
				                                                      CLUSTER_ENQUEUE, nullptr, true);
				if (error == Error::NONE) {
					error = alternateError;
				}
			}
		}
	}
	return error;
}

void MultisampleRange::detachAllAudioFiles() {
	sampleHolder.setAudioFile(nullptr);
	if (alternates != nullptr) {
		for (int32_t i = 1; i <= rrCount; i++) {
			if (alternates->slots[i] != nullptr) {
				alternates->slots[i]->setAudioFile(nullptr);
			}
		}
	}
}

SampleTable* MultisampleRange::ensureAlternates() {
	if (alternates == nullptr) {
		void* mem = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(SampleTable));
		if (mem == nullptr) {
			return nullptr;
		}
		alternates = new (mem) SampleTable;
	}
	return alternates;
}

SampleHolderForVoice* MultisampleRange::ensureAlternateHolder(uint8_t alternateSlotIndex) {
	if (alternateSlotIndex >= kMaxRoundRobinAlternates) {
		return nullptr;
	}

	SampleTable* alternateTable = ensureAlternates();
	if (alternateTable == nullptr) {
		return nullptr;
	}

	if (alternateTable->slots[alternateSlotIndex + 1] == nullptr) {
		void* mem = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(SampleHolderForVoice));
		if (mem == nullptr) {
			return nullptr;
		}
		alternateTable->slots[alternateSlotIndex + 1] = new (mem) SampleHolderForVoice();
	}

	return alternateTable->slots[alternateSlotIndex + 1];
}

void MultisampleRange::clearAlternateSlot(uint8_t alternateSlotIndex) {
	if (!hasAlternateLoaded(alternateSlotIndex)) {
		return;
	}

	SampleHolderForVoice* holderToDelete = alternates->slots[alternateSlotIndex + 1];
	holderToDelete->~SampleHolderForVoice();
	GeneralMemoryAllocator::get().dealloc(holderToDelete);

	for (uint8_t i = alternateSlotIndex + 1; i < rrCount; i++) {
		alternates->slots[i] = alternates->slots[i + 1];
	}

	compactVelocityRangesAfterClear(*alternates, alternateSlotIndex, rrCount);

	alternates->slots[rrCount] = nullptr;
	rrCount--;

	uint8_t poolSize = rrCount + 1;
	if (rrIndex >= poolSize) {
		rrIndex = 0;
	}
	if (lastResolvedSlotIndex >= poolSize) {
		lastResolvedSlotIndex = 0;
	}
}

void MultisampleRange::clearAllAlternates(Sound& sound) {
	sound.killAllVoices();
	while (rrCount > 0) {
		clearAlternateSlot(0);
	}
	rrMode = RRMode::Cycle;
	// clearAlternateSlot() walks each alternate's velocity band back to the default as it compacts, but
	// never touches slot 0's. Only when the table exists: without it the getters return the defaults anyway,
	// and allocating one just to write them would be waste.
	if (alternates != nullptr) {
		setVelocityRange(0, kDefaultVelocityMin, kDefaultVelocityMax);
	}
}

SampleHolderForVoice* MultisampleRange::getVariantHolder(uint8_t slotIndex) {
	if (slotIndex == 0) {
		return &sampleHolder;
	}
	if (slotIndex <= rrCount && alternates != nullptr) {
		return alternates->slots[slotIndex];
	}
	return nullptr;
}

MultisampleRange* MultisampleRange::auditionRange_ = nullptr;
uint8_t MultisampleRange::auditionSlotIndex_ = 0;

SampleHolderForVoice* MultisampleRange::resolveVariant(uint8_t velocity, uint8_t* resolvedSlotIndex) {
	uint8_t slotIndex;

	if (this == auditionRange_) [[unlikely]] {
		// A Variants menu session is auditioning a specific slot - play it without advancing the cycle.
		slotIndex = (auditionSlotIndex_ <= rrCount) ? auditionSlotIndex_ : 0;
	}
	else {
		switch (rrMode) {
		case RRMode::Random:
			slotIndex = resolveRandomSlotIndex(rrCount, rrIndex, (uint8_t)random(rrCount));
			break;
		case RRMode::NoRepeat:
			// random(n) returns [0, n], so random(rrCount-1) gives [0, rrCount-1] — the pool minus one slot.
			// When rrCount <= 1 there is no real choice; pass 0 directly to avoid random(0) ambiguity.
			slotIndex = resolveNoRepeatSlotIndex(rrCount, lastResolvedSlotIndex,
			                                     rrCount > 1 ? (uint8_t)random(rrCount - 1) : 0);
			break;
		case RRMode::Velocity:
			slotIndex = resolveVelocitySlotIndex(rrCount, velocity, alternates, rrIndex);
			break;
		default: // RRMode::Cycle
			slotIndex = resolveNextSlotIndex(rrCount, rrIndex);
			break;
		}
	}

	// A slot whose file didn't load - missing from the card, say - has nothing to play. Take the next slot that
	// does rather than sound a silent hit, and let the cycle carry on from the one that played. An auditioned
	// slot is left alone: that's for hearing exactly the slot being edited.
	if (rrCount > 0 && this != auditionRange_) {
		uint8_t loadedSlots = 0;
		for (uint8_t slot = 0; slot <= rrCount; slot++) {
			SampleHolderForVoice* slotHolder = getVariantHolder(slot);
			if (slotHolder != nullptr && slotHolder->audioFile != nullptr) {
				loadedSlots |= (1 << slot);
			}
		}
		uint8_t playableSlotIndex = nextLoadedSlotIndex(rrCount, slotIndex, loadedSlots);
		if (playableSlotIndex != slotIndex) {
			slotIndex = playableSlotIndex;
			if (rrMode == RRMode::Cycle) {
				rrIndex = (slotIndex + 1) % (rrCount + 1);
			}
		}
	}

	lastResolvedSlotIndex = slotIndex;
	if (resolvedSlotIndex != nullptr) {
		*resolvedSlotIndex = slotIndex;
	}

	SampleHolderForVoice* holder = getVariantHolder(slotIndex);
	if (holder == nullptr) {
		return &sampleHolder;
	}

	return holder;
}

bool MultisampleRange::setVelocityRange(uint8_t slotIndex, uint8_t min, uint8_t max) {
	if (slotIndex >= kMaxRoundRobinSlots) {
		return false;
	}
	SampleTable* alts = ensureAlternates();
	if (alts == nullptr) {
		return false;
	}
	alts->velocityRangeMin[slotIndex] = min;
	alts->velocityRangeMax[slotIndex] = max;
	return true;
}
