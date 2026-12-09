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

#include <cstdint>

/// @file
/// @brief deluge.resources: files an instrument reads (wavetables, samples) through leases the host holds.
namespace deluge::plugin::clap {

inline constexpr const char* kResourcesExt = "com.synthstrom.deluge.resources/1";

/// @brief The host's resources. request and release on the main thread only; view on either thread.
struct DelugeResources {
	/// A lease on @p path as @p kind (a plugin::ResourceKind); 0 when there is none.
	uint32_t (*request)(const clap_host_t* host, uint8_t kind, const char* path);
	/// Ends a lease request() gave.
	void (*release)(const clap_host_t* host, uint32_t handle);
	/// What the lease reads (by kind); null until the resource is ready, then the same view, valid while the lease is
	/// held (an instrument's crossfade reads the view its old sound held for a block after a newer one arrives).
	const void* (*view)(const clap_host_t* host, uint32_t handle);
};

} // namespace deluge::plugin::clap
