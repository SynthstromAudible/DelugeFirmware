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

#include "memory/memory_report.h"
#include "deluge_base_alloc.h"
#include "memory/heaps.h"
#include "memory/memory_log.h"
import std.compat;
import deluge.base.log;

// NOLINTBEGIN — addresses are only meaningful via &symbol
extern uint32_t program_stack_start;
extern uint32_t program_stack_end;
// NOLINTEND

namespace deluge::memory {
namespace {

/// Bytes of [start, end) below `end` that the stack has reached: everything above its lowest unpainted word.
uint32_t stackHighWater(const uint32_t* start, const uint32_t* end) {
	const volatile uint32_t* p = start;
	while (p < end && *p == kStackPaint) {
		++p;
	}
	return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(end) - reinterpret_cast<uintptr_t>(p));
}

struct HeapNumbers {
	size_t pool = 0;
	size_t free = 0;
	size_t minFree = 0;
};

HeapNumbers numbers(DelugeHeap* heap) {
	HeapNumbers n;
	(void)deluge_heap_stats(heap, &n.pool, &n.free, &n.minFree);
	return n;
}

} // namespace

void reportMemoryIfPainted() {
	// A build with no stack region of its own (the host sim) leaves the two symbols equal.
	if (&program_stack_start == &program_stack_end || program_stack_start != kStackPaint) {
		return;
	}
	const HeapNumbers sram = numbers(sram_heap());
	const HeapNumbers frunk = numbers(frunk_heap());
	const HeapNumbers sdram = numbers(sdram_heap());
	// `_min` is the free bytes' low-water mark, `_hw` the stack's high-water mark, and a bare name the region's size.
	using namespace deluge::log::literals;
	memory_log::info("MEM sram={sram} sram_free={sram_free} sram_min={sram_min} frunk={frunk} frunk_free={frunk_free} "
	                 "frunk_min={frunk_min} sdram_free={sdram_free} sdram_min={sdram_min} stack={stack} "
	                 "stack_hw={stack_hw}"_f,
	                 static_cast<uint32_t>(sram.pool), static_cast<uint32_t>(sram.free),
	                 static_cast<uint32_t>(sram.minFree), static_cast<uint32_t>(frunk.pool),
	                 static_cast<uint32_t>(frunk.free), static_cast<uint32_t>(frunk.minFree),
	                 static_cast<uint32_t>(sdram.free), static_cast<uint32_t>(sdram.minFree),
	                 static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&program_stack_end)
	                                       - reinterpret_cast<uintptr_t>(&program_stack_start)),
	                 stackHighWater(&program_stack_start, &program_stack_end));
}

} // namespace deluge::memory
