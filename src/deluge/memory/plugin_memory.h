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

#include "plugin/memory_service.h"
#include "plugin/types/placement.h"

import std;

/// @file
/// @brief The firmware's plugin memory: each placement from the app's heaps.
namespace deluge::memory {

/// @brief Fast from on-chip SRAM, else SDRAM; Large from SDRAM; Render from on-chip SRAM only.
class PluginMemory final : public plugin::MemoryService {
public:
	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align, plugin::Placement where) override;
	void free(void* p) override;
};

/// @brief The firmware's one plugin memory.
[[nodiscard]] plugin::MemoryService& pluginMemory();

} // namespace deluge::memory
