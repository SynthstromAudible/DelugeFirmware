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

#include <clap/host.h>

#include <cstddef>
#include <cstdint>

/// @file
/// @brief deluge.memory: where an instrument's memory comes from. Main thread (the interaction tier) only.
namespace deluge::plugin::clap {

inline constexpr const char* kMemoryExt = "com.synthstrom.deluge.memory/1";

/// @brief The host's allocator, with a placement (a plugin::Placement: FAST on-chip SRAM falling back to SDRAM, or
/// LARGE SDRAM).
struct DelugeMemory {
	/// @p bytes aligned to @p align (a power of two) at @p placement; null when there is none.
	void* (*allocate)(const clap_host_t* host, size_t bytes, size_t align, uint8_t placement);
	/// Returns memory allocate() gave.
	void (*free)(const clap_host_t* host, void* p);
};

} // namespace deluge::plugin::clap
