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

#include "plugin/clap/ext/budget.h"
#include "plugin/clap/ext/memory.h"
#include "plugin/clap/ext/resources.h"
#include "plugin/instrument.h"
#include "plugin/resource_service.h"

#include <clap/host.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string_view>

/// @file
/// @brief The host an adapted instrument sees: a CLAP host's Deluge extensions, with what a desktop host lacks
/// filled in.
namespace deluge::plugin::clap {

/// @brief The leases a ClapHost serves when its host offers no deluge.resources (a desktop DAW): null (none) unless a
/// plugin's entry registers its own provider in its init, and clears it in its deinit, after its plugins are gone.
/// A ClapHost reads it once, when it is made.
[[nodiscard]] inline ResourceService*& resource_fallback() {
	static ResourceService* fallback = nullptr;
	return fallback;
}

/// @brief An instrument_host over a clap_host_t's deluge.budget-host, deluge.memory and deluge.resources.
/// @details A host without them (a desktop DAW) gets: every note admitted, no CPU pressure, a clock counting the
/// notes asked for, memory from the C library (the device's host always gives deluge.memory), and the leases of the
/// registered resource_fallback(), if any.
class ClapHost {
public:
	ClapHost() = default;
	/// @brief Queries @p host's extensions; call from the plugin's init, on the main thread.
	explicit ClapHost(const clap_host_t* host) : host_{host} {
		if (host_ != nullptr && host_->get_extension != nullptr) {
			budget_ = static_cast<const DelugeBudgetHost*>(host_->get_extension(host_, kBudgetHostExt));
			memory_ = static_cast<const DelugeMemory*>(host_->get_extension(host_, kMemoryExt));
			resources_ = static_cast<const DelugeResources*>(host_->get_extension(host_, kResourcesExt));
		}
		if (resources_ == nullptr) {
			fallback_ = resource_fallback();
		}
	}

	/// @brief Books @p cycles for a note about to start.
	void admit(uint32_t cycles) {
		if (budget_ != nullptr) {
			budget_->admit(host_, cycles);
		}
	}
	/// @return 0 calm, higher under CPU pressure.
	[[nodiscard]] int32_t direness() const { return budget_ != nullptr ? budget_->direness(host_) : 0; }
	/// @return The voice clock's tick, from 1.
	[[nodiscard]] uint32_t clock() const { return budget_ != nullptr ? budget_->clock(host_) : ++clock_; }

	/// @brief @p bytes aligned to @p align at @p where; null when there is none. Main thread only.
	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align, Placement where) {
		if (memory_ != nullptr) {
			return memory_->allocate(host_, bytes, align, static_cast<uint8_t>(where));
		}
		return fallback_allocate(bytes, align);
	}
	/// @brief Asks for the plugin's on_main_thread (CLAP's request_callback); any thread.
	void request_main() {
		if (host_ != nullptr && host_->request_callback != nullptr) {
			host_->request_callback(host_);
		}
	}
	/// @brief Returns memory allocate() gave. Main thread only.
	void free(void* p) {
		if (p == nullptr) {
			return;
		}
		if (memory_ != nullptr) {
			memory_->free(host_, p);
			return;
		}
		fallback_free(p);
	}

	/// @brief A lease on @p path as @p kind, from the host's deluge.resources, else the fallback; kNoResource when
	/// there is neither. Main thread only.
	[[nodiscard]] ResourceHandle request(ResourceKind kind, std::string_view path) {
		if (resources_ == nullptr) {
			return fallback_ != nullptr ? fallback_->request(kind, path) : kNoResource;
		}
		std::array<char, 256> text{};
		std::ranges::copy(path.substr(0, text.size() - 1), text.begin());
		return resources_->request(host_, static_cast<uint8_t>(kind), text.data());
	}
	/// @brief Ends a lease. Main thread only.
	void release(ResourceHandle handle) {
		if (handle == kNoResource) {
			return;
		}
		if (resources_ != nullptr) {
			resources_->release(host_, handle);
		}
		else if (fallback_ != nullptr) {
			fallback_->release(handle);
		}
	}
	/// @return What @p handle reads, or null until it is ready.
	[[nodiscard]] const void* view(ResourceHandle handle) const {
		if (handle == kNoResource) {
			return nullptr;
		}
		if (resources_ != nullptr) {
			return resources_->view(host_, handle);
		}
		return fallback_ != nullptr ? fallback_->view(handle) : nullptr;
	}

private:
	/// The fallback's one alignment: every request at most this aligned is served, so free() needs no record of it.
	static constexpr std::size_t kFallbackAlign = 64;
	[[nodiscard]] static void* fallback_allocate(std::size_t bytes, std::size_t align) {
		if (align > kFallbackAlign) {
			return nullptr;
		}
		return ::operator new(bytes, std::align_val_t{kFallbackAlign}, std::nothrow);
	}
	static void fallback_free(void* p) { ::operator delete(p, std::align_val_t{kFallbackAlign}); }

	const clap_host_t* host_ = nullptr;
	const DelugeBudgetHost* budget_ = nullptr;
	const DelugeMemory* memory_ = nullptr;
	const DelugeResources* resources_ = nullptr;
	ResourceService* fallback_ = nullptr; ///< resource_fallback() when made, used only without resources_.
	mutable uint32_t clock_ = 0;
};

static_assert(instrument_host<ClapHost>);

} // namespace deluge::plugin::clap
