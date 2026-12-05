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

#include "plugin/instrument.h"

#include <string_view>

/// @file
/// @brief A host's leases as an interface: what serves an instrument's resource requests when its host serves none
/// itself (a desktop DAW, through the CLAP adapter's fallback).
namespace deluge::plugin {

/// @brief Leases on resources: request and release on the main thread, view on any thread (the audio tier included).
class ResourceService {
public:
	ResourceService() = default;
	virtual ~ResourceService() = default;
	ResourceService(const ResourceService&) = delete;
	ResourceService& operator=(const ResourceService&) = delete;
	ResourceService(ResourceService&&) = delete;
	ResourceService& operator=(ResourceService&&) = delete;

	/// @brief A lease on @p path as @p kind; its view is null until the resource is ready, and stays null if it never
	/// is. Main thread only.
	[[nodiscard]] virtual ResourceHandle request(ResourceKind kind, std::string_view path) = 0;
	/// @brief Ends @p handle 's lease (kNoResource, or a handle already released, is ignored). Main thread only.
	virtual void release(ResourceHandle handle) = 0;
	/// @return What @p handle reads, or null until it is ready; valid while the lease is held. Any thread.
	[[nodiscard]] virtual const void* view(ResourceHandle handle) const = 0;
};

} // namespace deluge::plugin
