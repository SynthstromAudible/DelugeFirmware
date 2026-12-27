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

#pragma once

#include "base/function_ref.h"
#include "host/memory/host_memory.h"
#include "host/memory/platform.h"
#include "plugin/memory_service.h"
#include "plugin/types/placement.h"

import std;

/// @file
/// @brief The firmware's memory for plugins and the render tier: the host's memory service over the app's heaps.
namespace deluge::memory {

/// @brief The app's platform for the host's memory: Fast from on-chip SRAM, else SDRAM; Large from SDRAM; Render from
/// on-chip SRAM only; regions' heaps from the BSP's allocator; the audio-excluded section; and the "render memory"
/// job's wake.
class FirmwarePlatform final : public host::Platform {
public:
	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align, plugin::Placement where) override;
	void free(void* block) override;
	[[nodiscard]] void* create_heap(void* region, std::size_t bytes) override;
	[[nodiscard]] void* heap_alloc(void* heap, std::size_t bytes) override;
	void heap_free(void* heap, void* block) override;
	void exclude_render(base::function_ref<void()> body) override;
	void wake() override;
};

/// @brief The firmware's one memory service.
/// @return It, as the plugins take it.
[[nodiscard]] plugin::MemoryService& pluginMemory();

/// @brief The firmware's one memory service, as the host's code and the scenarios read it.
/// @return It.
[[nodiscard]] host::HostMemory& hostMemory();

/// @brief Adds the "render memory" job to the app loop: no timer, woken by the render when a margin runs short. Each
/// run is hostMemory().maintain().
void registerRenderMemoryJob();

} // namespace deluge::memory
