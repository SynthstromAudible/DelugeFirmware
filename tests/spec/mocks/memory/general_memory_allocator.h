// Spec stand-in for memory/general_memory_allocator.h, for sources which only want it to check the stack. The host heap
// does for the allocators whose headers come along with them.
#pragma once

#include <cstdint>
#include <cstdlib>

class GeneralMemoryAllocator {
public:
	static GeneralMemoryAllocator& get() {
		static GeneralMemoryAllocator generalMemoryAllocator;
		return generalMemoryAllocator;
	}
	void checkStack(char const* caller) {}

	void* allocMaxSpeed(uint32_t requiredSize) { return std::malloc(requiredSize); }
	void* allocExternal(uint32_t requiredSize) { return std::malloc(requiredSize); }
	void dealloc(void* address) { std::free(address); }
	void deallocExternal(void* address) { std::free(address); }
};
