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

/// @file
/// @brief The app's fast heap on the host, for the bench cases that make their pools there: aligned operator new.

#include "memory/heaps.h"

#include <cstddef>
#include <new>

namespace deluge::memory {

namespace {
/// Every block's alignment, so dealloc frees it as it was made.
constexpr std::size_t kAlign = 64;
} // namespace

void* alloc_sram(std::size_t size, std::size_t align) {
	return align <= kAlign ? ::operator new(size, std::align_val_t{kAlign}, std::nothrow) : nullptr;
}
void* alloc_sdram(std::size_t size, std::size_t align) {
	return align <= kAlign ? ::operator new(size, std::align_val_t{kAlign}, std::nothrow) : nullptr;
}
void* alloc_fast(std::size_t size, std::size_t align) {
	return align <= kAlign ? ::operator new(size, std::align_val_t{kAlign}, std::nothrow) : nullptr;
}

void dealloc(void* ptr) {
	::operator delete(ptr, std::align_val_t{kAlign});
}

} // namespace deluge::memory
