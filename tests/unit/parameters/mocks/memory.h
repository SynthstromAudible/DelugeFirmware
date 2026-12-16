#ifndef DELUGE_PARAMETER_TEST_MEMORY_H
#define DELUGE_PARAMETER_TEST_MEMORY_H
#include <cstddef>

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
} // namespace parameter_test

#endif // DELUGE_PARAMETER_TEST_MEMORY_H
