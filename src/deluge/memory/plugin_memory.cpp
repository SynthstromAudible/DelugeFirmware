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

#include "memory/plugin_memory.h"

#include "base/function_ref.h"
#include "board_config.h"
#include "deluge_base_alloc.h"
#include "host/memory/host_memory.h"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "plugin/memory_service.h"
#include "plugin/types/placement.h"
#include "runtime/app_loop.h"
#include "util/structural_edit_probe.h"

import std;

namespace deluge::memory {

namespace {

deluge::runtime::JobId g_job = deluge::runtime::kNoJob;

} // namespace

void* FirmwarePlatform::allocate(std::size_t bytes, std::size_t align, plugin::Placement where) {
	switch (where) {
	case plugin::Placement::Fast:
		return alloc_fast(bytes, align);
	case plugin::Placement::Render:
		return alloc_sram(bytes, align);
	case plugin::Placement::Large:
		break;
	}
	return alloc_sdram(bytes, align);
}

void FirmwarePlatform::free(void* block) {
	dealloc(block); // null is a no-op
}

void* FirmwarePlatform::create_heap(void* region, std::size_t bytes) {
	return deluge_heap_create(region, bytes);
}

void* FirmwarePlatform::heap_alloc(void* heap, std::size_t bytes) {
	return deluge_alloc(static_cast<DelugeHeap*>(heap), bytes, 16);
}

void FirmwarePlatform::heap_free(void* heap, void* block) {
	deluge_free(static_cast<DelugeHeap*>(heap), block);
}

void FirmwarePlatform::exclude_render(base::function_ref<void()> body) {
	AudioExcludedSection section;
	body();
	noteStructuralEdit(StructuralContainer::RENDER_MEMORY);
}

void FirmwarePlatform::wake() {
	if (g_job != deluge::runtime::kNoJob) {
		deluge::runtime::appLoop.request(g_job);
	}
}

host::HostMemory& hostMemory() {
	static FirmwarePlatform platform;
	// SDRAM: the pools' and the arena's tables (about 7 KB), which the render reads only as a voice or a tape starts
	// and ends, never per sample.
	PLACE_SDRAM_BSS static host::HostMemory memory{platform};
	return memory;
}

plugin::MemoryService& pluginMemory() {
	return hostMemory();
}

void registerRenderMemoryJob() {
	g_job = deluge::runtime::appLoop.add("render memory", [] { hostMemory().maintain(); }, deluge::runtime::kNever, 0);
}

} // namespace deluge::memory
