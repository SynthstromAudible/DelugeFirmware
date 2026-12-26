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

#include "memory/heaps.h"
#include "plugin/memory_service.h"
#include "plugin/types/placement.h"

import std;

namespace deluge::memory {

void* PluginMemory::allocate(std::size_t bytes, std::size_t align, plugin::Placement where) {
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

void PluginMemory::free(void* p) {
	dealloc(p); // null is a no-op
}

plugin::MemoryService& pluginMemory() {
	static PluginMemory memory;
	return memory;
}

} // namespace deluge::memory
