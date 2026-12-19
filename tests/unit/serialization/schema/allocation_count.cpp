/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 * Licensed under the GNU General Public License v3 or later; see LICENSE.
 */

// The serialization specs' operator new, counting every plain allocation: one definition for the driver.

#include "allocation_count.h"

#include <cstddef>
#include <cstdlib>
#include <new>

namespace {
std::size_t g_allocations = 0;
} // namespace

std::size_t deluge::serialization::test::allocations() {
	return g_allocations;
}

void* operator new(std::size_t bytes) {
	++g_allocations;
	if (void* p = std::malloc(bytes == 0 ? 1 : bytes)) {
		return p;
	}
	throw std::bad_alloc{};
}
void operator delete(void* p) noexcept {
	std::free(p);
}
void operator delete(void* p, std::size_t /*bytes*/) noexcept {
	std::free(p);
}
