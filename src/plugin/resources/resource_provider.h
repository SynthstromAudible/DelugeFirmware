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
#include "plugin/resource_service.h"
#include "plugin/resources/seams.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

/// @file
/// @brief The shared resource provider: float wavetables, built-in or from files, leased by path.
namespace deluge::plugin::resources {

/// @brief Leases on float wavetables. One entry per (kind, path), reference-counted by its leases: the first request
/// queues its build on the job runner, and its view is published once the build is complete; the last release frees
/// a file's (once any build of it has finished), so an edited file is read again, while a built built-in stays until
/// the provider goes, so a host's reactivation (an offline bounce, a new buffer size) finds it ready. A built-in's
/// path carries its read rate (`builtin:<name>@<rate>`); the rate keys only a built-in that depends on it (Vowels), so
/// the others build once whatever the rate.
/// @details request and release run on the main thread; view on any thread: a handle names one of kMaxLeases slots,
/// read by acquire loads. Handles count up and are never reused while a lease could name them. The seams must
/// outlive the provider, and the runner's queued jobs too (a job holds its entry and the seams, not the provider).
class ResourceProvider final : public ResourceService {
public:
	/// @brief The leases held at once, across every instance sharing the provider: a request past it gets kNoResource
	/// (its oscillator silent). A Wavetable FM instance holds at most 72 (4 layers × 6 tables × 3 live generations), so
	/// this is over a hundred of them.
	static constexpr std::size_t kMaxLeases = 8192;

	ResourceProvider(JobRunner& runner, FileSource& files, Memory& memory);
	~ResourceProvider() override;
	ResourceProvider(const ResourceProvider&) = delete;
	ResourceProvider& operator=(const ResourceProvider&) = delete;
	ResourceProvider(ResourceProvider&&) = delete;
	ResourceProvider& operator=(ResourceProvider&&) = delete;

	/// @return A lease on @p path as @p kind; kNoResource when kMaxLeases are held.
	[[nodiscard]] ResourceHandle request(ResourceKind kind, std::string_view path) override;
	void release(ResourceHandle handle) override;
	/// @return A `const dsp::fp::wavetable::View*` once built, else null.
	[[nodiscard]] const void* view(ResourceHandle handle) const override;

	struct Entry; ///< One built (or building) table.

private:
	/// One lease's slot: its handle and entry, published for view().
	struct Slot {
		std::atomic<ResourceHandle> handle{kNoResource};
		std::atomic<const Entry*> entry{nullptr};
	};
	using Key = std::pair<ResourceKind, std::string>;

	JobRunner& runner_;
	FileSource& files_;
	Memory& memory_;
	std::map<Key, std::shared_ptr<Entry>> entries_;
	std::array<Slot, kMaxLeases> slots_{};
	std::array<std::shared_ptr<Entry>, kMaxLeases> owners_{}; ///< Each slot's entry, held (main thread).
	ResourceHandle next_ = 1;
};

} // namespace deluge::plugin::resources
