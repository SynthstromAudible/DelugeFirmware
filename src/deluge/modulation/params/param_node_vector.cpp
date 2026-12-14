/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "modulation/params/param_node_vector.h"

#include "memory/general_memory_allocator.h"
#include "modulation/params/param_node.h"
#include <cstdint>
#include <new>
#include <string.h>

ParamNodeVector::ParamNodeVector() : OrderedResizeableArrayWith32bitKey(sizeof(ParamNode)) {
}

ParamNode* ParamNodeVector::getElement(int32_t index) {
	if (index < 0 || index >= getNumElements()) {
		return nullptr;
	}
	return (ParamNode*)getElementAddress(index);
}

ParamNode* ParamNodeVector::getFirst() {
	return getElement(0);
}

ParamNode* ParamNodeVector::getLast() {
	return getElement(getNumElements() - 1);
}

void LazyParamNodeVector::storeRamp(ParamNodeVector* vector) {
	vector->value.commitAdvanced(*vector->heldValue_);
	*vector->heldStep_ = 0;
	vector->heldValue_ = nullptr;
	vector->heldStep_ = nullptr;
#ifdef PARAMETER_RESOLVED_VERIFY
	parameterVerifyRampStores = parameterVerifyRampStores + 1;
#endif
}

bool LazyParamNodeVector::allocate() {
	if (get() != nullptr) {
		return true;
	}
	void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(ParamNodeVector));
	if (!memory) {
		return false;
	}
	// The placement-constructed vector is owned and released by empty().
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
	setVector(new (memory) ParamNodeVector());
	return true;
}

void LazyParamNodeVector::empty() {
	static_cast<void>(get());
	release();
}

void LazyParamNodeVector::release() {
	if (peek() != nullptr) {
		peek()->~ParamNodeVector();
		delugeDealloc(peek());
		setVector(nullptr);
	}
}

void LazyParamNodeVector::freeIfEmpty() {
	if ((get() != nullptr) && (get()->getNumElements() == 0)) {
		empty();
	}
}

// An overdub's clone copies curves at a loop point, so this stays in internal RAM.
bool LazyParamNodeVector::cloneFrom(LazyParamNodeVector const* other) {
	setVector(nullptr);
	if (!other->getNumElements()) {
		return true;
	}
	if (!allocate()) {
		return false;
	}
	bool success = get()->cloneFrom(other->get());
	get()->copyPlaybackStateFrom(*other->get());
	freeIfEmpty();
	return success;
}

Error LazyParamNodeVector::beenCloned() {
	// The vector, and any ramp held for it, still belong to the object we were memcpy'd from.
	ParamNodeVector* source = peek();
	setVector(nullptr);
	if (!source || !source->getNumElements()) {
		return Error::NONE;
	}
	if (!allocate()) {
		return Error::INSUFFICIENT_RAM;
	}
	if (!get()->cloneFrom(source)) {
		empty();
		return Error::INSUFFICIENT_RAM;
	}
	get()->copyPlaybackStateFrom(*source);
	if (source->heldValue_ != nullptr) {
		get()->value.commitAdvanced(*source->heldValue_);
	}
	return Error::NONE;
}

void LazyParamNodeVector::searchDual(int32_t const* __restrict__ searchTerms, int32_t* __restrict__ resultingIndexes) {
	if (get() != nullptr) {
		get()->searchDual(searchTerms, resultingIndexes);
	}
	else {
		resultingIndexes[0] = 0;
		resultingIndexes[1] = 0;
	}
}

Error LazyParamNodeVector::insertAtIndex(int32_t i, int32_t numToInsert, void* thingNotToStealFrom) {
	if (!allocate()) {
		return Error::INSUFFICIENT_RAM;
	}
	bool was_empty = getNumElements() == 0;
	Error error = get()->insertAtIndex(i, numToInsert, thingNotToStealFrom);
	invalidateValue(was_empty);
	freeIfEmpty();
	return error;
}

int32_t LazyParamNodeVector::insertAtKey(int32_t key, bool isDefinitelyLast) {
	if (!allocate()) {
		return -1;
	}
	bool was_empty = getNumElements() == 0;
	int32_t i = get()->insertAtKey(key, isDefinitelyLast);
	invalidateValue(was_empty);
	freeIfEmpty();
	return i;
}

bool LazyParamNodeVector::ensureEnoughSpaceAllocated(int32_t numAdditionalElementsNeeded) {
	if (!allocate()) {
		return false;
	}
	bool was_empty = getNumElements() == 0;
	bool success = get()->ensureEnoughSpaceAllocated(numAdditionalElementsNeeded);
	invalidateValue(was_empty);
	if (!success) {
		freeIfEmpty();
	}
	return success;
}

// Not const: it moves the nodes it owns.
// NOLINTNEXTLINE(readability-make-member-function-const)
void LazyParamNodeVector::releaseUnusedSpace() {
	ParamNodeVector* vector = get();
	if (vector == nullptr || vector->getNumElements() == 0) {
		return;
	}
	// The array only shortens its memory as elements are deleted, and never in internal RAM, where this is likely
	// to be. A copy takes exactly what its elements need; the reserved block goes with the copy's old state.
	ParamNodeVector compact;
	if (compact.cloneFrom(vector)) {
		vector->swapStateWith(&compact);
	}
}

void LazyParamNodeVector::deleteAtIndex(int32_t i, int32_t numToDelete, bool mayShortenMemoryAfter) {
	if (get() == nullptr) {
		return;
	}
	bool was_empty = getNumElements() == 0;
	get()->deleteAtIndex(i, numToDelete, mayShortenMemoryAfter);
	invalidateValue(was_empty);
	if (mayShortenMemoryAfter) {
		freeIfEmpty();
	}
}
