// tests/unit/deluge/storage/wave_table/host_memory.cpp
// `deluge::memory::alloc_external` and `dealloc` (memory/heaps.h), named by AudioFileVector's deluge::vector: the real
// pair is the firmware's heaps, so these forward to the host allocator, honouring the alignment.
#include <cstddef>
#include <cstdlib>

namespace deluge::memory {
void* alloc_external(std::size_t size, std::size_t align) {
	return std::aligned_alloc(align, (size + align - 1) / align * align);
}
void dealloc(void* ptr) {
	std::free(ptr);
}
} // namespace deluge::memory
