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

// The C allocator on the device with the LLVM runtimes: malloc and its family serve from the app's SDRAM heap, as
// operator new does (operators.cpp). Their callers are libc++abi (an exception's storage, its nothrow operator new)
// and any C code; picolibc's own malloc would need a heap region of its own (sbrk between __heap_start and
// __heap_end). With the GNU runtimes newlib's malloc serves a dedicated region instead (ffi_extra.rs's _sbrk).
#include "memory/heaps.h"
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(_LIBCPP_VERSION) && !defined(DELUGE_HOST) && !IN_UNIT_TESTS
namespace {
// malloc's alignment: enough for any type, as operator new's.
constexpr std::size_t kMallocAlign = 16;
} // namespace

extern "C" {

void* malloc(std::size_t size) {
	return deluge::memory::alloc_external(size, kMallocAlign);
}

void free(void* ptr) {
	deluge::memory::dealloc(ptr);
}

void* calloc(std::size_t count, std::size_t size) {
	std::size_t bytes = 0;
	if (__builtin_mul_overflow(count, size, &bytes)) {
		return nullptr;
	}
	void* ptr = deluge::memory::alloc_external(bytes, kMallocAlign);
	if (ptr != nullptr) {
		std::memset(ptr, 0, bytes);
	}
	return ptr;
}

void* realloc(void* ptr, std::size_t size) {
	if (ptr == nullptr) {
		return malloc(size);
	}
	if (size == 0) {
		free(ptr);
		return nullptr;
	}
	const std::size_t have = deluge::memory::usable_size(ptr);
	if (size <= have) {
		return ptr;
	}
	void* moved = deluge::memory::alloc_external(size, kMallocAlign);
	if (moved != nullptr) {
		std::memcpy(moved, ptr, have);
		deluge::memory::dealloc(ptr);
	}
	return moved;
}

void* aligned_alloc(std::size_t align, std::size_t size) {
	return deluge::memory::alloc_external(size, align < kMallocAlign ? kMallocAlign : align);
}

} // extern "C"
#endif
