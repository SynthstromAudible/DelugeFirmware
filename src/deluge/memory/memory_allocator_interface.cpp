#include "general_memory_allocator.h"
import std.compat;

void* allocMaxSpeed(uint32_t requiredSize) {
	return GeneralMemoryAllocator::get().alloc(requiredSize, true);
}

void* allocLowSpeed(uint32_t requiredSize) {
	return GeneralMemoryAllocator::get().alloc(requiredSize, false);
}
