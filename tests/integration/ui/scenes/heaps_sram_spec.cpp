// deluge::memory::alloc_sram: on-chip SRAM only, null when the SRAM heap has no room (where alloc_fast falls back to
// SDRAM). The scene specs are the host specs that link the app's own heaps.
#include "memory/heaps.h"

#include "cppspec.hpp"

#include <cstddef>
#include <cstdint>

#include "support/spec_main.h"

// clang-format off
describe heaps_sram("deluge::memory::alloc_sram", $ {
	it("gives on-chip memory when the SRAM heap has room", _ {
		void* p = deluge::memory::alloc_sram(256, 32);
		expect(p).not_().to_be_null();
		expect(reinterpret_cast<std::uintptr_t>(p) % 32).to_equal(std::uintptr_t{0}); // NOLINT(*-reinterpret-cast)
		deluge::memory::dealloc(p);
	});

	it("returns null for more than the SRAM heap holds, where alloc_fast falls back to SDRAM", _ {
		const std::size_t too_big = deluge::memory::sram_size() + 4096;
		expect(deluge::memory::alloc_sram(too_big, 32)).to_be_null();
		void* fallback = deluge::memory::alloc_fast(too_big, 32);
		expect(fallback).not_().to_be_null();
		deluge::memory::dealloc(fallback);
	});
});
// clang-format on

DELUGE_SPEC(heaps_sram_spec, heaps_sram)
