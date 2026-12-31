/*
 * Copyright © 2014-2025 Synthstrom Audible Limited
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

#include "memory/heaps.h"
#include "definitions.h"
#include "deluge_base_alloc.h"
#include "libdeluge/memory.h"
#include "libdeluge/system.h"
#include "libdeluge/tier.h"
#include "libdeluge/types.h"
#include "memory/alloc_metadata.h" // mem_guard leak/corruption side-table (self-guards on MEM_GUARD)
#include "util/structural_edit_probe.h"
import std.compat;

// Linker-defined small-internal ("frunk") SRAM region — a reserved slack area that
// is NOT a deluge_memory_region, so its heap is built from these symbols here.
// (The Rust deluge_base_alloc crate stays linker-symbol-free; this app-layer file may
// reference them, as the GeneralMemoryAllocator historically did.)
// NOLINTBEGIN — addresses are only meaningful via &symbol
extern uint32_t __frunk_bss_end;
extern uint32_t __frunk_slack_end;
// NOLINTEND

/// [task] [isr] [audio] A heap step's section (src/base/alloc/src/section.rs), with AudioExcludedSection's rule
/// and depth count (libdeluge/system.h): the audio render masks nothing -- nothing that touches a heap preempts it --
/// and every other context masks for the one step.
extern "C" bool deluge_heap_section_enter(void) {
	if (deluge_in_audio_context()) {
		return false;
	}
	ENTER_CRITICAL_SECTION();
	g_delugeAudioExcludedDepth++;
	return true;
}

/// [task] [isr] Close what deluge_heap_section_enter opened.
extern "C" void deluge_heap_section_exit(void) {
	g_delugeAudioExcludedDepth--;
	EXIT_CRITICAL_SECTION();
}

/// [task] [isr] [audio] Each heap step reports here from inside its section (src/base/alloc/src/section.rs).
extern "C" void deluge_heap_step_note(uint8_t kind) {
	deluge::noteStructuralEdit(kind == 0 ? deluge::StructuralContainer::HEAP : deluge::StructuralContainer::SLAB);
}

namespace deluge::memory {

// Tiny internal allocations go to the small-internal ("frunk") heap (matches the
// old GeneralMemoryAllocator::kInternalSwitchSize).
constexpr std::size_t kInternalSwitchSize = 128;

namespace {
DelugeHeap* g_sram = nullptr;
DelugeHeap* g_sdram = nullptr;
DelugeHeap* g_frunk = nullptr;
uintptr_t g_sram_lo = 0, g_sram_hi = 0;
uintptr_t g_sdram_lo = 0, g_sdram_hi = 0;
uintptr_t g_frunk_lo = 0, g_frunk_hi = 0;
bool g_built = false;
} // namespace

void init_heaps() {
	if (g_built) {
		return;
	}
	g_built = true;
	deluge_heap_set_section_hooks(&deluge_heap_section_enter, &deluge_heap_section_exit, &deluge_heap_step_note);
	for (uint8_t i = 0, n = deluge_memory_region_count(); i < n; ++i) {
		DelugeMemoryRegion r;
		if (deluge_memory_region(i, &r) != DELUGE_OK) {
			continue;
		}
		if (r.kind == DELUGE_MEM_FAST_INTERNAL && g_sram == nullptr) {
			g_sram = deluge_heap_create(r.base, r.size);
			g_sram_lo = reinterpret_cast<uintptr_t>(r.base);
			g_sram_hi = g_sram_lo + r.size;
		}
		// One unified SDRAM heap over the whole LARGE_EXTERNAL region (which on both
		// BSPs is exactly [__sdram_static_end, external_end) — the SDRAM after the static content).
		// The reclaim hook (cache eviction) is registered by the GeneralMemoryAllocator.
		if (r.kind == DELUGE_MEM_LARGE_EXTERNAL && g_sdram == nullptr) {
			size_t sdram_size = r.size;
#ifdef DELUGE_DETERMINISTIC_ALLOC
			// Sim/golden only: DELUGE_SIM_SDRAM_MB clamps the usable SDRAM (the region array is
			// still full-size; we just build a smaller heap over its front) to force memory
			// pressure / eviction in headless renders — exercises the resource manager's
			// evict+recompute path. Done HERE, not in the BSP, so the binary layout is unchanged
			// (existing goldens stay valid; only the heap size differs). Firmware compiles this out.
			if (const char* mb = std::getenv("DELUGE_SIM_SDRAM_MB")) {
				long v = std::atol(mb);
				if (v > 0 && static_cast<size_t>(v) * 1024u * 1024u < sdram_size) {
					sdram_size = static_cast<size_t>(v) * 1024u * 1024u;
				}
			}
#endif
			g_sdram = deluge_heap_create(r.base, sdram_size);
			g_sdram_lo = reinterpret_cast<uintptr_t>(r.base);
			g_sdram_hi = g_sdram_lo + sdram_size;
		}
	}
	// Small-internal ("frunk") heap from the linker symbols (empty on a board that
	// doesn't reserve the region → deluge_heap_create not called, g_frunk stays null).
	auto frunk_lo = reinterpret_cast<uintptr_t>(&__frunk_bss_end);
	auto frunk_hi = reinterpret_cast<uintptr_t>(&__frunk_slack_end);
	if (frunk_hi > frunk_lo) {
		g_frunk = deluge_heap_create(reinterpret_cast<void*>(frunk_lo), frunk_hi - frunk_lo);
		g_frunk_lo = frunk_lo;
		g_frunk_hi = frunk_hi;
	}
}

DelugeHeap* sram_heap() {
	init_heaps();
	return g_sram;
}

DelugeHeap* sdram_heap() {
	init_heaps();
	return g_sdram;
}

DelugeHeap* frunk_heap() {
	init_heaps();
	return g_frunk;
}

DelugeHeap* owning_heap(void* ptr) {
	init_heaps();
	auto v = reinterpret_cast<uintptr_t>(ptr);
	if (v >= g_sram_lo && v < g_sram_hi) {
		return g_sram;
	}
	if (v >= g_frunk_lo && v < g_frunk_hi) {
		return g_frunk;
	}
	if (v >= g_sdram_lo && v < g_sdram_hi) {
		return g_sdram;
	}
	return nullptr;
}

std::size_t sram_size() {
	init_heaps();
	return static_cast<std::size_t>(g_sram_hi - g_sram_lo);
}

std::size_t sdram_size() {
	init_heaps();
	return static_cast<std::size_t>(g_sdram_hi - g_sdram_lo);
}

namespace {
// Under DELUGE_DETERMINISTIC_ALLOC (the off-target sim / golden builds only) every block is zeroed before
// it's handed out, so any read-before-write resolves to a defined 0 — the offline golden render becomes
// independent of allocation layout. Firmware leaves it off; the no-op inlines away. (Mirrors the old
// GeneralMemoryAllocator::finalizeAlloc, now that these helpers are the primary allocation surface.)
[[gnu::always_inline]] inline void* finalize([[maybe_unused]] void* p, [[maybe_unused]] std::size_t size) {
#ifdef DELUGE_DETERMINISTIC_ALLOC
	if (p != nullptr) {
		std::memset(p, 0, size);
	}
#endif
	return p;
}

// MEM_GUARD leak/corruption side-table hook. Recording happens here, at the single allocation surface every C++ path
// funnels through (operator new, the std allocators, delugeAlloc/GMA::alloc all reach alloc_*), so dealloc() below is
// the matching single removal point — the table stays symmetric by construction. `callsite` is captured in the alloc_*
// frame (the caller of the primitive), so it identifies the allocating call site. Compiles away when MEM_GUARD is off
// (firmware release / sanitizer builds). recordAlloc uses its own static storage, so it never re-enters the allocator.
[[gnu::always_inline]] inline void* track_alloc([[maybe_unused]] void* p, [[maybe_unused]] std::size_t size,
                                                [[maybe_unused]] void* callsite) {
#if MEM_GUARD
	if (p != nullptr) {
		mem_guard::recordAlloc(p, static_cast<uint32_t>(size), callsite);
	}
#endif
	return p;
}
} // namespace

namespace {
// Render blocks the caller is inside: deluge_app_render marks its own, and the offline export loop each block it runs
// from the interaction tier. The depth belongs to the tier that entered the outermost block, so a storage task that
// preempts an export block is not the render. On the host a harness may render from a thread whose tier tag is not the
// audio tier, so both are the thread's.
#ifdef DELUGE_HOST
thread_local int32_t g_renderBlockDepth = 0;
thread_local DelugeTier g_renderBlockTier = DELUGE_TIER_AUDIO;
#else
int32_t g_renderBlockDepth = 0;
DelugeTier g_renderBlockTier = DELUGE_TIER_AUDIO;
#endif
} // namespace

void noteRenderBlock(bool entering) {
	if (entering && g_renderBlockDepth == 0) {
		g_renderBlockTier = deluge_tier_current();
	}
	g_renderBlockDepth += entering ? 1 : -1;
}
bool inRenderBlock() {
	const DelugeTier tier = deluge_tier_current();
	return tier == DELUGE_TIER_AUDIO || (g_renderBlockDepth > 0 && tier == g_renderBlockTier);
}

namespace {
// Stretches the caller holds that must not allocate. A host harness renders on its own thread, so it is the thread's.
#ifdef DELUGE_HOST
thread_local int32_t g_noAllocationDepth = 0;
#else
int32_t g_noAllocationDepth = 0;
#endif
} // namespace

void noteNoAllocationScope(bool entering) {
	g_noAllocationDepth += entering ? 1 : -1;
}
bool inNoAllocationScope() {
	return g_noAllocationDepth > 0;
}

#ifdef DELUGE_HOST
namespace {
std::atomic<uint32_t> g_audioTierAllocations{0};
std::atomic<uint32_t> g_maskedAllocations{0};
/// Count an allocation made by the render: it must not allocate (it shares the heap with every other tier, unlocked).
/// Count one made inside a NoAllocationScope too.
void countIfAudioTier() {
	if (inRenderBlock()) {
		g_audioTierAllocations.fetch_add(1, std::memory_order_relaxed);
	}
	else if (inNoAllocationScope()) {
		g_maskedAllocations.fetch_add(1, std::memory_order_relaxed);
	}
}
} // namespace
uint32_t audioTierAllocations() {
	return g_audioTierAllocations.load(std::memory_order_relaxed);
}
uint32_t maskedAllocations() {
	return g_maskedAllocations.load(std::memory_order_relaxed);
}
void countRenderAllocation() {
	countIfAudioTier();
}
namespace {
std::atomic<std::size_t> g_failNextSize{0};
} // namespace
void failNextAllocationOfSize(std::size_t size) {
	g_failNextSize.store(size, std::memory_order_relaxed);
}
bool injectedAllocationFailure(std::size_t size) {
	std::size_t expected = size;
	return size != 0 && g_failNextSize.compare_exchange_strong(expected, 0, std::memory_order_relaxed);
}
bool allocationFailurePending() {
	return g_failNextSize.load(std::memory_order_relaxed) != 0;
}
#else
namespace {
inline void countIfAudioTier() {
}
} // namespace
uint32_t audioTierAllocations() {
	return 0;
}
uint32_t maskedAllocations() {
	return 0;
}
void countRenderAllocation() {
}
#endif

#ifdef DELUGE_HOST
namespace {
std::atomic<uint32_t> g_renderTierChecks{0};
} // namespace
uint32_t renderTierChecks() {
	return g_renderTierChecks.load(std::memory_order_relaxed);
}
#endif

bool onRenderTier() {
#ifdef DELUGE_HOST
	g_renderTierChecks.fetch_add(1, std::memory_order_relaxed);
#endif
	return deluge_in_audio_context() || inRenderBlock();
}

void* alloc_fast(std::size_t size, std::size_t align) {
	countIfAudioTier();
#ifdef DELUGE_HOST
	if (injectedAllocationFailure(size)) {
		return nullptr; // host-only test seam (memory/heaps.h)
	}
#endif
	init_heaps();
	void* p = nullptr;
	if (size < kInternalSwitchSize) {
		p = deluge_alloc(g_frunk, size, align); // tiny: small-internal heap
	}
	if (p == nullptr) {
		p = deluge_alloc(g_sram, size, align); // fast internal SRAM
	}
	if (p == nullptr) {
		p = deluge_alloc(g_sdram, size, align); // fall back to SDRAM (== allocMaxSpeed)
	}
	return track_alloc(finalize(p, size), size, __builtin_return_address(0));
}
void* alloc_sram(std::size_t size, std::size_t align) {
	countIfAudioTier();
#ifdef DELUGE_HOST
	if (injectedAllocationFailure(size)) {
		return nullptr; // host-only test seam (memory/heaps.h)
	}
#endif
	init_heaps();
	void* p = deluge_alloc(g_sram, size, align); // fast internal SRAM, no fallback
	return track_alloc(finalize(p, size), size, __builtin_return_address(0));
}
void* alloc_sdram(std::size_t size, std::size_t align) {
	countIfAudioTier();
#ifdef DELUGE_HOST
	if (injectedAllocationFailure(size)) {
		return nullptr;
	}
#endif
	init_heaps();
	return track_alloc(finalize(deluge_alloc(g_sdram, size, align), size), size, __builtin_return_address(0));
}
void* alloc_external(std::size_t size, std::size_t align) {
	countIfAudioTier();
#ifdef DELUGE_HOST
	if (injectedAllocationFailure(size)) {
		return nullptr;
	}
#endif
	init_heaps();
	// external collapsed into the one SDRAM heap
	return track_alloc(finalize(deluge_alloc(g_sdram, size, align), size), size, __builtin_return_address(0));
}
void dealloc(void* ptr) {
#if MEM_GUARD
	mem_guard::removeAlloc(ptr); // tolerant: a no-op for an untracked ptr (e.g. a slab slot)
#endif
	deluge_free(owning_heap(ptr), ptr); // deluge_free tolerates a null heap (no-op)
}
std::size_t usable_size(void* ptr) {
	return deluge_usable_size(owning_heap(ptr), ptr);
}
std::size_t shrink(void* ptr, std::size_t new_size) {
	DelugeHeap* h = owning_heap(ptr);
	deluge_realloc(h, ptr, new_size, 16); // in-place shrink, pointer stable
#if MEM_GUARD
	mem_guard::updateAllocKey(ptr, ptr, static_cast<uint32_t>(new_size)); // same address, new size; carries epoch
#endif
	return deluge_usable_size(h, ptr);
}
std::size_t shrink_left(void* /*ptr*/, std::size_t /*amount_to_shorten*/, std::size_t /*num_bytes_to_move_right*/) {
	return 0; // unsupported on the allocator's heaps (no payload move-left)
}

} // namespace deluge::memory
