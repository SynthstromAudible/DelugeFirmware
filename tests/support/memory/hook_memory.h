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

#include "host/memory/host_memory.h"
#include "plugin/memory_service.h"
#include "plugin/types/placement.h"
#include "support/memory/test_platform.h"

import std;

namespace deluge::test {

/// @brief A memory service whose allocate and free are a spec's own functions, for specs whose test heap checks more
/// than counts (a block's size, which block is handed out, its contents); it records each allocation's placement and
/// alignment. The render tier is a host memory over a test platform.
class HookMemory final : public plugin::MemoryService {
public:
	/// @param allocate The spec's allocation, by size; null when it refuses.
	/// @param release The spec's free; it is not called for null.
	HookMemory(void* (*allocate)(std::size_t bytes), void (*release)(void* block))
	    : allocate_{allocate}, release_{release} {}
	~HookMemory() override = default;
	HookMemory(const HookMemory&) = delete;
	HookMemory& operator=(const HookMemory&) = delete;
	HookMemory(HookMemory&&) = delete;
	HookMemory& operator=(HookMemory&&) = delete;

	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align, plugin::Placement where) override {
		asked_.push_back(Asked{.bytes = bytes, .align = align, .where = where});
		return allocate_(bytes);
	}
	void free(void* p) override {
		if (p != nullptr) {
			release_(p);
		}
	}

	[[nodiscard]] plugin::Reservation reserve(std::size_t bytes) override { return render_.reserve(bytes); }
	void resize(plugin::Reservation r, std::size_t bytes) override { render_.resize(r, bytes); }
	void release(plugin::Reservation r) override { render_.release(r); }
	[[nodiscard]] void* take(plugin::Reservation r, std::size_t bytes) override { return render_.take(r, bytes); }
	void give(plugin::Reservation r, void* block, std::size_t bytes) override { render_.give(r, block, bytes); }
	[[nodiscard]] plugin::BlockPoolId pool(std::size_t bytes, std::size_t align) override {
		return render_.pool(bytes, align);
	}
	[[nodiscard]] void* take(plugin::BlockPoolId p) override { return render_.take(p); }
	void give(plugin::BlockPoolId p, void* block) override { render_.give(p, block); }

	/// @brief One allocation asked for.
	struct Asked {
		std::size_t bytes;
		std::size_t align;
		plugin::Placement where;
	};
	/// @return Every allocation asked for, refused ones included, in order.
	[[nodiscard]] std::span<const Asked> asked() const { return asked_; }
	/// @brief Forgets the allocations asked for so far.
	void forget() { asked_.clear(); }

private:
	void* (*allocate_)(std::size_t bytes);
	void (*release_)(void* block);
	std::vector<Asked> asked_;
	TestPlatform platform_;
	host::HostMemory render_{platform_};
};

} // namespace deluge::test
