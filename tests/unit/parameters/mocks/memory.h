#ifndef DELUGE_PARAMETER_TEST_MEMORY_H
#define DELUGE_PARAMETER_TEST_MEMORY_H
#include <cstddef>
#include <cstdint>
#include <vector>

namespace parameter_test {
void resetAllocator();
void failAllocationAfter(size_t successful_attempts);
// Fails failures consecutive attempts, as an allocator retrying a smaller request still can't satisfy it.
void failAllocationsAfter(size_t successful_attempts, size_t failures);
size_t allocationAttempts();
size_t freeCount();
size_t liveAllocations();
bool ownsBlock(void const* address);
bool contains(void const* address, size_t size);
// Whether alloc() with on-chip RAM allowed (allocMaxSpeed) gives internal-RAM blocks, as getRegion() then reports.
// Off by default and after resetAllocator(): such blocks are external, as when internal RAM is full. allocInternal()
// always gives internal blocks, allocExternal() external ones.
void allocateInternal(bool internal);
// The sizes requested of the allocator since resetAllocator(), failed attempts included.
std::vector<uint32_t> const& requestedSizes();
} // namespace parameter_test

#endif // DELUGE_PARAMETER_TEST_MEMORY_H
