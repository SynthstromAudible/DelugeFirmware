// What the instrument tests call of the firmware's own allocator (memory/), which they don't build: the parameter
// tests' allocator stands in for it (../parameters/mocks/memory.cpp), without its fast paths, stack check or the
// queues of memory it can steal back. Each function has the firmware's signature and fails the test which calls it
// (unbuilt.h).
#include "memory/general_memory_allocator.h"
#include "unbuilt.h"

// NOLINTBEGIN(readability-convert-member-functions-to-static)
void* allocLowSpeed(uint32_t /*requiredSize*/, void* /*thingNotToStealFrom*/) {
	unbuiltFirmware();
}
void* allocMaxSpeed(uint32_t /*requiredSize*/, void* /*thingNotToStealFrom*/) {
	unbuiltFirmware();
}
void GeneralMemoryAllocator::checkStack(char const* /*caller*/) {
	unbuiltFirmware();
}
void GeneralMemoryAllocator::deallocExternal(void* /*address*/) {
	unbuiltFirmware();
}
void GeneralMemoryAllocator::putStealableInQueue(Stealable* /*stealable*/, StealableQueue /*q*/) {
	unbuiltFirmware();
}
void GeneralMemoryAllocator::putStealableInAppropriateQueue(Stealable* /*stealable*/) {
	unbuiltFirmware();
}
// NOLINTEND(readability-convert-member-functions-to-static)
