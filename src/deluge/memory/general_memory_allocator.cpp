/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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

#include "memory/general_memory_allocator.h"
#include "deluge_base_alloc.h"

#include "definitions_cxx.hpp"
#include "deluge_storage_resource.h"    // resource manager: the sole SDRAM reclaim coordinator
#include "deluge_storage_sample_fill.h" // deluge_streamed_chunk_payload_offset(): Rust chunk's slot geometry
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "storage/audio/audio_file_manager.h" // setCardRead() — commit the cluster size before slab sizing
#include "storage/cluster/cluster.h"          // kChunkPayloadOffset/kChunkTrailingGuard + Cluster::size: slab slot
import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace {
// Under DELUGE_DETERMINISTIC_ALLOC (the off-target sim / golden builds only) every block is zeroed before it's
// handed out, so any read-before-write resolves to a defined 0 instead of recycled-block content. This makes the
// offline golden render independent of the GMA's allocation *layout*: a refactor that shifts what lands where can
// no longer flip a fixture through a latent uninitialised read. Firmware builds leave this off — the no-op inlines
// away, preserving their exact behaviour and allocation-time performance.
[[gnu::always_inline]] inline void* finalizeAlloc([[maybe_unused]] void* address,
                                                  [[maybe_unused]] uint32_t requiredSize) {
#ifdef DELUGE_DETERMINISTIC_ALLOC
	if (address != nullptr) {
		memset(address, 0, requiredSize);
	}
#endif
	return address;
}
} // namespace

void GeneralMemoryAllocator::initClusterSystem() {
	if (clusterSystemInitialised_) {
		return;
	}
	clusterSystemInitialised_ = true;
#ifdef DELUGE_DETERMINISTIC_ALLOC
	// Sim/golden only: a deliberate, leaked SDRAM pad to perturb allocation *layout*. Allocated here —
	// before the slab, resource manager, and any cluster — so it shifts everything after it by
	// DELUGE_SIM_HEAP_PAD bytes. The layout-invariance guard (scripts/embassy_layout_invariance.sh) renders
	// a fixture at several pad values and asserts the outputs are bit-identical, proving the render is
	// layout-INVARIANT: no audio may depend on allocation addresses (no overread, no layout-coupled PRNG
	// draw count — the class of bug that coupled master dither to load-phase sample count). A green
	// golden alone does NOT prove this; the sweep does. Firmware never compiles this branch.
	if (const char* pad = getenv("DELUGE_SIM_HEAP_PAD")) {
		long n = strtol(pad, nullptr, 10);
		if (n > 0) {
			(void)deluge_alloc(deluge::memory::sdram_heap(), static_cast<size_t>(n), 16); // intentionally leaked
		}
	}
#endif
	// Boot calls this right after AudioFileManager::init() has set Cluster::size to the session
	// maximum (the card's cluster size, or the FAT16 maximum with no card; the firmware never raises
	// cluster size after boot — see cardReinserted). setCardRead() commits that size before we size
	// the slab, so a card mounted later can't raise it past the slot. Uniform slots of that size
	// accommodate every cluster for the session; a smaller reinserted card simply under-fills its slots.
	audioFileManager.setCardRead();
	// Slot geometry (cluster.h): [chunk header][front guard][Cluster::size payload][trailing guard].
	// The uniform slab slot must fit BOTH chunk roles: the C++ ComputedChunk (its payload sits at
	// kChunkPayloadOffset) and the Rust-owned streamed chunk (its own payload offset, reported across
	// the C-ABI). Each role stores its own payload pointer at construction, so their offsets may
	// differ; the slot just fits the larger of the two front regions (payload_ = base + offset never
	// then reaches past base + slot for either role).
	size_t chunkOffset = std::max<size_t>(kChunkPayloadOffset, deluge_streamed_chunk_payload_offset());
	size_t slot = chunkOffset + Cluster::size + kChunkTrailingGuard;
	size_t slabCapacity = (deluge::memory::sdram_size() / slot) + 1; // table never the limiter
	DelugeSlab* slab = deluge_slab_create_unmanaged(deluge::memory::sdram_heap(), slot, slabCapacity);
	if (slab == nullptr) {
		return;
	}
#ifdef DELUGE_DETERMINISTIC_ALLOC
	// Sim/golden only: zero each cluster slot on acquire so a read-before-write of slot
	// memory (e.g. a SampleCache reading interpolation-overhang bytes past its write
	// position) is a defined 0, not layout-dependent recycled content — keeps the offline
	// render independent of heap layout. Firmware leaves it off (speed; behaviour unchanged).
	deluge_slab_set_zero_on_acquire(slab, true);
#endif
	// Stand up the resource manager alongside the slab and register it as the SDRAM heap's reclaim
	// hook (it is the sole reclaim coordinator). It owns cluster residency + adopted objects.
	//   asset_cap: one Asset per Sample + per SampleCache + 2 per perc cache — sized generously, as
	//              exhaustion is fatal (no legacy fallback).
	//   chunk_cap: every slab slot (clusters) PLUS one chunk per asset (adopted AudioFile objects),
	//              so the chunk table is never the limiter.
	constexpr size_t kAssetCap = 4096;
	size_t chunkCapacity = slabCapacity + kAssetCap;
	DelugeResource* manager = deluge_resource_create(deluge::memory::sdram_heap(), kAssetCap, chunkCapacity);
	if (manager == nullptr) {
		return; // both accessors stay nullptr; the slab is left unused
	}
	deluge_resource_set_slab(manager, slab);
	// Published only once complete: the audio tier is live and reads these through the accessors.
	clusterSlab_ = slab;
	resourceManager_ = manager;
}

void GeneralMemoryAllocator::freeSdram(void* address) {
	// A cluster pointer must be released through the slab so its table entry is cleared
	// (a bare deluge_free would leave a dangling slot). deluge_slab_release returns false
	// for non-slab pointers, so fall through to a direct heap free for those.
	if (clusterSlab_ != nullptr && deluge_slab_release(clusterSlab_, address)) {
		return;
	}
	deluge_free(deluge::memory::sdram_heap(), address);
}

GeneralMemoryAllocator::GeneralMemoryAllocator() : lock(false) {
	// Heaps (fast SRAM, unified SDRAM, small-internal frunk) are owned by deluge::memory and built
	// from the BSP region descriptors + linker symbols. The GMA no longer registers a reclaim hook:
	// the resource manager is the SDRAM heap's sole reclaim coordinator and registers itself when
	// boot creates it (initClusterSystem). Nothing evictable exists before then, so the heap needs no
	// hook in the interim.
	deluge::memory::init_heaps();
}
#if TEST_GENERAL_MEMORY_ALLOCATION
uint32_t totalMallocTime = 0;
int32_t numMallocTimes = 0;
#endif
constexpr size_t kInternalSwitchSize = 128; // tiny internal allocs go to the frunk heap (allocInternal)

extern "C" void* delugeAlloc(unsigned int requiredSize, bool mayUseOnChipRam) {
	return GeneralMemoryAllocator::get().alloc(requiredSize, mayUseOnChipRam);
}
extern "C" void delugeDealloc(void* address) {
#ifdef IN_UNIT_TESTS
	free(address);
#else
	GeneralMemoryAllocator::get().dealloc(address);
#endif
}
void* GeneralMemoryAllocator::allocExternal(uint32_t requiredSize) {
	// General SDRAM allocation. The heap's reclaim hook (the resource manager) frees the
	// lowest-value evictable chunk + handles reentrancy if the pool is full.
	return deluge_alloc(deluge::memory::sdram_heap(), requiredSize, 16);
}

void* GeneralMemoryAllocator::allocInternal(uint32_t requiredSize) {
	// Tiny internal allocations go to the small-internal ("frunk") heap so they can't
	// fragment / starve the main SRAM heap; larger ones (or if frunk is full/absent)
	// fall through to the main SRAM heap.
	void* address = nullptr;
	if (requiredSize < kInternalSwitchSize) {
		address = deluge_alloc(deluge::memory::frunk_heap(), requiredSize, 16);
	}
	if (address == nullptr) {
		address = deluge_alloc(deluge::memory::sram_heap(), requiredSize, 16);
	}
	return address;
}

// requiredSize 0 means get biggest allocation available.
void* GeneralMemoryAllocator::alloc(uint32_t requiredSize, bool mayUseOnChipRam) {
	deluge::memory::countRenderAllocation();
#ifdef DELUGE_HOST
	if (deluge::memory::injectedAllocationFailure(requiredSize)) {
		return nullptr; // host-only test seam (memory/heaps.h)
	}
#endif

	if (lock) {
		return nullptr; // Prevent any weird loops in the reclaim hook, which mostly would only be bad cos they
		                // could extend the stack an unspecified amount
	}

	void* address = nullptr;

	// If internal is allowed, try that first
	if (mayUseOnChipRam) {
		address = allocInternal(requiredSize);

		if (address != nullptr) {
			return finalizeAlloc(address, requiredSize);
		}
	}

	// Otherwise the external SDRAM pool (the resource manager evicts under pressure via the heap's
	// reclaim hook).
	address = allocExternal(requiredSize);
	return finalizeAlloc(address, requiredSize);
}

void GeneralMemoryAllocator::dealloc(void* address) {
	if (address == nullptr) [[unlikely]] {
		return;
	}
	deluge::memory::dealloc(address);
}

void GeneralMemoryAllocator::checkEverythingOk(char const* errorString) {
	// Walk each heap's physical block chain (deluge_heap_check is read-only and never allocates), the
	// new-allocator replacement for the legacy MemoryRegion boundary-tag walk. A null heap (e.g. no frunk
	// on a given BSP) is vacuously ok. Any corruption halts with the caller's context string.
	//
	// The walk reads every block header, and a heap step on another context splits and merges them, so it
	// excludes every other context's heap step while it reads: the render's walk on the device needs no
	// mask (nothing that touches a heap preempts it), the interaction tier's (at boot, or in an offline
	// export) masks, and on host every thread takes the one lock the heap steps take.
	bool ok = false;
	{
		const AudioExcludedSection excluded;
		ok = deluge_heap_check(deluge::memory::sram_heap()) && deluge_heap_check(deluge::memory::sdram_heap())
		     && deluge_heap_check(deluge::memory::frunk_heap());
	}
	deluge::contract::check(ok, "{}"_f, errorString);
}
